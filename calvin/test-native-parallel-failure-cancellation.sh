#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CALVIN="$ROOT/calvin"
for tool in g++ python3; do
  command -v "$tool" >/dev/null 2>&1 || { echo "SKIP: parallel failure test requires $tool"; exit 0; }
done
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/work"
python3 - "$TMP/work/calvin1024_16b_hobbes_data.nnue" <<'PY'
import pathlib, sys
size = (16 * 768 * 1024 + 1024 + 2 * 1024 + 1) * 2
pathlib.Path(sys.argv[1]).write_bytes(bytes(size))
PY
g++ -std=c++17 -O2 -DNDEBUG -DCALVIN_TEST_WORKER_FAILURE -pthread -Wall -Wextra -Wpedantic \
  "$CALVIN/calvin.cpp" -o "$TMP/work/calvin-parallel-failure-test"
python3 - "$TMP/work/calvin-parallel-failure-test" "$TMP/work" <<'PY'
import os, queue, subprocess, sys, threading, time
binary, cwd = sys.argv[1:]
LEGAL_STARTPOS = {
    "a2a3", "a2a4", "b2b3", "b2b4", "c2c3", "c2c4", "d2d3", "d2d4",
    "e2e3", "e2e4", "f2f3", "f2f4", "g2g3", "g2g4", "h2h3", "h2h4",
    "b1a3", "b1c3", "g1f3", "g1h3",
}
def check_worker_failure(worker_id):
    env = os.environ.copy()
    env["CALVIN_TEST_THROW_WORKER"] = str(worker_id)
    p = subprocess.Popen([binary], cwd=cwd, env=env, stdin=subprocess.PIPE,
                         stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                         text=True, bufsize=1)
    lines = queue.Queue()
    def reader():
        for line in p.stdout:
            lines.put(line.rstrip("\n"))
        lines.put(None)
    threading.Thread(target=reader, daemon=True).start()
    def wait_for_bestmove(deadline, label):
        seen = []
        while time.monotonic() < deadline:
            try: line = lines.get(timeout=max(0.01, deadline-time.monotonic()))
            except queue.Empty: break
            if line is None: break
            seen.append(line)
            if line.startswith("bestmove "):
                return line.split()[1], seen
        raise SystemExit(f"FAIL: {label} did not return bestmove; output={seen}")
    try:
        p.stdin.write("setoption name Threads value 3\nposition startpos\ngo infinite\n")
        p.stdin.flush()
        deadline = time.monotonic() + 12
        seen = []
        while time.monotonic() < deadline:
            try: line = lines.get(timeout=max(0.01, deadline-time.monotonic()))
            except queue.Empty: break
            if line is None: break
            seen.append(line)
            if line.startswith("bestmove "): break
        if not any("injected parallel worker failure" in x for x in seen):
            raise SystemExit(f"FAIL: worker {worker_id} failure was not reported; output={seen}")
        first = next((x.split()[1] for x in seen if x.startswith("bestmove ")), None)
        if first not in LEGAL_STARTPOS:
            raise SystemExit(f"FAIL: worker {worker_id} returned illegal fallback/result {first!r}; output={seen}")
        if p.poll() is not None:
            raise SystemExit(f"FAIL: engine exited unexpectedly after worker {worker_id} failure")
        # The fault injection is one-shot: a healthy single-thread search must
        # complete in the same process, proving stop state and worker lifecycle recover.
        p.stdin.write("setoption name Threads value 1\nposition startpos\ngo depth 2\n")
        p.stdin.flush()
        second, followup = wait_for_bestmove(time.monotonic() + 12,
                                             f"worker {worker_id} follow-up search")
        if second not in LEGAL_STARTPOS:
            raise SystemExit(f"FAIL: follow-up search returned illegal move {second!r}; output={followup}")
        p.stdin.write("quit\n")
        p.stdin.flush()
        try: code = p.wait(timeout=8)
        except subprocess.TimeoutExpired:
            p.kill(); p.wait()
            raise SystemExit(f"FAIL: worker {worker_id} failure left a stuck worker at shutdown")
        if code != 0:
            raise SystemExit(f"FAIL: engine exit status {code} after worker {worker_id} failure")
        print(f"PASS: worker {worker_id} exception cancels peers and returns a legal bestmove")
        print(f"PASS: worker {worker_id} failure is followed by a legal single-thread search and clean shutdown")
    finally:
        if p.poll() is None:
            p.kill(); p.wait()
for worker in (0, 1, 2):
    check_worker_failure(worker)
print("NOTE: injected failures are one-shot and compiled only into this test binary; release builds contain no fault-injection path")
print("NOTE: zero-filled NNUE sidecar is a startup/protocol fixture, not an evaluation test")
PY
