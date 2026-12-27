#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CALVIN="$ROOT/calvin"
for tool in g++ python3; do
  command -v "$tool" >/dev/null 2>&1 || { echo "SKIP: parallel result test requires $tool"; exit 0; }
done
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/work"
# Startup fixture only; the test checks search-result coordination, not NNUE quality.
python3 - "$TMP/work/calvin1024_16b_hobbes_data.nnue" <<'PY'
import pathlib, sys
size = (16 * 768 * 1024 + 1024 + 2 * 1024 + 1) * 2
pathlib.Path(sys.argv[1]).write_bytes(bytes(size))
PY
g++ -std=c++17 -O2 -DNDEBUG -DCALVIN_SEARCH_DEBUG -DCALVIN_TESTING -pthread -Wall -Wextra -Wpedantic \
  "$CALVIN/calvin.cpp" -o "$TMP/work/calvin-parallel-result-test"
"$TMP/work/calvin-parallel-result-test" --selftest-parallel-result
python3 - "$TMP/work/calvin-parallel-result-test" "$TMP/work" <<'PY'
import re, subprocess, sys
binary, cwd = sys.argv[1:]
commands = [
    "uci", "setoption name Threads value 3", "position startpos",
    "go depth 3 searchmoves e2e4 d2d4", "quit"
]
run = subprocess.run([binary], cwd=cwd, input="\n".join(commands)+"\n", text=True,
                     capture_output=True, timeout=90)
if run.returncode:
    print(run.stdout); print(run.stderr, file=sys.stderr)
    raise SystemExit(f"FAIL: engine exited with status {run.returncode}")
threads=[]
for line in run.stderr.splitlines():
    m=re.search(r"PARALLEL_THREAD (\d+) depth=(\d+) score=(-?\d+) move=(\S+) nodes=(\d+) seldepth=(\d+)", line)
    if m: threads.append(tuple(map(lambda x: int(x) if x.isdigit() or (x.startswith('-') and x[1:].isdigit()) else x, m.groups())))
summary=re.search(r"PARALLEL_RESULT selected=(\d+) depth=(\d+) score=(-?\d+) move=(\S+) nodes=(\d+) seldepth=(\d+)", run.stderr)
if len(threads)!=3:
    raise SystemExit(f"FAIL: expected 3 worker summaries, got {len(threads)}; stderr={run.stderr}")
if not summary:
    raise SystemExit(f"FAIL: selected-result summary missing; stderr={run.stderr}")
idx,depth,score,move,nodes,seldepth=summary.groups()
idx,depth,score,nodes,seldepth=map(int,(idx,depth,score,nodes,seldepth))
expected_idx=max(range(len(threads)), key=lambda i:(threads[i][1],i))
if idx!=expected_idx:
    raise SystemExit(f"FAIL: selected worker {idx}, expected {expected_idx} from depth/tie policy")
chosen=threads[idx]
if (depth,score,move,seldepth)!=(chosen[1],chosen[2],chosen[3],chosen[5]):
    raise SystemExit("FAIL: selected depth/score/move/seldepth do not match selected worker")
if nodes!=sum(t[4] for t in threads):
    raise SystemExit(f"FAIL: aggregate nodes {nodes} != worker sum {sum(t[4] for t in threads)}")
best=re.search(r"^bestmove (\S+)",run.stdout,re.M)
if not best or best.group(1) not in {"e2e4","d2d4"}:
    raise SystemExit(f"FAIL: final bestmove is missing or outside searchmoves: {run.stdout}")
if best.group(1)!=move:
    raise SystemExit(f"FAIL: UCI bestmove {best.group(1)} differs from selected worker move {move}")
print("PASS: runtime selects the deepest worker, with the later worker winning equal-depth ties")
print("PASS: selected result fields match the selected worker and aggregate nodes sum all workers")
print("PASS: UCI bestmove matches the selected result and respects searchmoves")
print("NOTE: zero-filled NNUE sidecar is a startup fixture only; no evaluation-quality claim")
PY
