#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CALVIN="$ROOT/calvin"
for tool in javac java g++ python3; do
  command -v "$tool" >/dev/null 2>&1 || { echo "SKIP: Java/C++ hash parity requires $tool"; exit 0; }
done
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/classes" "$TMP/native"
# This diagnostic does not require NNUE values; a structurally valid test network is used to satisfy startup.
python3 - "$TMP/native/calvin1024_16b_hobbes_data.nnue" <<'PY'
import pathlib, struct, sys
buckets, features, hidden = 16, 768, 1024
weights = buckets * features * hidden * 2
bias = hidden * 2
out = bytearray(weights + bias + 2 * hidden * 2 + 2)
struct.pack_into('<h', out, len(out)-2, 5)
pathlib.Path(sys.argv[1]).write_bytes(out)
PY
find "$ROOT/src/main/java" -name '*.java' -print0 | xargs -0 javac --add-modules jdk.incubator.vector -d "$TMP/classes"
javac --add-modules jdk.incubator.vector -cp "$TMP/classes" -d "$TMP/classes" "$CALVIN/JavaHashParityDriver.java"
g++ -std=c++17 -O1 -DNDEBUG -pthread -Wall -Wextra -Wpedantic -DCALVIN_SEARCH_DEBUG "$CALVIN/calvin.cpp" -o "$TMP/native/calvin-hash-test"
python3 - "$TMP/classes" "$TMP/native/calvin-hash-test" "$TMP/native" <<'PY'
import subprocess, sys
classes, binary, cwd = sys.argv[1:]
fens = [
 'rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1',
 'r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1',
 '8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1',
 'r4rk1/1pp1qppp/p1np1n2/2b1p1B1/2B1P1b1/P1NP1N2/1PP1QPPP/R4RK1 w - - 0 10',
 'r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1',
 '4k3/8/8/3pP3/8/8/8/4K3 w - d6 0 1',
]
java = subprocess.run(['java','--add-modules','jdk.incubator.vector','-cp',classes,'com.kelseyde.calvin.search.JavaHashParityDriver'],input='\n'.join(fens)+'\n',text=True,capture_output=True,check=True,timeout=60)
jrows=[x for x in java.stdout.splitlines() if x.startswith('HASH ')]
cmd=[]
for fen in fens: cmd += [f'position fen {fen}', 'hashkeys']
native=subprocess.run([binary],cwd=cwd,input='\n'.join(cmd+['quit'])+'\n',text=True,capture_output=True,check=True,timeout=60)
crows=[x.strip() for x in native.stdout.splitlines() if x.startswith('HASH ')]
if len(jrows)!=len(fens) or len(crows)!=len(fens): raise SystemExit(f'wrong row count: Java={len(jrows)} C++={len(crows)}')
for i,(j,c) in enumerate(zip(jrows,crows),1):
 if j.lower()!=c.lower(): raise SystemExit(f'FAIL position {i}: Java {j} != C++ {c}')
 print(f'PASS: Java/C++ full, pawn and non-pawn Zobrist keys match for position {i}')
print(f'PASS: {len(fens)} root-position hash parity fixtures; no mismatches')
PY
