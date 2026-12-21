#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BIN="${1:-$ROOT/build/calvin}"
if [[ ! -x "$BIN" ]]; then echo "ERROR: engine binary not found: $BIN" >&2; exit 2; fi
run_check() {
  local description="$1" expected="$2" input="$3"
  local output actual
  output="$(printf '%s\n' "$input" | "$BIN")"
  actual="$(printf '%s\n' "$output" | sed -n -e 's/^Nodes searched: \([0-9][0-9]*\)$/\1/p' -e 's/.*nodes \([0-9][0-9]*\).*/\1/p' | tail -1)"
  if [[ "$actual" != "$expected" ]]; then
    echo "FAIL: $description (expected $expected, got ${actual:-no result})" >&2
    printf '%s\n' "$output" >&2
    exit 1
  fi
  echo "PASS: $description = $actual"
}
run_check "startpos perft depth 4" 197281 $'position startpos\nperft 4\nquit'
run_check "Kiwipete perft depth 3" 97862 $'position fen r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1\nperft 3\nquit'
run_check "endgame/EP perft depth 4" 43238 $'position fen 8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1\nperft 4\nquit'
run_check "promotion/castling perft depth 3" 9467 $'position fen r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1\nperft 3\nquit'
run_check "promotion/perft suite position 5 depth 3" 62379 $'position fen rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8\nperft 3\nquit'
run_check "middlegame/perft suite position 6 depth 3" 89890 $'position fen r4rk1/1pp1qppp/p1np1n2/2b1p1B1/2B1P1b1/P1NP1N2/1PP1QPPP/R4RK1 w - - 0 10\nperft 3\nquit'
version_output="$("$BIN" --version)"
[[ "$version_output" == "Calvin 6.1.1 C++ Native Port" ]] || { echo "FAIL: --version identity: $version_output" >&2; exit 1; }
echo "PASS: --version identity = Calvin 6.1.1"
uci_output="$(printf 'uci\nquit\n' | "$BIN")"
printf '%s\n' "$uci_output" | grep -q '^id name Calvin 6.1.1$' || { echo "FAIL: UCI engine identity missing version" >&2; exit 1; }
echo "PASS: UCI identity = Calvin 6.1.1"
option_count="$(printf '%s\n' "$uci_output" | grep -c '^option name ')"
[[ "$option_count" == 133 ]] || { echo "FAIL: expected 133 UCI options (5 built-in + 128 Java-exposed tunables), got $option_count" >&2; exit 1; }
echo "PASS: UCI option surface = $option_count"
params_output="$(printf 'setoption name LmrBase value 95\nparams\nquit\n' | "$BIN")"
param_count="$(printf '%s\n' "$params_output" | grep -Ec '^[A-Za-z0-9]+, int,')"
[[ "$param_count" == 128 ]] || { echo "FAIL: expected 128 Java-exposed SPSA parameters, got $param_count" >&2; exit 1; }
printf '%s\n' "$params_output" | grep -q '^LmrBase, int, 95,' || { echo "FAIL: tunable setoption did not update params output" >&2; exit 1; }
echo "PASS: 128 Java-exposed SPSA parameters and tunable setoption"
go_perft_output="$(printf 'position startpos\ngo perft 2\nquit\n' | "$BIN")"
printf '%s\n' "$go_perft_output" | grep -q '^Nodes searched: 400$' || { echo "FAIL: go perft root divide" >&2; exit 1; }
echo "PASS: go perft root divide"
filter_in="$(mktemp)"; filter_out="$(mktemp)"
python3 - "$filter_in" <<'PYDATA'
import sys
with open(sys.argv[1], 'w') as f:
    for i in range(10000): f.write(f"fen{i} | 100 | 0.5\n")
    f.write("filtered-high | 10000 | 0.5\n")
    f.write("filtered-result | 1000 | 0.0\n")
PYDATA
filter_log="$("$BIN" data-debugger "$filter_in" "$filter_out")"
[[ "$(wc -l < "$filter_out")" -eq 10000 ]] || { echo "FAIL: data-debugger complete-batch/filter semantics" >&2; rm -f "$filter_in" "$filter_out"; exit 1; }
printf 'tail | 100 | 0.5\n' > "$filter_in"
: > "$filter_out"
filter_log="$("$BIN" data-debugger "$filter_in" "$filter_out")"
[[ "$(wc -l < "$filter_out")" -eq 0 ]] || { echo "FAIL: Java-compatible DataDebugger should not flush a final partial batch" >&2; rm -f "$filter_in" "$filter_out"; exit 1; }
rm -f "$filter_in" "$filter_out"
echo "PASS: data-debugger Java-compatible filters, 10,000-row flush and final partial-batch behavior"
if ! printf 'verifyaccum\nquit\n' | "$BIN" | grep -q 'NNUE accumulator verification PASS'; then
  echo "FAIL: incremental NNUE accumulator updates" >&2; exit 1
