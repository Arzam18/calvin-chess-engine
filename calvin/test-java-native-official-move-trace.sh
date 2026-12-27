#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CALVIN="$ROOT/calvin"
NET="${CALVIN_REAL_NET_FILE:-$ROOT/src/main/resources/calvin1024_16b_hobbes_data.nnue}"
EXPECTED_SHA="${CALVIN_EXPECTED_NET_SHA256:-4dabf80d99c36c8f5df1f2a6f6e4f817532f821e899510d50633f697e8638421}"
EXPECTED_SIZE=25172032
for tool in javac java g++ python3 sha256sum; do
  command -v "$tool" >/dev/null 2>&1 || { echo "SKIP: Java/native official move trace requires $tool"; exit 0; }
done
if [[ ! -f "$NET" ]]; then
  echo "SKIP: Calvin NNUE not found at $NET"
  exit 0
fi
SIZE="$(stat -c '%s' "$NET")"
if [[ "$SIZE" != "$EXPECTED_SIZE" ]]; then
  echo "FAIL: NNUE size mismatch: expected $EXPECTED_SIZE, got $SIZE" >&2
  exit 1
fi
SHA="$(sha256sum "$NET" | awk '{print $1}')"
if [[ "${CALVIN_ALLOW_TEST_NET:-0}" == "1" ]]; then
  echo "TEST-NETWORK MODE: using unpinned test weights ($SHA); this is not official-network evidence"
else
  if [[ "$SHA" != "$EXPECTED_SHA" ]]; then
    echo "FAIL: official NNUE SHA-256 mismatch: expected $EXPECTED_SHA, got $SHA" >&2
    exit 1
  fi
  echo "Verified official NNUE: $SIZE bytes, SHA-256 $SHA"
fi
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/classes" "$TMP/native"
cp "$NET" "$TMP/classes/calvin1024_16b_hobbes_data.nnue"
cp "$NET" "$TMP/native/calvin1024_16b_hobbes_data.nnue"
find "$ROOT/src/main/java" -name '*.java' -print0 | xargs -0 javac --add-modules jdk.incubator.vector -d "$TMP/classes"
javac --add-modules jdk.incubator.vector -cp "$TMP/classes" -d "$TMP/classes" \
  "$CALVIN/JavaOfficialMoveTraceDriver.java"
java --add-modules jdk.incubator.vector -cp "$TMP/classes" \
  com.kelseyde.calvin.evaluation.JavaOfficialMoveTraceDriver \
  > "$TMP/java-traces.txt" 2> "$TMP/java-summary.txt"
cat "$TMP/java-summary.txt"
g++ -std=c++17 -O3 -DNDEBUG -pthread -Wall -Wextra -Wpedantic \
  "$CALVIN/NativeOfficialMoveTraceVerifier.cpp" -o "$TMP/native/trace-verifier"
(
  cd "$TMP/native"
  ./trace-verifier < "$TMP/java-traces.txt"
)
if [[ "${CALVIN_ALLOW_TEST_NET:-0}" == "1" ]]; then
  echo "PASS: Java/native incremental move trace harness with TEST weights (not official-network proof)"
else
  echo "PASS: Java/native incremental move trace parity using verified official network ($SHA)"
fi
