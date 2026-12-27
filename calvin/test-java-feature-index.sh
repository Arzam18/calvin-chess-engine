#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CALVIN="$ROOT/calvin"
for tool in javac java g++; do command -v "$tool" >/dev/null 2>&1 || { echo "SKIP: feature-index parity requires $tool"; exit 0; }; done
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/classes" "$TMP/native"
python3 - "$TMP/native/calvin1024_16b_hobbes_data.nnue" <<'PY'
import pathlib, struct, sys
buckets, features, hidden = 16, 768, 1024
size = (buckets * features * hidden + hidden + 2 * hidden + 1) * 2
out = bytearray(size)
struct.pack_into('<h', out, size - 2, 5)
pathlib.Path(sys.argv[1]).write_bytes(out)
PY
find "$ROOT/src/main/java" -name '*.java' -print0 | xargs -0 javac --add-modules jdk.incubator.vector -d "$TMP/classes"
javac --add-modules jdk.incubator.vector -cp "$TMP/classes" -d "$TMP/classes" "$CALVIN/JavaFeatureIndexParityDriver.java"
g++ -std=c++17 -O1 -DNDEBUG -pthread -Wall -Wextra -Wpedantic -DCALVIN_SEARCH_DEBUG "$CALVIN/calvin.cpp" -o "$TMP/native/calvin-feature-test"
java --add-modules jdk.incubator.vector -cp "$TMP/classes" com.kelseyde.calvin.evaluation.JavaFeatureIndexParityDriver > "$TMP/java.txt" 2> "$TMP/java.err"
(cd "$TMP/native" && printf 'featuremap\nquit\n' | ./calvin-feature-test) | grep '^FEATURE ' > "$TMP/native.txt"
diff -u "$TMP/java.txt" "$TMP/native.txt"
count="$(wc -l < "$TMP/java.txt")"
[[ "$count" -eq 3072 ]]
echo "PASS: Java/native NNUE feature index parity for all $count combinations (piece, square, colour, perspective, mirror)"
