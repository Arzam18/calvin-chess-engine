#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "$ROOT/.." && pwd)"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
for tool in javac java g++ python3; do command -v "$tool" >/dev/null 2>&1 || { echo "SKIP: Java/C++ Perft differential requires $tool"; exit 0; }; done
mkdir -p "$TMP/classes" "$TMP/native-work"
python3 - "$TMP/classes/calvin1024_16b_hobbes_data.nnue" "$TMP/native-work/calvin1024_16b_hobbes_data.nnue" <<'PY'
import pathlib, sys
size = (16 * 768 * 1024 + 1024 + 2 * 1024 + 1) * 2
for name in sys.argv[1:]:
    pathlib.Path(name).write_bytes(bytes(size))
PY
mapfile -t JAVA_SOURCES < <(find "$PROJECT_ROOT/src/main/java" -name '*.java' -type f | sort)
javac --add-modules jdk.incubator.vector -d "$TMP/classes" "${JAVA_SOURCES[@]}"
javac --add-modules jdk.incubator.vector -cp "$TMP/classes" -d "$TMP/classes" "$ROOT/JavaPerftParityDriver.java"
g++ -std=c++17 -O1 -DNDEBUG -pthread -Wall -Wextra -Wpedantic "$ROOT/calvin.cpp" -o "$TMP/native-work/calvin-perft-test"
python3 - "$TMP/classes" "$TMP/native-work/calvin-perft-test" "$TMP/native-work" <<'PY'
import subprocess, sys
classes, binary, cwd = sys.argv[1:]
positions = {
    "startpos": "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
    "Kiwipete": "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
    "en-passant": "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1",
    "promotion-castling": "r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1",
    "Chess960-like rook overlap": "4k3/8/8/8/8/8/8/6KR w H - 0 1",
}
rows = [(name, fen, depth) for name, fen in positions.items() for depth in (1, 2, 3)]
java_input = ''.join(f'{fen}|{depth}\n' for _, fen, depth in rows)
java = subprocess.run(["java", "--add-modules", "jdk.incubator.vector", "-cp", classes,
                       "JavaPerftParityDriver"], input=java_input, text=True,
                      capture_output=True, check=False, timeout=180)
if java.returncode:
    print("Java Perft oracle failed:", java.stderr, java.stdout, file=sys.stderr)
    raise SystemExit(java.returncode)
# Java writes one block per input row; each block ends at its total line.
expected_blocks = []
current = []
for line in java.stdout.splitlines():
    current.append(line)
    if line.startswith('Nodes searched:'):
        expected_blocks.append(current)
        current = []
if current or len(expected_blocks) != len(rows):
    raise SystemExit(f'FAIL: Java Perft oracle emitted {len(expected_blocks)} complete blocks for {len(rows)} cases')
# Independent published perft totals prevent Java and C++ from silently agreeing
# on the same move-generation defect. These roots are fixed regression fixtures.
known_totals = {
    ("startpos", 1): 20, ("startpos", 2): 400, ("startpos", 3): 8902,
    ("Kiwipete", 1): 48, ("Kiwipete", 2): 2039, ("Kiwipete", 3): 97862,
    ("en-passant", 1): 14, ("en-passant", 2): 191, ("en-passant", 3): 2812,
    ("promotion-castling", 1): 6, ("promotion-castling", 2): 264, ("promotion-castling", 3): 9467,
    ("Chess960-like rook overlap", 1): 11, ("Chess960-like rook overlap", 2): 50,
    ("Chess960-like rook overlap", 3): 900,
}
# Run each native case in a fresh process to preserve exact UCI output boundaries.
for (name, fen, depth), expected in zip(rows, expected_blocks):
    total_line = expected[-1]
    expected_total = known_totals[(name, depth)]
    if total_line != f"Nodes searched: {expected_total}":
        raise SystemExit(f"FAIL: Java perft known total mismatch for {name} depth {depth}: {total_line}; expected {expected_total}")
    native = subprocess.run([binary], cwd=cwd, input=f'position fen {fen}\ngo perft {depth}\nquit\n',
                            text=True, capture_output=True, check=True, timeout=90)
    actual = [line for line in native.stdout.splitlines() if line.startswith('Nodes searched:') or ': ' in line and line.split(': ',1)[1].isdigit()]
    if expected != actual:
        print(f'FAIL: {name} depth {depth}')
        print('Java:', expected[:20])
        print('C++ :', actual[:20])
        raise SystemExit(1)
    print(f'PASS: {name} depth {depth}: {expected[-1]}')
print(f'PASS: Java/native Perft parity plus independent known totals: {len(rows)} cases; sorted divide verified')
print('NOTE: all-zero NNUE sidecar is temporary and only enables native UCI startup; Perft itself does not use evaluation')
PY
