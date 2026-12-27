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
javac --add-modules jdk.incubator.vector -cp "$TMP/classes" -d "$TMP/classes" "$ROOT/JavaFenRoundTripParityDriver.java"
g++ -std=c++17 -O1 -DNDEBUG -pthread -Wall -Wextra -Wpedantic "$ROOT/java-fen-roundtrip-differential.cpp" -o "$TMP/cpp-fen-roundtrip"
java --add-modules jdk.incubator.vector -cp "$TMP/classes" JavaFenRoundTripParityDriver < "$ROOT/fen-roundtrip-reference-corpus.txt" > "$TMP/java.out" 2> "$TMP/java.err"
"$TMP/cpp-fen-roundtrip" < "$ROOT/fen-roundtrip-reference-corpus.txt" > "$TMP/cpp.out"
if ! cmp -s "$TMP/java.out" "$TMP/cpp.out"; then echo 'FAIL: Java/native FEN round-trip output mismatch' >&2; diff -u "$TMP/java.out" "$TMP/cpp.out" | head -100 >&2 || true; exit 1; fi
count="$(wc -l < "$ROOT/fen-roundtrip-reference-corpus.txt" | tr -d ' ')"
echo "PASS: Java/native FEN.fromBoard UCI-output parity: $count fixtures"
