#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CALVIN="$ROOT/calvin"
for tool in javac java g++ python3; do
  command -v "$tool" >/dev/null 2>&1 || { echo "SKIP: Java/C++ search differential requires $tool"; exit 0; }
done
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/classes" "$TMP/native-work"
# The source archive omits the official NNUE. This deterministic all-zero fixture
# enables search-mechanics comparison only; it is created in the temporary test dir.
python3 - "$TMP/classes/calvin1024_16b_hobbes_data.nnue" "$TMP/native-work/calvin1024_16b_hobbes_data.nnue" <<'PY'
import pathlib, sys
size = (16 * 768 * 1024 + 1024 + 2 * 1024 + 1) * 2
for name in sys.argv[1:]:
    pathlib.Path(name).write_bytes(bytes(size))
PY
find "$ROOT/src/main/java" -name '*.java' -print0 | xargs -0 javac --add-modules jdk.incubator.vector -d "$TMP/classes"
javac --add-modules jdk.incubator.vector -cp "$TMP/classes" -d "$TMP/classes" "$CALVIN/JavaSearchParityDriver.java"
g++ -std=c++17 -O1 -DNDEBUG -pthread -Wall -Wextra -Wpedantic -DCALVIN_SEARCH_DEBUG \
  "$CALVIN/calvin.cpp" -o "$TMP/native-work/calvin-search-test"
python3 - "$TMP/classes" "$TMP/native-work/calvin-search-test" "$TMP/native-work" <<'PY'
import re, subprocess, sys
classes, binary, cwd = sys.argv[1:]
java = ["java", "--add-modules", "jdk.incubator.vector", "-cp", classes,
        "com.kelseyde.calvin.search.JavaSearchParityDriver"]
positions = {
    "start position": "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
    "Kiwipete": "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
    "en-passant endgame": "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1",
    "promotion and castling": "r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1",
    "middlegame": "r4rk1/1pp1qppp/p1np1n2/2b1p1B1/2B1P1b1/P1NP1N2/1PP1QPPP/R4RK1 w - - 0 10",
    "in-check": "4k3/8/8/8/8/8/4R3/4K3 b - - 0 1",
    "mate-tactic": "6k1/5ppp/8/8/8/8/5PPP/6KQ w - - 0 1",
    "open-rook castling": "r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1",
}
info_re = re.compile(r"info depth (\d+).*?score cp (-?\d+).*?nodes (\d+)")
root_re = re.compile(r"^ROOTMOVE (\S+) (\d+)$", re.M)
result_re = re.compile(r"^RESULT depth=(\d+) score=(-?\d+) move=(\S+) nodes=(\d+) seldepth=(\d+)$", re.M)
for label, fen in positions.items():
    j = subprocess.run(java + ["7", fen], text=True, capture_output=True, check=True, timeout=90)
    java_info = [(int(d), int(s), int(n)) for d, s, n in info_re.findall(j.stdout)]
    java_roots = {m: int(n) for m, n in root_re.findall(j.stdout)}
    java_result = result_re.search(j.stdout)
    if not java_result:
        raise SystemExit(f"FAIL: {label}: Java oracle produced no final result")

    p = subprocess.Popen([binary], cwd=cwd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                         stderr=subprocess.PIPE, text=True, bufsize=1)
    assert p.stdin is not None and p.stdout is not None and p.stderr is not None
    p.stdin.write(f"position fen {fen}\ngo depth 7\n")
    p.stdin.flush()
    native_lines = []
    for line in p.stdout:
        native_lines.append(line)
        if line.startswith("bestmove "):
            break
    p.stdin.write("quit\n")
    p.stdin.flush()
    p.stdin.close()
    stderr = p.stderr.read()
    p.wait(timeout=10)
    native_output = "".join(native_lines)
    native_info = [(int(d), int(s), int(n)) for d, s, n in info_re.findall(native_output)]
    native_roots = {m: int(n) for m, n in root_re.findall(stderr)}
    native_best = re.search(r"^bestmove (\S+)", native_output, re.M)

    checks = {
        "per-iteration depth/score/node counts": java_info == native_info,
        "per-root-move node counts": java_roots == native_roots,
        "best move": bool(native_best) and java_result.group(3) == native_best.group(1),
        "completed iterations": len(java_info) == 6 and len(native_info) == 6,
    }
    failed = [name for name, passed in checks.items() if not passed]
    if failed:
        print(f"FAIL: {label}: {', '.join(failed)}")
        print("  Java depth results:", java_info)
        print("  C++ depth results: ", native_info)
        print("  Java root moves:", len(java_roots), "C++ root moves:", len(native_roots))
        raise SystemExit(1)
    print(f"PASS: {label}: six iterations, exact scores/nodes, {len(java_roots)} root moves, bestmove {native_best.group(1)}")
print("PASS: Java/C++ search differential: 8 positions, 48 depth results and all root-move node counts matched")
print("NOTE: zero-weight NNUE fixture validates search mechanics only, not evaluation parity or playing strength")
PY
