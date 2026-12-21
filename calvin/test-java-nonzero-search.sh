#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CALVIN="$ROOT/calvin"
for tool in javac java g++ python3; do
  command -v "$tool" >/dev/null 2>&1 || { echo "SKIP: non-zero Java/C++ search differential requires $tool"; exit 0; }
done
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/classes" "$TMP/native"

# Deterministic test-only network. The official Calvin NNUE is not part of the source archive.
python3 - "$TMP/classes/calvin1024_16b_hobbes_data.nnue" "$TMP/native/calvin1024_16b_hobbes_data.nnue" <<'PY'
import pathlib, struct, sys
buckets, features, hidden = 16, 768, 1024
weights_bytes = buckets * features * hidden * 2
bias_bytes = hidden * 2
output_offset = weights_bytes + bias_bytes
out = bytearray(weights_bytes + bias_bytes + 2 * hidden * 2 + 2)
for bucket in range(buckets):
    base = bucket * features * hidden * 2
    for feature in range(features):
        first = ((feature * 13 + bucket * 7) % 9) - 4
        second = ((feature * 3 + bucket * 5) % 7) - 3
        struct.pack_into('<hh', out, base + feature * hidden * 2, first, second)
struct.pack_into('<hh', out, weights_bytes, 100, 80)
struct.pack_into('<hh', out, output_offset, 100, -40)
struct.pack_into('<hh', out, output_offset + hidden * 2, -70, 90)
struct.pack_into('<h', out, len(out) - 2, 5)
for filename in sys.argv[1:]:
    pathlib.Path(filename).write_bytes(out)
PY

find "$ROOT/src/main/java" -name '*.java' -print0 \
  | xargs -0 javac --add-modules jdk.incubator.vector -d "$TMP/classes"
javac --add-modules jdk.incubator.vector -cp "$TMP/classes" -d "$TMP/classes" \
  "$CALVIN/JavaSearchParityDriver.java"
g++ -std=c++17 -O1 -DNDEBUG -pthread -Wall -Wextra -Wpedantic -DCALVIN_SEARCH_DEBUG \
  "$CALVIN/calvin.cpp" -o "$TMP/native/calvin-search-test"

python3 - "$TMP/classes" "$TMP/native/calvin-search-test" "$TMP/native" <<'PY'
import re, subprocess, sys
classes, binary, cwd = sys.argv[1:]
java = ['java', '--add-modules', 'jdk.incubator.vector', '-cp', classes,
        'com.kelseyde.calvin.search.JavaSearchParityDriver']
positions = {
    'start position': 'rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1',
    'Kiwipete': 'r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1',
    'en-passant endgame': '8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1',
    'middlegame': 'r4rk1/1pp1qppp/p1np1n2/2b1p1B1/2B1P1b1/P1NP1N2/1PP1QPPP/R4RK1 w - - 0 10',
    'promotion and castling': 'r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1',
    'in-check': '4k3/8/8/8/8/8/4R3/4K3 b - - 0 1',
    'open-rook castling': 'r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1',
}
info_re = re.compile(r'info depth (\d+).*?score cp (-?\d+).*?nodes (\d+)')
root_re = re.compile(r'^ROOTMOVE (\S+) (\d+)$', re.M)
result_re = re.compile(r'^RESULT depth=(\d+) score=(-?\d+) move=(\S+) nodes=(\d+) seldepth=(\d+)$', re.M)

def final_by_depth(rows):
    final = {}
    for depth, score, nodes in rows:
        final[depth] = (score, nodes)  # Java may print failed aspiration attempts at the same depth.
    return final

for label, fen in positions.items():
    j = subprocess.run(java + ['7', fen], cwd=classes, text=True, capture_output=True,
                       check=True, timeout=120)
    java_rows = [(int(d), int(s), int(n)) for d, s, n in info_re.findall(j.stdout)]
    java_final = final_by_depth(java_rows)
    java_roots = {move: int(nodes) for move, nodes in root_re.findall(j.stdout)}
    java_result = result_re.search(j.stdout)
    if not java_result:
        raise SystemExit(f'FAIL {label}: Java oracle produced no result')
    java_best = java_result.group(3)

    p = subprocess.Popen([binary], cwd=cwd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                         stderr=subprocess.PIPE, text=True, bufsize=1)
    assert p.stdin is not None and p.stdout is not None and p.stderr is not None
    p.stdin.write(f'position fen {fen}\ngo depth 7\n')
    p.stdin.flush()
    native_lines = []
    for line in p.stdout:
        native_lines.append(line.rstrip())
        if line.startswith('bestmove '):
            break
    p.stdin.write('quit\n')
    p.stdin.flush()
    p.stdin.close()
    stderr = p.stderr.read()
    p.wait(timeout=15)
    native_rows = [(int(d), int(s), int(n))
                   for d, s, n in info_re.findall('\n'.join(native_lines))]
    native_final = final_by_depth(native_rows)
    native_roots = {move: int(nodes) for move, nodes in root_re.findall(stderr)}
    best_line = next((line for line in native_lines if line.startswith('bestmove ')), None)
    native_best = best_line.split()[1] if best_line else None

    if java_final != native_final:
        raise SystemExit(f'FAIL {label}: final per-depth scores/nodes differ\n  Java={java_final}\n  C++ ={native_final}')
    if java_roots != native_roots:
        differing = sorted(set(java_roots) | set(native_roots))
        differing = [(m, java_roots.get(m), native_roots.get(m)) for m in differing
                     if java_roots.get(m) != native_roots.get(m)]
        raise SystemExit(f'FAIL {label}: per-root-move node counts differ: {differing[:12]}')
    if java_best != native_best:
        raise SystemExit(f'FAIL {label}: best move differs: Java={java_best}, C++={native_best}')
    if sorted(java_final) != [1, 2, 3, 4, 5, 6]:
        raise SystemExit(f'FAIL {label}: expected six completed depth results, got {java_final}')
    print(f'PASS {label}: six final depth records, all per-depth scores/nodes, '
          f'{len(java_roots)} root-move node counts and best move {java_best}')

print('PASS: evaluation-dependent single-thread Java/C++ search parity on all seven synthetic-network FENs')
print('NOTE: this deterministic synthetic NNUE validates search parity for the tested fixtures only; '
      'it is not the official calvin1024_16b_hobbes_data.nnue and does not establish playing-strength equivalence')
PY
