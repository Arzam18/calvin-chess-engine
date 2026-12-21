#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CALVIN="$ROOT/calvin"
for tool in javac java g++ python3; do command -v "$tool" >/dev/null 2>&1 || { echo "SKIP: direct Java/native fused accumulator parity requires $tool"; exit 0; }; done
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/classes" "$TMP/native"
python3 - "$TMP/classes/calvin1024_16b_hobbes_data.nnue" <<'PY'
import pathlib, struct, sys
buckets, inputs, hidden = 16, 768, 1024
size = (buckets * inputs * hidden + hidden + 2 * hidden + 1) * 2
buf = bytearray(size)
# Valid-sized deterministic zero network; only Accumulator.apply() is under test.
struct.pack_into('<h', buf, size - 2, 5)
pathlib.Path(sys.argv[1]).write_bytes(buf)
pathlib.Path(sys.argv[1].replace("/classes/", "/native/")).write_bytes(buf)
PY
find "$ROOT/src/main/java" -name '*.java' -print0 | xargs -0 javac --add-modules jdk.incubator.vector -d "$TMP/classes"
javac --add-modules jdk.incubator.vector -cp "$TMP/classes" -d "$TMP/classes" "$CALVIN/JavaFusedAccumulatorParityDriver.java"
g++ -std=c++17 -O1 -DNDEBUG -pthread -Wall -Wextra -Wpedantic -DCALVIN_SEARCH_DEBUG "$CALVIN/calvin.cpp" -o "$TMP/native/calvin-fused-test"
java --add-modules jdk.incubator.vector -cp "$TMP/classes" com.kelseyde.calvin.evaluation.JavaFusedAccumulatorParityDriver 2>"$TMP/java.err" | tee "$TMP/java.txt"
(cd "$TMP/native" && printf 'verifyfused\nquit\n' | ./calvin-fused-test) | tee "$TMP/native.txt"
java_line="$(grep '^JAVA_FUSED ' "$TMP/java.txt")"
native_line="$(grep -o 'JAVA_FUSED [0-9][0-9]* [0-9a-fA-F]*' "$TMP/native.txt" | tail -n1)"
[[ -n "$java_line" && "$java_line" == "$native_line" ]] || { echo "FAIL: Java/native fused accumulator mismatch" >&2; echo "Java:   $java_line" >&2; echo "Native: $native_line" >&2; exit 1; }
echo "PASS: direct Java Accumulator.apply() vs native fused kernel: $java_line"
