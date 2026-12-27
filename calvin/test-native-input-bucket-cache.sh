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
count = 16 * 768 * 1024 + 1024 + 2 * 1024 + 1
rng = random.Random(0xF1A11)
with open(sys.argv[1], 'wb') as f:
    block = bytearray()
    for _ in range(count):
        block += struct.pack('<h', rng.randint(-7, 7))
        if len(block) >= 1 << 20:
            f.write(block); block.clear()
    if block: f.write(block)
PY
g++ -std=c++17 -O2 -Wall -Wextra -Wpedantic -pthread "$CALVIN/calvin.cpp" -o "$TMP/run/calvin-test"
output="$(cd "$TMP/run" && printf 'verifybucketcache\nverifyaccum-sequences\nquit\n' | ./calvin-test)"
printf '%s\n' "$output"
printf '%s\n' "$output" | grep -q 'NNUE input bucket cache verification PASS: 24 cached-vs-uncached refresh comparisons' || { echo 'FAIL: Finny input-bucket cache reuse' >&2; exit 1; }
printf '%s\n' "$output" | grep -q 'NNUE accumulator sequence verification PASS: 480 deterministic legal plies' || { echo 'FAIL: incremental accumulator regression' >&2; exit 1; }
echo 'PASS: Finny cache differential and incremental accumulator regression'
