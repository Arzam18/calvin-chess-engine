#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
for tool in python3 g++; do command -v "$tool" >/dev/null 2>&1 || { echo "SKIP: fused accumulator test requires $tool"; exit 0; }; done
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/run"
python3 - "$TMP/run/calvin1024_16b_hobbes_data.nnue" <<'PY'
import pathlib, struct, sys
count = 16 * 768 * 1024 + 1024 + 2 * 1024 + 1
data = bytearray(count * 2)
struct.pack_into('<h', data, len(data) - 2, 5)
pathlib.Path(sys.argv[1]).write_bytes(data)
PY
g++ -std=c++17 -O2 -Wall -Wextra -Wpedantic -pthread "$ROOT/calvin.cpp" -o "$TMP/run/calvin-test"
output="$(cd "$TMP/run" && printf 'verifyfused\nquit\n' | ./calvin-test)"
printf '%s\n' "$output"
printf '%s\n' "$output" | grep -q 'NNUE fused accumulator verification PASS: 192 fused-versus-sequential accumulator comparisons across all four Java update forms' || { echo 'FAIL: fused accumulator arithmetic parity' >&2; exit 1; }
echo 'PASS: Java-compatible ADD, ADD_SUB, ADD_SUB_SUB and ADD_ADD_SUB_SUB fused accumulator arithmetic'
