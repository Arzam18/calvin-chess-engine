#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CALVIN="$ROOT/calvin"
for tool in python3 g++; do command -v "$tool" >/dev/null || { echo "SKIP: requires $tool"; exit 0; }; done
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/run"
python3 - "$TMP/run/calvin1024_16b_hobbes_data.nnue" <<'PY'
import random, struct, sys
rng=random.Random(0x40B0C)
count=16*768*1024+1024+2*1024+1
with open(sys.argv[1], 'wb') as f:
    block=bytearray()
    for _ in range(count):
        block += struct.pack('<h', rng.randint(-7,7))
        if len(block) >= 1<<20:
            f.write(block); block.clear()
    if block: f.write(block)
PY
g++ -std=c++17 -O2 -Wall -Wextra -Wpedantic -pthread "$CALVIN/calvin.cpp" -o "$TMP/run/calvin-test"
output="$(cd "$TMP/run" && printf 'verifykingrefresh\nverifyaccum-moves\nquit\n' | ./calvin-test)"
printf '%s\n' "$output"
grep -q 'NNUE king bucket/mirror refresh verification PASS: 6 legal king-move fixtures' <<<"$output"
grep -q 'NNUE move-generated update verification PASS: 7 explicit move fixtures' <<<"$output"
echo 'PASS: king bucket/mirror transition and move-generated accumulator regressions'
