#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CALVIN="$ROOT/calvin"
for tool in g++ python3; do
  command -v "$tool" >/dev/null 2>&1 || { echo "SKIP: UCI stop/time test requires $tool"; exit 0; }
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
  "$CALVIN/calvin.cpp" -o "$TMP/work/calvin-uci-stop-test"
python3 - "$TMP/work/calvin-uci-stop-test" "$TMP/work" <<'PY'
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
def until_bestmove(timeout, label):
    deadline = time.monotonic() + timeout
    seen = []
    while True:
        line = next_line(deadline, label)
        seen.append(line)
        if line.startswith("bestmove "):
            return seen
try:
    send("uci")
    deadline = time.monotonic() + 5
    saw_uciok = False
    while time.monotonic() < deadline:
        if next_line(deadline, "uciok") == "uciok":
            saw_uciok = True
            break
    if not saw_uciok:
        raise SystemExit("FAIL: UCI handshake did not complete")
    send("isready")
    if next_line(time.monotonic() + 5, "readyok") != "readyok":
        raise SystemExit("FAIL: ready handshake did not complete")

    send("position startpos")
    send("go infinite")
    time.sleep(0.15)
    send("stop")
    until_bestmove(15, "stop cancellation")
    print("PASS: stop interrupts an infinite search and returns bestmove")

    send("go movetime 40")
    until_bestmove(15, "movetime search")
    print("PASS: movetime search completes with bestmove")

    send("go infinite")
    time.sleep(0.1)
    send("quit")
    try:
        code = p.wait(timeout=15)
    except subprocess.TimeoutExpired:
        p.kill()
        raise SystemExit("FAIL: quit did not join and terminate the active search")
    if code != 0:
        raise SystemExit(f"FAIL: engine exited with status {code}")
    print("PASS: quit safely terminates while a search is active")
    print("NOTE: zero-filled NNUE sidecar is a protocol/startup fixture, not an evaluation test")
finally:
    if p.poll() is None:
        p.kill()
        p.wait()
PY
