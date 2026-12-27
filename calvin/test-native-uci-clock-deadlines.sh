#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CALVIN="$ROOT/calvin"
for tool in g++ python3; do
  command -v "$tool" >/dev/null 2>&1 || { echo "SKIP: UCI clock-deadline test requires $tool"; exit 0; }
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
  "$CALVIN/calvin.cpp" -o "$TMP/work/calvin-uci-clock-deadline-test"
python3 - "$TMP/work/calvin-uci-clock-deadline-test" "$TMP/work" <<'PY'
import queue, subprocess, sys, threading, time
binary, cwd = sys.argv[1:]
p = subprocess.Popen([binary], cwd=cwd, stdin=subprocess.PIPE,
                     stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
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
def read_until(predicate, timeout, label):
    deadline = time.monotonic() + timeout
    seen = []
    while True:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise SystemExit(f"FAIL: timeout waiting for {label}; received {seen[-8:]}")
        try:
            line = lines.get(timeout=remaining)
        except queue.Empty:
            raise SystemExit(f"FAIL: timeout waiting for {label}; received {seen[-8:]}")
        if line is None:
            raise SystemExit(f"FAIL: engine exited while waiting for {label}")
        seen.append(line)
        if predicate(line):
            return seen

def handshake():
    send("uci")
    read_until(lambda s: s == "uciok", 8, "uciok")
    send("isready")
    read_until(lambda s: s == "readyok", 8, "readyok")

def timed_search(position, go, label, ceiling=1.5):
    send(position)
    # Let the command enter the engine before starting the elapsed timer.
    start = time.monotonic()
    send(go)
    seen = read_until(lambda s: s.startswith("bestmove "), ceiling, label)
    elapsed = time.monotonic() - start
    if elapsed > ceiling:
        raise SystemExit(f"FAIL: {label} exceeded {ceiling:.2f}s ({elapsed:.3f}s)")
    return elapsed, seen

try:
    handshake()
    # The black clock is deliberately much shorter than White's. The position
    # after e2e4 makes Black the side to move, so its clock must govern.
    elapsed, output = timed_search(
        "position startpos moves e2e4",
        "go wtime 60000 btime 1200 winc 10000 binc 0",
        "black-to-move asymmetric clock", 1.5)
    print(f"PASS: black-to-move search obeys the short black clock ({elapsed:.3f}s)")

    # The white clock is now the short one and White is to move.
    elapsed, output = timed_search(
        "position startpos",
        "go wtime 1200 btime 60000 winc 0 binc 10000",
        "white-to-move asymmetric clock", 1.5)
    print(f"PASS: white-to-move search obeys the short white clock ({elapsed:.3f}s)")

    # Explicit movetime must continue to be honored independently of clock fields.
    elapsed, output = timed_search(
        "position startpos",
        "go movetime 120 wtime 60000 btime 60000",
        "explicit movetime precedence", 1.5)
    print(f"PASS: explicit movetime search terminates ({elapsed:.3f}s)")
    send("quit")
    p.wait(timeout=5)
    print("NOTE: zero-filled NNUE sidecar is a UCI/startup fixture, not an evaluation test")
finally:
    if p.poll() is None:
        p.kill()
        p.wait()
PY
