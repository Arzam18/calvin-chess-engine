#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CALVIN="$ROOT/calvin"
for tool in javac java python3; do command -v "$tool" >/dev/null 2>&1 || { echo "SKIP: Java move-execution parity requires $tool"; exit 0; }; done
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/classes"
python3 - "$TMP/classes/calvin1024_16b_hobbes_data.nnue" <<'PY'
import random, struct, sys
rng=random.Random(0x41A11CE)
count=16*768*1024+1024+2*1024+1
with open(sys.argv[1],"wb") as f:
    block=bytearray()
    for _ in range(count):
        block += struct.pack("<h",rng.randint(-9,9))
        if len(block)>=1<<20: f.write(block); block.clear()
    if block: f.write(block)
PY
find "$ROOT/src/main/java" -name '*.java' -print0 | xargs -0 javac --add-modules jdk.incubator.vector -d "$TMP/classes"
javac --add-modules jdk.incubator.vector -cp "$TMP/classes" -d "$TMP/classes" "$CALVIN/JavaMoveExecutionParityDriver.java"
java --add-modules jdk.incubator.vector -cp "$TMP/classes" com.kelseyde.calvin.evaluation.JavaMoveExecutionParityDriver 2>"$TMP/java.err" | tee "$TMP/result.txt"
grep -q '^JAVA_MOVE_EXEC_TOTAL 8$' "$TMP/result.txt"
grep -q '^JAVA_MOVE_SEQUENCE startpos PASS' "$TMP/result.txt"
grep -q '^JAVA_MOVE_SEQUENCE kiwipete PASS' "$TMP/result.txt"
grep -q '^JAVA_MOVE_SEQUENCE pawn-endgame PASS' "$TMP/result.txt"
grep -q '^JAVA_MOVE_SEQUENCE promotion-race PASS' "$TMP/result.txt"
grep -q '^JAVA_MOVE_SEQUENCE chess960 PASS' "$TMP/result.txt"
TOTAL="$(sed -n 's/^JAVA_MOVE_SEQUENCE_TOTAL plies=//p' "$TMP/result.txt")"
[[ "$TOTAL" =~ ^[0-9]+$ ]] && (( TOTAL >= 100 )) || { echo "FAIL: insufficient sequence coverage ($TOTAL plies)" >&2; exit 1; }
echo "PASS: Java incremental NNUE matches full refresh after every legal move and reverse undo across deterministic multi-ply sequences ($TOTAL plies)"