fi
echo "PASS: incremental NNUE accumulator updates vs full refresh"
if ! printf 'verifybucketcache\nquit\n' | "$BIN" | grep -q 'NNUE input bucket cache verification PASS:'; then
  echo "FAIL: Finny input-bucket cache reuse vs uncached refresh" >&2; exit 1
fi
echo "PASS: Finny input-bucket cache reuse vs uncached refresh"
"$ROOT/test-native-fused-accumulator.sh"
"$ROOT/test-native-move-generated-accumulator.sh"
"$ROOT/test-java-fused-accumulator.sh"
if ! printf 'position fen 4k3/8/8/8/8/8/8/4K2R w - - 0 1\nverify-newgame\nquit\n' | "$BIN" | grep -q 'new-game TT reset verification PASS'; then
  echo "FAIL: ucinewgame must clear the shared TT and reset board/history" >&2; exit 1
fi
echo "PASS: ucinewgame shared-TT reset and board/history reset"
if ! printf 'verifynull\nquit\n' | "$BIN" | grep -q 'null-move verification PASS'; then
  echo "FAIL: Java-compatible null-move state/reset/undo" >&2; exit 1
fi
echo "PASS: Java-compatible null-move state/reset/undo"
if ! printf 'verifydraw\nquit\n' | "$BIN" | grep -q 'repetition verification PASS'; then
  echo "FAIL: Java-compatible single-repetition effective draw" >&2; exit 1
fi
echo "PASS: Java-compatible single-repetition effective draw"
if ! printf 'verify960\nquit\n' | "$BIN" | grep -q 'Chess960 verification PASS'; then
  echo "FAIL: Chess960 castling/FEN/undo/accumulator checks" >&2; exit 1
fi
echo "PASS: Chess960 castling/FEN/undo/accumulator checks"
run_picker_check() {
  local description="$1" position_command="$2" output
  output="$(printf '%s\n' "$position_command" 'verify-movepicker' 'quit' | "$BIN")"
  if ! printf '%s\n' "$output" | grep -q 'MovePicker verification PASS'; then
    echo "FAIL: MovePicker stages/filters: $description" >&2
    printf '%s\n' "$output" >&2
    exit 1
  fi
  echo "PASS: MovePicker stages/filters: $description"
}
run_picker_check "start position" 'position startpos'
run_picker_check "Kiwipete" 'position fen r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1'
run_picker_check "in-check evasions" 'position fen 4k3/8/8/8/8/8/4R3/4K3 b - - 0 1'
run_picker_check "promotion stages" 'position fen 8/P7/8/8/8/8/7p/4k2K w - - 0 1'
run_picker_check "discovered-check filter semantics" 'position fen 4k3/8/8/8/4B3/8/8/K3R3 w - - 0 1'
if ! printf 'verify-movegen\nquit\n' | "$BIN" | grep -q 'MoveGenerator verification PASS: 107648 exhaustive rook/bishop blocker subsets'; then
  echo "FAIL: Java magic slider-table exhaustive verification" >&2; exit 1
fi
echo "PASS: Java magic rook/bishop tables (107,648 blocker subsets)"
# Exact Java runtime move-generator differential; independent of NNUE availability.
if command -v javac >/dev/null 2>&1 && command -v java >/dev/null 2>&1; then
  "$ROOT/test-java-fen.sh"
  "$ROOT/test-java-fen-roundtrip.sh"
  "$ROOT/test-java-movegen.sh"
  "$ROOT/test-java-perft.sh"
  "$ROOT/test-java-search.sh"
  "$ROOT/test-java-uci-command.sh"
  "$ROOT/test-java-feature-index.sh"
  "$ROOT/test-java-move-execution-parity.sh"
  "$ROOT/test-java-king-state.sh"
else
  echo "SKIP: Java move-generation/search differentials (JDK 17 javac/java not available)"
fi
"$ROOT/test-native-king-refresh.sh"
