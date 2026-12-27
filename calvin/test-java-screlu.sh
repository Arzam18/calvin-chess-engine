#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CALVIN="$ROOT/calvin"
for tool in javac java g++; do command -v "$tool" >/dev/null || { echo "SKIP: requires $tool"; exit 0; }; done
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/classes" "$TMP/native-wrap" "$TMP/native-no-clamp" "$TMP/java-wrap" "$TMP/java-no-clamp"
python3 - "$TMP/java-wrap/calvin1024_16b_hobbes_data.nnue" "$TMP/native-wrap/calvin1024_16b_hobbes_data.nnue" "$TMP/java-no-clamp/calvin1024_16b_hobbes_data.nnue" "$TMP/native-no-clamp/calvin1024_16b_hobbes_data.nnue" <<'PY'
import pathlib, struct, sys
buckets, features, hidden = 16, 768, 1024
size = (buckets * features * hidden + hidden + 2 * hidden + 1) * 2
weights_bytes = buckets * features * hidden * 2
output_offset = weights_bytes + hidden * 2
for index, path in enumerate(sys.argv[1:]):
    out = bytearray(size)
    struct.pack_into('<96h', out, weights_bytes, *([255] * 96))  # 96 clipped active lanes
    if index < 2:
        struct.pack_into('<h', out, output_offset, 200)  # signed-short overflow
    else:
        struct.pack_into('<96h', out, output_offset, *([128] * 96))  # >20,000 cp with QA=255 and scale=153
    pathlib.Path(path).write_bytes(out)
PY
find "$ROOT/src/main/java" -name '*.java' -print0 | xargs -0 javac --add-modules jdk.incubator.vector -d "$TMP/classes"
javac --add-modules jdk.incubator.vector -cp "$TMP/classes" -d "$TMP/classes" "$CALVIN/JavaEvalParityDriver.java"
g++ -std=c++17 -O2 -Wall -Wextra -Wpedantic -pthread "$CALVIN/calvin.cpp" -o "$TMP/native-wrap/calvin-test"
g++ -std=c++17 -O2 -Wall -Wextra -Wpedantic -pthread "$CALVIN/calvin.cpp" -o "$TMP/native-no-clamp/calvin-test"
python3 - "$TMP/classes" "$TMP/native-wrap/calvin-test" "$TMP/native-wrap" "$TMP/java-wrap" "$TMP/native-no-clamp/calvin-test" "$TMP/native-no-clamp" "$TMP/java-no-clamp" <<'PY'
import re, shutil, subprocess, sys
classes, bin_wrap, cwd_wrap, java_wrap, bin_noc, cwd_noc, java_noc = sys.argv[1:]
base = ['java', '--add-modules', 'jdk.incubator.vector', '-cp', classes]
fens = [
 'rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1',
 'r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1',
]
def compare(binary, cwd, java_cwd, min_score=None):
    commands=[]; expected=[]
    shutil.copyfile(java_cwd + '/calvin1024_16b_hobbes_data.nnue', classes + '/calvin1024_16b_hobbes_data.nnue')
    for fen in fens:
        j=subprocess.run(base+['com.kelseyde.calvin.search.JavaEvalParityDriver',fen],cwd=java_cwd,text=True,capture_output=True,timeout=90)
        if j.returncode != 0: raise SystemExit(f'Java eval failed: {j.stderr}')
        expected.append(int(re.search(r'EVAL (-?\d+)',j.stdout).group(1)))
        commands += [f'position fen {fen}','eval']
    n=subprocess.run([binary],cwd=cwd,input='\n'.join(commands+['quit'])+'\n',text=True,capture_output=True,check=True,timeout=90)
    actual=[int(x) for x in n.stdout.splitlines() if re.fullmatch(r'-?\d+',x.strip())]
    if actual != expected: raise SystemExit(f'SCRELU mismatch: Java={expected}, native={actual}')
    if min_score is not None and not all(x > min_score for x in expected):
        raise SystemExit(f'fixture failed to exceed score boundary {min_score}: {expected}')
    print('PASS: Java/native SCReLU arithmetic:', expected)
compare(bin_wrap, cwd_wrap, java_wrap)
compare(bin_noc, cwd_noc, java_noc, 20000)
PY
