#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CALVIN="$ROOT/calvin"
for tool in javac java g++ python3; do command -v "$tool" >/dev/null 2>&1 || { echo "SKIP: PGN parity requires $tool"; exit 0; }; done
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/classes" "$TMP/native"
python3 - "$TMP/native/calvin1024_16b_hobbes_data.nnue" <<'PY'
import pathlib, struct, sys
size=(16*768*1024+1024+2*1024+1)*2
b=bytearray(size); struct.pack_into('<h',b,size-2,5); pathlib.Path(sys.argv[1]).write_bytes(b)
PY
find "$ROOT/src/main/java" -name '*.java' -print0 | xargs -0 javac --add-modules jdk.incubator.vector -d "$TMP/classes"
javac --add-modules jdk.incubator.vector -cp "$TMP/classes" -d "$TMP/classes" "$CALVIN/JavaPgnParityDriver.java"
g++ -std=c++17 -O1 -DNDEBUG -pthread -Wall -Wextra -Wpedantic "$CALVIN/calvin.cpp" -o "$TMP/native/calvin-pgn-test"
python3 - "$TMP/classes" "$TMP/native/calvin-pgn-test" "$TMP/native" <<'PY'
import base64, subprocess, sys
classes, binary, cwd = sys.argv[1:]
start = 'rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1'
fixtures = [
    ('opening', start, 'e2e4,e7e5,g1f3,b8c6,f1b5,a7a6,b5a4,g8f6'),
    ('castling', 'r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1', 'e1g1,e8c8'),
    ('en-passant', '4k3/8/8/3pP3/8/8/8/4K3 w - d6 0 1', 'e5d6'),
    ('promotion', '7k/P7/8/8/8/8/8/4K3 w - - 0 1', 'a7a8q'),
    ('black-to-move-fen', '4k3/8/8/8/8/8/8/4K3 b - - 0 42', 'e8d7'),
    ('empty-start-position', start, ''),
]
java_input = ''.join(f'{name}|{fen}|{moves}\n' for name, fen, moves in fixtures)
j = subprocess.run(['java', '--add-modules', 'jdk.incubator.vector', '-cp', classes,
                    'com.kelseyde.calvin.utils.notation.JavaPgnParityDriver'],
                   input=java_input, text=True, capture_output=True, check=True, timeout=120)
expected = {}
for line in j.stdout.splitlines():
    p = line.split()
    if len(p) != 3 or p[0] != 'PGN':
        raise SystemExit('invalid Java PGN oracle output: ' + line)
    expected[p[1]] = base64.b64decode(p[2]).decode('utf-8')
if len(expected) != len(fixtures):
    raise SystemExit(f'Java oracle produced {len(expected)} PGNs for {len(fixtures)} fixtures')
for name, fen, moves in fixtures:
    if fen == start:
        position = 'position startpos'
    else:
        position = 'position fen ' + fen
    if moves:
        position += ' moves ' + moves.replace(',', ' ')
    extra = 'san\nperft 2\ngo depth 3\n' if name == 'opening' else ''
    result = subprocess.run([binary], cwd=cwd, input=position + '\n' + extra + 'pgn\nquit\n',
                            text=True, capture_output=True, check=True, timeout=120)
    marker = '[Event "?"]'
    if marker not in result.stdout:
        raise SystemExit(f'{name}: native PGN command did not emit headers:\n{result.stdout}\n{result.stderr}')
    actual = result.stdout[result.stdout.index(marker):]
    if actual.endswith('\n'):
        actual = actual[:-1]
    if actual != expected[name]:
        raise SystemExit(f'{name}: Java/native PGN mismatch\nJava:   {expected[name]!r}\nNative: {actual!r}')
    detail = ' after SAN/perft/search' if name == 'opening' else ''
    print(f'PASS: {name} PGN matches Java Board/SAN oracle ({len(moves.split(",")) if moves else 0} plies){detail}')
print(f'PASS: {len(fixtures)} PGN fixtures matched exactly')
PY
