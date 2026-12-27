#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CALVIN="$ROOT/calvin"
for tool in g++ python3; do
  command -v "$tool" >/dev/null 2>&1 || { echo "SKIP: UCI search-limit test requires $tool"; exit 0; }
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
  "$CALVIN/calvin.cpp" -o "$TMP/work/calvin-uci-limits-test"
python3 - "$TMP/work/calvin-uci-limits-test" "$TMP/work" <<'PY'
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
def send(s):
    p.stdin.write(s + "\n"); p.stdin.flush()
def next_line(deadline, label):
    remaining = deadline-time.monotonic()
    if remaining <= 0: raise SystemExit("FAIL: timeout waiting for "+label)
    try: line=lines.get(timeout=remaining)
    except queue.Empty: raise SystemExit("FAIL: timeout waiting for "+label)
    if line is None: raise SystemExit("FAIL: stdout closed waiting for "+label)
    return line
def wait_bestmove(label, timeout=20):
    deadline=time.monotonic()+timeout; seen=[]
    while True:
        line=next_line(deadline,label); seen.append(line)
        if line.startswith("bestmove "): return seen
try:
    send("uci")
    deadline=time.monotonic()+5
    while next_line(deadline,"uciok") != "uciok": pass
    send("isready")
    if next_line(time.monotonic()+5,"readyok") != "readyok": raise SystemExit("FAIL: readyok")

    send("position startpos")
    send("go depth 1")
    depth_lines=wait_bestmove("depth-limited search")
    if not any(x.startswith("bestmove ") for x in depth_lines):
        raise SystemExit("FAIL: depth-limited search did not return bestmove")
    print("PASS: go depth 1 completes with bestmove")

    send("position startpos")
    send("go searchmoves e2e4")
    restricted=wait_bestmove("searchmoves restriction")
    best=next(x for x in restricted if x.startswith("bestmove ")).split()[1]
    if best != "e2e4": raise SystemExit("FAIL: searchmoves e2e4 returned "+best)
    print("PASS: searchmoves restricts bestmove to the requested legal move")

    send("position startpos")
    send("go nodes 500")
    node_lines=wait_bestmove("node-limited search",30)
    infos=[x for x in node_lines if x.startswith("info ") and " nodes " in x]
    if not infos: raise SystemExit("FAIL: node-limited search emitted no node statistics")
    print("PASS: go nodes 500 terminates and returns bestmove")

    send("position startpos")
    send("go searchmoves e2e4 d2d4 depth 2")
    allowed=wait_bestmove("multi-move searchmoves")
    best=next(x for x in allowed if x.startswith("bestmove ")).split()[1]
    if best not in ("e2e4","d2d4"):
        raise SystemExit("FAIL: bestmove escaped searchmoves set: "+best)
    print("PASS: multi-move searchmoves keeps bestmove inside the allowed set")

    send("quit")
    code=p.wait(timeout=10)
    if code: raise SystemExit("FAIL: engine exit status "+str(code))
finally:
    if p.poll() is None: p.kill(); p.wait()
PY
