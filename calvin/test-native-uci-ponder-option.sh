#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CALVIN="$ROOT/calvin"
for tool in g++ python3; do
  command -v "$tool" >/dev/null 2>&1 || { echo "SKIP: Ponder option test requires $tool"; exit 0; }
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
  "$CALVIN/calvin.cpp" -o "$TMP/work/calvin-uci-ponder-option"
python3 - "$TMP/work/calvin-uci-ponder-option" "$TMP/work" <<'PY'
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
def read_until(predicate, timeout, label):
    deadline = time.monotonic() + timeout
    while True:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise SystemExit(f"FAIL: timeout waiting for {label}")
        try:
            line = lines.get(timeout=remaining)
        except queue.Empty:
            raise SystemExit(f"FAIL: timeout waiting for {label}")
        if line is None:
            raise SystemExit(f"FAIL: engine closed stdout while waiting for {label}")
        if predicate(line):
            return line
def wait_bestmove(timeout, label):
    return read_until(lambda line: line.startswith("bestmove "), timeout, label)
try:
    send("uci")
    read_until(lambda line: line == "uciok", 5, "uciok")
    send("isready")
    read_until(lambda line: line == "readyok", 5, "readyok")
    send("position startpos")

    # Ponder defaults to false. A non-compliant GUI's `go ponder` must not
    # suspend the clock; it is handled as a normal timed search.
    send("go ponder wtime 2000 btime 2000 winc 0 binc 0")
    normal_best = wait_bestmove(1.5, "normal bestmove with Ponder disabled")
    print(f"PASS: default Ponder=false ignores speculative mode ({normal_best})")

    # Enabling Ponder makes the same command speculative: elapsed ponder time
    # must not consume the post-ponder clock budget.
    send("setoption name Ponder value true")
    send("position startpos")
    send("go ponder wtime 2000 btime 2000 winc 0 binc 0")
    read_until(lambda line: line.startswith("info depth "), 5, "ponder search info")
    time.sleep(0.35)
    hit_at = time.monotonic()
    send("ponderhit")
    wait_bestmove(2.0, "bestmove after enabled ponderhit")
    elapsed = time.monotonic() - hit_at
    if elapsed < 0.025 or elapsed > 1.5:
        raise SystemExit(f"FAIL: enabled ponder clock behavior out of bounds ({elapsed:.3f}s)")
    print(f"PASS: Ponder=true honors ponderhit and starts clock then ({elapsed:.3f}s)")

    # Turning the option off restores ordinary behavior on the next search.
    send("setoption name Ponder value false")
    send("position startpos")
    send("go ponder wtime 2000 btime 2000 winc 0 binc 0")
    wait_bestmove(1.5, "bestmove after disabling Ponder")
    print("PASS: Ponder=false takes effect on subsequent searches")
    send("quit")
    if p.wait(timeout=5) != 0:
        raise SystemExit("FAIL: engine exited with nonzero status")
    print("NOTE: zero-filled NNUE sidecar is a startup/protocol fixture, not an evaluation test")
finally:
    if p.poll() is None:
        p.kill()
        p.wait()
PY
