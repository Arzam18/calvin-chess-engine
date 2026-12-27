#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "$ROOT/.." && pwd)"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
for tool in javac java g++; do command -v "$tool" >/dev/null 2>&1 || { echo "ERROR: missing $tool" >&2; exit 2; }; done
mkdir -p "$TMP/classes"
mapfile -t JAVA_SOURCES < <(find "$PROJECT_ROOT/src/main/java" -name '*.java' -type f | sort)
javac --add-modules jdk.incubator.vector -d "$TMP/classes" "${JAVA_SOURCES[@]}"
javac --add-modules jdk.incubator.vector -cp "$TMP/classes" -d "$TMP/classes" "$ROOT/JavaFenParityDriver.java"
g++ -std=c++17 -O1 -DNDEBUG -pthread -Wall -Wextra -Wpedantic "$ROOT/java-fen-differential.cpp" -o "$TMP/cpp-fen"
# The corpus stores a literal backslash-t in one row; convert it to an actual tab
# only for the runtime input, retaining the checked-in fixture as readable text.
sed 's/\\t/'$'\t''/' "$ROOT/fen-reference-corpus.txt" > "$TMP/corpus.txt"
awk -F';' 'NF>0 {fen=$1; sub(/^[[:space:]]+/,"",fen); sub(/[[:space:]]+$/, "", fen); if(fen!="") printf "epd-%04d|%s\n", ++n, fen}' \
  "$PROJECT_ROOT/src/test/resources/perft_suite.epd" >> "$TMP/corpus.txt"
java --add-modules jdk.incubator.vector -cp "$TMP/classes" JavaFenParityDriver < "$TMP/corpus.txt" > "$TMP/java.out" 2> "$TMP/java.err"
"$TMP/cpp-fen" < "$TMP/corpus.txt" > "$TMP/cpp.out"
if ! cmp -s "$TMP/java.out" "$TMP/cpp.out"; then
  echo "FAIL: Java/C++ FEN accept/reject differential" >&2
  diff -u "$TMP/java.out" "$TMP/cpp.out" | head -100 >&2 || true
  exit 1
fi
count="$(wc -l < "$TMP/corpus.txt" | tr -d ' ')"
accepted="$(grep -c '|ACCEPT$' "$TMP/java.out" || true)"
rejected="$(grep -c '|REJECT$' "$TMP/java.out" || true)"
epd_count="$(grep -c '^epd-' "$TMP/corpus.txt" || true)"
echo "PASS: Java/C++ FEN parser acceptance parity: $count fixtures ($accepted accepted, $rejected rejected; $epd_count from perft_suite.epd)"
