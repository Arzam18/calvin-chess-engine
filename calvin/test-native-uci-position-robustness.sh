#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CALVIN="$ROOT/calvin"
for tool in g++ python3; do
  command -v "$tool" >/dev/null 2>&1 || { echo "SKIP: UCI position robustness test requires $tool"; exit 0; }
done
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/work"
python3 - "$TMP/work/calvin1024_16b_hobbes_data.nnue" <<'PY'
import pathlib, sys
# Startup fixture only; this test does not exercise NNUE evaluation quality.
size = (16 * 768 * 1024 + 1024 + 2 * 1024 + 1) * 2
pathlib.Path(sys.argv[1]).write_bytes(bytes(size))
PY
g++ -std=c++17 -O2 -DNDEBUG -pthread -Wall -Wextra -Wpedantic \
  "$CALVIN/calvin.cpp" -o "$TMP/work/calvin-position-test"
python3 - "$TMP/work/calvin-position-test" "$TMP/work" <<'PY'
import subprocess, sys
binary, cwd = sys.argv[1:]
commands = [
    "position startpos moves e2e4 e7e5",
    "fen",
    # A rejected FEN must not replace the previously valid board.
    "position fen this-is-not-a-fen",
    "fen",
    # Missing FEN payload must also leave the current board intact.
    "position fen",
    "fen",
    # A valid FEN with a legal move sequence must apply each move in order.
    "position startpos moves e2e4 e7e5 g1f3",
    "fen",
    # A new position command must discard the previous move history/state.
    "position startpos",
    "fen",
    "quit",
]
run = subprocess.run([binary], cwd=cwd, input="\n".join(commands) + "\n",
                     text=True, capture_output=True, timeout=60)
if run.returncode:
    print(run.stdout)
    print(run.stderr, file=sys.stderr)
    raise SystemExit(f"FAIL: engine exited with status {run.returncode}")
out = run.stdout.splitlines()
expected = [
    "rnbqkbnr/pppp1ppp/8/4p3/4P3/8/PPPP1PPP/RNBQKBNR w KQkq e3 0 2",
    "rnbqkbnr/pppp1ppp/8/4p3/4P3/8/PPPP1PPP/RNBQKBNR w KQkq e3 0 2",
    "rnbqkbnr/pppp1ppp/8/4p3/4P3/8/PPPP1PPP/RNBQKBNR w KQkq e3 0 2",
    "rnbqkbnr/pppp1ppp/8/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R b KQkq - 1 2",
    "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
]
actual = [line for line in out if line.startswith("rnbqkbnr/")]
if actual != expected:
    print("--- engine stdout ---")
    print(run.stdout)
    print("--- engine stderr ---", file=sys.stderr)
    print(run.stderr, file=sys.stderr)
    raise SystemExit(f"FAIL: unexpected FEN sequence\nexpected={expected}\nactual={actual}")
if not any("error: invalid FEN" in line for line in out):
    raise SystemExit("FAIL: malformed FEN rejection was not reported")
if not any("error: missing FEN" in line for line in out):
    raise SystemExit("FAIL: missing FEN payload was not reported")
print("PASS: malformed FEN leaves the previously accepted position unchanged")
print("PASS: missing FEN payload leaves the previously accepted position unchanged")
print("PASS: legal moves following startpos are applied in sequence")
print("PASS: a new position command resets the previous board state")
print("NOTE: zero-filled NNUE sidecar is a startup fixture only; no evaluation-quality claim")
PY
