#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CALVIN="$ROOT/calvin"
for tool in g++ python3; do
  command -v "$tool" >/dev/null 2>&1 || { echo "SKIP: native UCI Threads test requires $tool"; exit 0; }
done
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/work"
# Startup fixture only; this test measures UCI worker lifecycle, not NNUE quality.
python3 - "$TMP/work/calvin1024_16b_hobbes_data.nnue" <<'PY'
import pathlib, sys
size = (16 * 768 * 1024 + 1024 + 2 * 1024 + 1) * 2
pathlib.Path(sys.argv[1]).write_bytes(bytes(size))
PY
g++ -std=c++17 -O2 -DNDEBUG -DCALVIN_SEARCH_DEBUG -pthread -Wall -Wextra -Wpedantic \
  "$CALVIN/calvin.cpp" -o "$TMP/work/calvin-uci-threads-test"
python3 - "$TMP/work/calvin-uci-threads-test" "$TMP/work" <<'PY'
import re, subprocess, sys
binary, cwd = sys.argv[1:]
commands = [
    "uci",
    "setoption name Threads value 2", "position startpos", "go depth 1", "fen",
    "setoption name Threads value 4", "position startpos", "go depth 1", "fen",
    # Reconfigure during an active search: setoption must stop/join it first.
    "setoption name Threads value 1", "position startpos", "go infinite",
    "setoption name Threads value 3", "position startpos", "go depth 1", "fen",
    # Invalid values must leave the currently configured worker count unchanged.
    "setoption name Threads value 0", "position startpos", "go depth 1", "fen",
    "setoption name Threads value 513", "position startpos", "go depth 1", "fen",
    "setoption name Threads value 1", "position startpos", "go depth 1", "fen",
    "quit",
]
run = subprocess.run([binary], cwd=cwd, input="\n".join(commands)+"\n", text=True,
                     capture_output=True, timeout=240)
if run.returncode:
    print(run.stdout); print(run.stderr, file=sys.stderr)
    raise SystemExit(f"FAIL: engine exited with status {run.returncode}")
def require(ok, message):
    if not ok:
        print("--- stdout ---"); print(run.stdout)
        print("--- stderr ---", file=sys.stderr); print(run.stderr, file=sys.stderr)
        raise SystemExit("FAIL: "+message)
# Debug records are emitted once by each actual Searcher worker after join.
groups=[]; current=[]
for line in run.stderr.splitlines():
    m=re.search(r"PARALLEL_THREAD (\d+)", line)
    if m:
        idx=int(m.group(1))
        if idx==0 and current:
            groups.append(current); current=[]
        current.append(idx)
if current: groups.append(current)
expected=[2,4,1,3,3,3,1]
actual=[len(g) for g in groups]
require(actual==expected, f"worker counts per search were {actual}, expected {expected}")
for group, count in zip(groups, expected):
    require(sorted(group)==list(range(count)), f"worker IDs {group} do not match configured count {count}")
require(any("thread count 0 not in valid range" in line for line in run.stdout.splitlines()), "zero thread count was not rejected")
require(any("thread count 513 not in valid range" in line for line in run.stdout.splitlines()), "513 threads was not rejected")
require(run.stdout.count("bestmove ")>=7, "one or more configured searches did not finish with bestmove")
require("info string Threads 2" in run.stdout and "info string Threads 4" in run.stdout and
        "info string Threads 3" in run.stdout and "info string Threads 1" in run.stdout,
        "valid Threads option changes were not acknowledged")
print("PASS: configured 1, 2, 3, and 4 worker counts match actual search workers")
print("PASS: changing Threads during an active search stops and joins before rebuilding")
print("PASS: invalid thread counts 0 and 513 are rejected without changing worker count")
print("PASS: repeated worker rebuilds complete searches and return bestmove")
print("NOTE: zero-filled NNUE sidecar is a startup fixture only; no evaluation-quality claim")
PY
