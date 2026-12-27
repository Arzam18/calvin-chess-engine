#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CALVIN="$ROOT/calvin"
for tool in g++ python3; do
  command -v "$tool" >/dev/null 2>&1 || { echo "SKIP: ponderhit clock test requires $tool"; exit 0; }
done
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/work"
python3 - "$TMP/work/calvin1024_16b_hobbes_data.nnue" <<'PY'
import pathlib, sys
size = (16 * 768 * 1024 + 1024 + 2 * 1024 + 1) * 2
pathlib.Path(sys.argv[1]).write_bytes(bytes(size))
PY
g++ -std=c++17 -O2 -DNDEBUG -pthread -Wall -Wextra -Wpedantic \
  "$CALVIN/calvin.cpp" -o "$TMP/work/calvin-uci-ponder-test"
python3 - "$TMP/work/calvin-uci-ponder-test" "$TMP/work" <<'PY'
import queue, subprocess, sys, threading, time
binary, cwd = sys.argv[1:]
p = subprocess.Popen([binary], cwd=cwd, stdin=subprocess.PIPE,
                     stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                     text=True, bufsize=1)
lines = queue.Queue()
def reader():
    for line in p.stdout:
        lines.put(line.rstrip("\n"))
    lines.put(None)
threading.Thread(target=reader, daemon=True).start()
def send(command):
    p.stdin.write(command + "\n")
    p.stdin.flush()
def next_line(deadline, label):
    remaining = deadline - time.monotonic()
    if remaining <= 0:
        raise SystemExit(f"FAIL: timeout waiting for {label}")
    try:
        line = lines.get(timeout=remaining)
    except queue.Empty:
        raise SystemExit(f"FAIL: timeout waiting for {label}")
    if line is None:
        raise SystemExit(f"FAIL: engine closed stdout while waiting for {label}")
    return line
def wait_bestmove(timeout, label):
    deadline = time.monotonic() + timeout
    while True:
        line = next_line(deadline, label)
        if line.startswith("bestmove "):
            return line
try:
    send("uci")
    deadline = time.monotonic() + 5
    while next_line(deadline, "uciok") != "uciok":
        pass
    send("isready")
    if next_line(time.monotonic() + 5, "readyok") != "readyok":
        raise SystemExit("FAIL: ready handshake did not complete")

    send("setoption name Ponder value true")
    send("position startpos")
    send("go ponder wtime 2000 btime 2000 winc 0 binc 0")
    deadline = time.monotonic() + 5
    while True:
        line = next_line(deadline, "first ponder search info")
        if line.startswith("info depth "):
            break
    time.sleep(0.35)  # Longer than the allocated hard budget; pondering must not consume it.
    hit_at = time.monotonic()
    send("ponderhit")
    wait_bestmove(2.0, "bestmove after ponderhit")
    elapsed = time.monotonic() - hit_at
    if elapsed < 0.025:
        raise SystemExit(f"FAIL: ponder clock was already expired at ponderhit ({elapsed:.3f}s)")
    if elapsed > 1.5:
        raise SystemExit(f"FAIL: search did not honor the post-ponder clock budget ({elapsed:.3f}s)")
    print(f"PASS: ponder time is excluded; clock starts at ponderhit ({elapsed:.3f}s after hit)")

    send("go ponder infinite")
    time.sleep(0.15)
    send("ponderhit")
    # An infinite search must remain active after ponderhit until explicitly stopped.
    try:
        line = lines.get(timeout=0.12)
    except queue.Empty:
        line = None
    if line is not None and line.startswith("bestmove "):
        raise SystemExit("FAIL: go ponder infinite ended automatically after ponderhit")
    send("stop")
    wait_bestmove(5, "stop after infinite ponderhit")
    print("PASS: ponderhit does not terminate a search declared infinite")
    send("quit")
    if p.wait(timeout=5) != 0:
        raise SystemExit("FAIL: engine exited with nonzero status")
    print("NOTE: zero-filled NNUE sidecar is a protocol/startup fixture, not an evaluation test")
finally:
    if p.poll() is None:
        p.kill()
        p.wait()
PY
