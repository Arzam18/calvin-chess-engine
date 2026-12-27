#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CALVIN="$ROOT/calvin"
for tool in javac java g++; do command -v "$tool" >/dev/null 2>&1 || { echo "SKIP: king-state parity requires $tool"; exit 0; }; done
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/classes" "$TMP/native"
python3 - "$TMP/native/calvin1024_16b_hobbes_data.nnue" <<'PY'
import pathlib, sys
size=(16*768*1024+1024+2*1024+1)*2
pathlib.Path(sys.argv[1]).write_bytes(bytes(size))
PY
find "$ROOT/src/main/java" -name '*.java' -print0 | xargs -0 javac --add-modules jdk.incubator.vector -d "$TMP/classes"
# NNUE.NETWORK reads its configured resource from the Java classpath. Use a
# zero-filled, correctly sized fixture; the parity oracle needs only metadata.
cp "$TMP/native/calvin1024_16b_hobbes_data.nnue" "$TMP/classes/calvin1024_16b_hobbes_data.nnue"
javac --add-modules jdk.incubator.vector -cp "$TMP/classes" -d "$TMP/classes" "$CALVIN/JavaKingStateParityDriver.java"
g++ -std=c++17 -O1 -DNDEBUG -pthread -Wall -Wextra -Wpedantic -DCALVIN_SEARCH_DEBUG "$CALVIN/calvin.cpp" -o "$TMP/native/calvin-king-test"
java --add-modules jdk.incubator.vector -cp "$TMP/classes" com.kelseyde.calvin.evaluation.JavaKingStateParityDriver > "$TMP/java.txt" 2> "$TMP/java.err"
(cd "$TMP/native" && printf 'kingstate\nkingtransitions\nquit\n' | ./calvin-king-test) | grep -E '^KINGSTATE |^KINGTRANS ' > "$TMP/native.txt"
diff -u "$TMP/java.txt" "$TMP/native.txt"
state_count="$(grep -c '^KINGSTATE ' "$TMP/java.txt")"
transition_count="$(grep -c '^KINGTRANS ' "$TMP/java.txt")"
[[ "$state_count" -eq 128 && "$transition_count" -eq 8192 ]]
echo "PASS: Java/native 16-bucket king and mirror parity ($state_count states; $transition_count transitions)"
