#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CALVIN="$ROOT/calvin"
for tool in javac java g++ python3; do
  command -v "$tool" >/dev/null 2>&1 || { echo "SKIP: tunable search differential requires $tool"; exit 0; }
done
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/classes" "$TMP/native"

python3 - "$TMP/classes/calvin1024_16b_hobbes_data.nnue" "$TMP/native/calvin1024_16b_hobbes_data.nnue" <<'PY'
import pathlib, struct, sys
buckets, features, hidden = 16, 768, 1024
weights_bytes = buckets * features * hidden * 2
bias_bytes = hidden * 2
output_offset = weights_bytes + bias_bytes
out = bytearray(weights_bytes + bias_bytes + 2 * hidden * 2 + 2)
for bucket in range(buckets):
    base = bucket * features * hidden * 2
    for feature in range(features):
        a = ((feature * 13 + bucket * 7) % 9) - 4
        b = ((feature * 3 + bucket * 5) % 7) - 3
        struct.pack_into('<hh', out, base + feature * hidden * 2, a, b)
struct.pack_into('<hh', out, weights_bytes, 100, 80)
struct.pack_into('<hh', out, output_offset, 100, -40)
struct.pack_into('<hh', out, output_offset + hidden * 2, -70, 90)
struct.pack_into('<h', out, len(out) - 2, 5)
for path in sys.argv[1:]:
    pathlib.Path(path).write_bytes(out)
PY

find "$ROOT/src/main/java" -name '*.java' -print0 \
  | xargs -0 javac --add-modules jdk.incubator.vector -d "$TMP/classes"
javac --add-modules jdk.incubator.vector -cp "$TMP/classes" -d "$TMP/classes" \
  "$CALVIN/JavaTunableSearchDriver.java"
g++ -std=c++17 -O1 -DNDEBUG -pthread -Wall -Wextra -Wpedantic \
  "$CALVIN/calvin.cpp" -o "$TMP/native/calvin-tunable-search-test"

python3 - "$TMP/classes" "$TMP/native/calvin-tunable-search-test" "$TMP/native" <<'PY'
import re, subprocess, sys
classes, binary, cwd = sys.argv[1:]
fen = 'r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1'
depth = 6
java = ['java', '--add-modules', 'jdk.incubator.vector', '-cp', classes,
        'com.kelseyde.calvin.engine.JavaTunableSearchDriver', str(depth), fen]
j = subprocess.run(java, cwd=classes, text=True, capture_output=True, check=True, timeout=240)
java_rows = {}
for line in j.stdout.splitlines():
    p = line.split('\t')
    if len(p) == 7 and p[0] == 'RESULT':
        java_rows[p[1]] = (int(p[2]), int(p[3]), int(p[4]), p[5], int(p[6]))
if len(java_rows) != 128:
    raise SystemExit(f'FAIL: Java tunable search driver produced {len(java_rows)} results, expected 128')

# Run one native process per perturbation so each process gets an isolated TT
# and the UCI go/quit lifecycle is deterministic.
settings = [(name, row[0]) for name, row in sorted(java_rows.items())]
if len(settings) != 128:
    raise SystemExit(f'FAIL: expected 128 Java-exposed tunables, got {len(settings)}')
native_rows = {}
for index, (name, value) in enumerate(settings, 1):
    commands = [f'setoption name {name} value {value}', 'ucinewgame',
                f'position fen {fen}', f'go depth {depth + 1}']
    native = subprocess.Popen([binary], cwd=cwd, text=True,
                              stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                              stderr=subprocess.PIPE, bufsize=1)
    native.stdin.write('\n'.join(commands)+'\n')
    native.stdin.flush()
    output_lines = []
    try:
        # UCI search is asynchronous. Wait for bestmove before sending quit;
        # sending quit in the initial command batch would stop the search.
        while True:
            line = native.stdout.readline()
            if line == '':
                break
            output_lines.append(line)
            if line.startswith('bestmove '):
                break
        native.stdin.write('quit\n')
        native.stdin.flush()
        native.wait(timeout=60)
    except Exception:
        native.kill()
        native.wait()
        raise
    native_output = ''.join(output_lines)
    info_rows = re.findall(r'^info depth (\d+).*?score (cp -?\d+|mate -?\d+).*?nodes (\d+)',
                           native_output, re.M)
    final_info = next((row for row in reversed(info_rows) if int(row[0]) == depth), None)
    best_lines = re.findall(r'^bestmove (\S+)', native_output, re.M)
    if final_info is None or not best_lines:
        raise SystemExit(f'FAIL: native search for {name} did not complete depth {depth}; output tail={native_output[-1000:]}')
    score_text = final_info[1]
    score = int(score_text.split()[1]) if score_text.startswith('cp ') else (32000 if int(score_text.split()[1]) > 0 else -32000)
    native_rows[name] = (int(final_info[0]), score, int(final_info[2]), best_lines[-1])
    if index % 16 == 0:
        print(f'INFO: native tunable search {index}/128', flush=True)
if len(native_rows) != 128:
    raise SystemExit(f'FAIL: native tunable search produced {len(native_rows)} results, expected 128')

differences = []
for name, (value, jdepth, jscore, jmove, jnodes) in java_rows.items():
    nrow = native_rows.get(name)
    expected = (jdepth, jscore, jnodes, jmove)
    if nrow != expected:
        differences.append((name, value, expected, nrow))
if differences:
    raise SystemExit('FAIL: one-at-a-time tunable search differential:\n' + '\n'.join(map(str, differences[:30])))

print(f'PASS: 128 one-at-a-time tunable perturbations matched Java on Kiwipete at depth {depth}')
print('PASS: final depth, score, node count and best move matched for every exposed tunable')
print('NOTE: deterministic synthetic NNUE fixture; this is bounded search parity, not official-network or strength validation')
PY
