#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "$ROOT/.." && pwd)"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

for tool in javac java g++; do
  command -v "$tool" >/dev/null 2>&1 || { echo "ERROR: required tool not found: $tool" >&2; exit 2; }
done

mkdir -p "$TMP/java-classes"
mapfile -t JAVA_SOURCES < <(find "$PROJECT_ROOT/src/main/java" -name '*.java' -type f | sort)
javac --add-modules jdk.incubator.vector -d "$TMP/java-classes" "${JAVA_SOURCES[@]}"
javac --add-modules jdk.incubator.vector \
  -cp "$TMP/java-classes" -d "$TMP/java-classes" \
  "$ROOT/JavaMovegenOracle.java"

g++ -std=c++17 -O1 -DNDEBUG -pthread -Wall -Wextra -Wpedantic \
  "$ROOT/java-movegen-differential.cpp" -o "$TMP/cpp-movegen-oracle"

java --add-modules jdk.incubator.vector -cp "$TMP/java-classes" JavaMovegenOracle \
  < "$ROOT/movegen-reference-corpus.txt" > "$TMP/java.out" 2> "$TMP/java.err"
"$TMP/cpp-movegen-oracle" \
  < "$ROOT/movegen-reference-corpus.txt" > "$TMP/cpp.out"

if ! cmp -s "$TMP/java.out" "$TMP/cpp.out"; then
  echo "FAIL: Java/C++ ordered move-generation differential" >&2
  diff -u "$TMP/java.out" "$TMP/cpp.out" | head -120 >&2 || true
  exit 1
fi

positions="$(wc -l < "$ROOT/movegen-reference-corpus.txt" | tr -d ' ')"
filters=$((positions * 4))
java_moves="$(awk -F'|' '{n += split($3, a, ","); if ($3 == "") n--} END {print n}' "$TMP/java.out")"
echo "PASS: exact Java/C++ ordered move lists and move flags"
echo "PASS: $positions positions × 4 filters = $filters identical result records"
echo "PASS: $java_moves total emitted moves compared"
echo "Coverage: standard chess, randomized legal positions, perft/pin/check test FENs, and Chess960 fixtures"
