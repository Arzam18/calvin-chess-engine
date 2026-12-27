#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "$ROOT/.." && pwd)"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
for tool in javac java g++ python3; do command -v "$tool" >/dev/null 2>&1 || { echo "ERROR: missing $tool" >&2; exit 2; }; done
mkdir -p "$TMP/classes" "$TMP/native"
mapfile -t JAVA_SOURCES < <(find "$PROJECT_ROOT/src/main/java" -name '*.java' -type f | sort)
javac --add-modules jdk.incubator.vector -d "$TMP/classes" "${JAVA_SOURCES[@]}"
javac --add-modules jdk.incubator.vector -cp "$TMP/classes" -d "$TMP/classes" "$ROOT/JavaUciCommandParityDriver.java"
java --add-modules jdk.incubator.vector -cp "$TMP/classes" com.kelseyde.calvin.uci.JavaUciCommandParityDriver > "$TMP/java.out" 2> "$TMP/java.err"
g++ -std=c++17 -O1 -DNDEBUG -DCALVIN_TESTING -pthread -Wall -Wextra -Wpedantic "$ROOT/calvin.cpp" -o "$TMP/native/calvin"
python3 - "$TMP/native/calvin1024_16b_hobbes_data.nnue" <<'PY'
import pathlib, sys
# Temporary zero network only satisfies the engine's startup loader. These
# command-parser checks do not make NNUE evaluation or strength claims.
size = (16 * 768 * 1024 + 1024 + 2 * 1024 + 1) * 2
pathlib.Path(sys.argv[1]).write_bytes(bytes(size))
PY
# Confirm the Java parser's source-derived expectations.
grep -qx 'dispatch=IS_READY' "$TMP/java.out"
grep -qx 'malformed-int=-9' "$TMP/java.out"
grep -qx 'signed-int=12' "$TMP/java.out"
grep -qx 'zero-perft=false' "$TMP/java.out"
grep -qx 'positive-perft=true' "$TMP/java.out"
grep -qx 'independent-depth=-2147483648' "$TMP/java.out"
grep -qx 'independent-time-control=true' "$TMP/java.out"
grep -qx 'boolean-one=false' "$TMP/java.out"
grep -qx 'boolean-true-upper=true' "$TMP/java.out"
grep -qx 'position-startpos-precedence=rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1' "$TMP/java.out"
grep -qx 'interior-empty-token=4:true' "$TMP/java.out"
grep -qx 'label-after-empty-token=12' "$TMP/java.out"
grep -qx 'empty-label-value=-9' "$TMP/java.out"
grep -qx 'embedded-tab-dispatch=UNKNOWN' "$TMP/java.out"
grep -qx 'trimmed-control-dispatch=IS_READY' "$TMP/java.out"
# Native dispatch, boolean, exact option-name, strict integer and position behavior.
OUT="$(cd "$TMP/native" && printf '%s\n' \
  'IsReady' \
  '  IsReady  ' \
  $'IsReady\t' \
  $'IsReady\tignored' \
  'verify-uci-parser' \
  'setoption name Ponder value 1' \
  'setoption name Ponder value TRUE' \
  'setoption name LmrBase value 92abc' \
  'setoption name LmrBase value -01' \
  'setoption name lmrbase value 92' \
  'position fen 8/8/8/8/8/8/8/K6k w - - 0 1 startpos' \
  'fen' \
  'Dont miss the ShredderChess Annual Barbeque' \
  'MYSTERY' \
  'quit' | ./calvin)"
grep -qx 'readyok' <<<"$OUT"
[[ $(grep -c '^readyok$' <<<"$OUT") -eq 3 ]]
grep -qx $'info error unknown command IsReady\tignored' <<<"$OUT"
grep -q '^info string UCI parser verification PASS:' <<<"$OUT"
grep -qx 'info string Ponder false' <<<"$OUT"
grep -qx 'info string Ponder true' <<<"$OUT"
[[ $(grep -c '^info error missing required option value$' <<<"$OUT") -eq 2 ]]
grep -qx 'info error no option found with name lmrbase' <<<"$OUT"
grep -qx 'rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1' <<<"$OUT"
grep -qx 'info string just tell me the date and time...' <<<"$OUT"
grep -qx 'info error unknown command MYSTERY' <<<"$OUT"
# A malformed integer must not be accepted as a numeric prefix by the native parser.
# A positive perft remains available and the UCI command is case-insensitive.
PERFT="$(cd "$TMP/native" && printf '%s\n' 'POSITION startpos' 'GO perft 2' 'quit' | ./calvin)"
grep -qx 'Nodes searched: 400' <<<"$PERFT"
# A command that throws during native numeric conversion must be isolated; the
# following UCI command must still be processed, matching Java's per-command
# CommandConsumer exception boundary (stack-trace text is not emulated).
ERROR_OUT="$(cd "$TMP/native" && printf '%s\n' 'verify-command-exception' 'isready' 'quit' | ./calvin)"
grep -q '^info error error processing command ' <<<"$ERROR_OUT"
grep -qx 'readyok' <<<"$ERROR_OUT"
# Java stop is non-blocking: it signals cancellation, returns to the input loop,
# and the active search publishes bestmove before quit completes cleanup.
STOP_OUT="$(cd "$TMP/native" && printf '%s\n' 'go infinite' 'stop' 'stop' 'isready' 'quit' | timeout 30 ./calvin)"
grep -qx 'readyok' <<<"$STOP_OUT"
grep -q '^bestmove ' <<<"$STOP_OUT"
# Ponderhit only clears pondering; the still-infinite search must remain active
# until stop, then publish a bestmove before quit reclaims the worker.
PONDER_OUT="$(cd "$TMP/native" && printf '%s\n' 'go ponder infinite' 'ponderhit' 'isready' 'stop' 'quit' | timeout 30 ./calvin)"
grep -qx 'readyok' <<<"$PONDER_OUT"
grep -q '^bestmove ' <<<"$PONDER_OUT"
# A stopped worker must be joined before a replacement search starts, and the
# replacement must receive a fresh cancellation flag rather than inheriting stop.
RESTART_OUT="$(cd "$TMP/native" && printf '%s\n' 'go infinite' 'stop' 'go depth 1' 'quit' | timeout 30 ./calvin)"
[[ $(grep -c '^bestmove ' <<<"$RESTART_OUT") -ge 2 ]]
echo 'PASS: Java UCI command parsing expectations and native UCI dispatch/option/position regressions'
echo 'PASS: command-level exception isolation and continued UCI input processing'
echo 'PASS: repeated stop, ponderhit/stop, and stop/restart worker lifecycle'
echo 'NOTE: Java UCICommand parser cases and native end-to-end checks are complementary; no NNUE evaluation/search parity is asserted.'
