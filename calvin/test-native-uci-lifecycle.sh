#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CALVIN="$ROOT/calvin"
for tool in g++ python3; do
  command -v "$tool" >/dev/null 2>&1 || { echo "SKIP: native UCI lifecycle test requires $tool"; exit 0; }
done
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/work"
# A zero-filled sidecar is only a startup fixture. This test exercises UCI and
# board/search lifecycle behavior, not NNUE strength or official-network parity.
python3 - "$TMP/work/calvin1024_16b_hobbes_data.nnue" <<'PY'
import pathlib, sys
size = (16 * 768 * 1024 + 1024 + 2 * 1024 + 1) * 2
pathlib.Path(sys.argv[1]).write_bytes(bytes(size))
PY
g++ -std=c++17 -O2 -DNDEBUG -pthread -Wall -Wextra -Wpedantic \
  "$CALVIN/calvin.cpp" -o "$TMP/work/calvin-uci-test"
python3 - "$TMP/work/calvin-uci-test" "$TMP/work" <<'PY'
import subprocess, sys
binary, cwd = sys.argv[1:]
commands = [
    "uci",
    "isready",
    "setoption name Hash value 8",
    "setoption name Threads value 1",
    "setoption name UCI_Chess960 value true",
    "setoption name UCI_Chess960 value false",
    "position startpos moves e2e4 e7e5",
    "fen",
    "go depth 2",
    # fen joins the active search before reading the board, giving this test
    # a deterministic completion boundary and requiring a bestmove response.
    "fen",
    "position startpos moves g1f3 g8f6",
    "ucinewgame",
    "fen",
    "quit",
]
run = subprocess.run([binary], cwd=cwd, input="\n".join(commands) + "\n",
                     text=True, capture_output=True, timeout=180)
if run.returncode:
    print(run.stdout)
    print(run.stderr, file=sys.stderr)
    raise SystemExit(f"FAIL: engine exited with status {run.returncode}")
out = run.stdout.splitlines()
def require(predicate, message):
    if not predicate:
        print("--- engine stdout ---")
        print(run.stdout)
        print("--- engine stderr ---", file=sys.stderr)
        print(run.stderr, file=sys.stderr)
        raise SystemExit("FAIL: " + message)
require(bool(out) and out[0] == "id name Calvin 6.1.1", "non-UCI startup banner polluted stdout before the UCI handshake")
require("id name Calvin 6.1.1" in out, "uci identification missing")
require("uciok" in out, "uciok missing")
require("readyok" in out, "isready/readyok handshake failed")
require(any(line == "info string Hash 8" for line in out), "Hash option was not applied")
require(any(line == "info string Threads 1" for line in out), "Threads option was not applied")
require(any("UCI_Chess960 true" in line for line in out), "Chess960 enable was not applied")
require(any("UCI_Chess960 false" in line for line in out), "Chess960 disable was not applied")
expected_after_moves = "rnbqkbnr/pppp1ppp/8/4p3/4P3/8/PPPP1PPP/RNBQKBNR w KQkq e3 0 2"
expected_start = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"
require(expected_after_moves in out, "position startpos moves did not produce expected FEN")
require(any(line.startswith("bestmove ") for line in out), "go depth 2 did not emit bestmove")
require(out.count(expected_start) >= 1, "ucinewgame did not restore the initial position")
print("PASS: UCI identification and ready handshake")
print("PASS: Hash, Threads, and UCI_Chess960 option changes")
print("PASS: position startpos moves and FEN serialization")
print("PASS: depth-2 search completed with bestmove")
print("PASS: ucinewgame restored the standard starting position")
print("NOTE: zero-filled NNUE sidecar is a startup fixture only; no evaluation-quality claim")
PY
