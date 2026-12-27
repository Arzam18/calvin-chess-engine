#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CALVIN="$ROOT/calvin"
for tool in g++ python3; do
  command -v "$tool" >/dev/null 2>&1 || { echo "SKIP: parallel reproducibility test requires $tool"; exit 0; }
done
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/work"
# Deterministic non-zero test network. This is not the official Calvin NNUE.
python3 - "$TMP/work/calvin1024_16b_hobbes_data.nnue" <<'PY'
import pathlib, struct, sys
buckets, features, hidden = 16, 768, 1024
weights_bytes = buckets * features * hidden * 2
bias_bytes = hidden * 2
output_offset = weights_bytes + bias_bytes
out = bytearray(weights_bytes + bias_bytes + 2 * hidden * 2 + 2)
for bucket in range(buckets):
    base = bucket * features * hidden * 2
    for feature in range(features):
        v = ((feature * 13 + bucket * 7) % 9) - 4
        w = ((feature * 3 + bucket * 5) % 7) - 3
        struct.pack_into('<hh', out, base + feature * hidden * 2, v, w)
struct.pack_into('<hh', out, weights_bytes, 100, 80)
struct.pack_into('<hh', out, output_offset, 100, -40)
struct.pack_into('<hh', out, output_offset + hidden * 2, -70, 90)
struct.pack_into('<h', out, len(out) - 2, 5)
pathlib.Path(sys.argv[1]).write_bytes(out)
PY
g++ -std=c++17 -O2 -DNDEBUG -pthread -Wall -Wextra -Wpedantic -DCALVIN_SEARCH_DEBUG \
  "$CALVIN/calvin.cpp" -o "$TMP/work/calvin-parallel-repro-test"
python3 - "$TMP/work/calvin-parallel-repro-test" "$TMP/work" <<'PY'
import re, subprocess, sys
binary, cwd = sys.argv[1:]
positions = [
    ('start position', 'startpos', ['e2e4', 'd2d4', 'g1f3', 'b1c3']),
    ('rook ending', 'fen 4k3/8/8/8/8/8/8/4K2R w K - 0 1', ['e1d1', 'e1f1', 'h1h2', 'h1h8']),
]
thread_counts = (1, 2, 4)
repeats = 3
thread_re = re.compile(r'^PARALLEL_THREAD (\d+) depth=(-?\d+) score=(-?\d+) move=(\S+) nodes=(\d+) seldepth=(\d+)$')
result_re = re.compile(r'^PARALLEL_RESULT selected=(\d+) depth=(-?\d+) score=(-?\d+) move=(\S+) nodes=(\d+) seldepth=(\d+)$')
info_re = re.compile(r'^info depth (\d+).*?score cp (-?\d+).*?nodes (\d+)')
all_runs = {}
for label, position, legal_moves in positions:
    for threads in thread_counts:
        samples = []
        for trial in range(repeats):
            commands = [
                f'setoption name Threads value {threads}',
                f'position {position}',
                f'go depth 5 searchmoves ' + ' '.join(legal_moves),
            ]
            p = subprocess.Popen([binary], cwd=cwd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                 stderr=subprocess.PIPE, text=True, bufsize=1)
            assert p.stdin and p.stdout and p.stderr
            p.stdin.write('\n'.join(commands) + '\n'); p.stdin.flush()
            stdout = []
            while True:
                line = p.stdout.readline()
                if not line:
                    break
                stdout.append(line.rstrip('\n'))
                if line.startswith('bestmove '):
                    break
            p.stdin.write('quit\n'); p.stdin.flush(); p.stdin.close()
            stderr = p.stderr.read()
            p.wait(timeout=15)
            if p.returncode != 0:
                raise AssertionError(f'{label} Threads={threads} trial={trial}: exit {p.returncode}: {stderr[-1000:]}')
            worker_rows = [tuple(map(lambda x: int(x) if x.lstrip('-').isdigit() else x, m.groups()))
                           for line in stderr.splitlines() if (m := thread_re.match(line))]
            match = next((result_re.match(line) for line in stderr.splitlines() if result_re.match(line)), None)
            if len(worker_rows) != threads or match is None:
                raise AssertionError(f'{label} Threads={threads}: expected {threads} workers and a selected result; rows={worker_rows}, stderr={stderr[-1000:]}')
            selected = tuple(int(x) if x.lstrip('-').isdigit() else x for x in match.groups())
            expected = max(worker_rows, key=lambda row: (row[1], row[0]))
            if selected[0] != expected[0] or selected[1] != expected[1] or selected[2] != expected[2] or selected[3] != expected[3] or selected[5] != expected[5]:
                raise AssertionError(f'{label} Threads={threads}: selected result mismatch: workers={worker_rows}, selected={selected}')
            if selected[4] != sum(row[4] for row in worker_rows):
                raise AssertionError(f'{label} Threads={threads}: node sum mismatch: {selected[4]} vs {sum(row[4] for row in worker_rows)}')
            best = next((line.split()[1] for line in stdout if line.startswith('bestmove ')), None)
            if best != selected[3] or best not in legal_moves:
                raise AssertionError(f'{label} Threads={threads}: illegal/unselected bestmove {best}, allowed={legal_moves}')
            info = [(int(d), int(s), int(n)) for line in stdout if (m := info_re.match(line)) for d,s,n in [m.groups()]]
            if not info:
                raise AssertionError(f'{label} Threads={threads}: no UCI depth/score/node info')
            samples.append({'depth': selected[1], 'score': selected[2], 'move': best,
                            'nodes': selected[4], 'seldepth': selected[5]})
        all_runs[(label, threads)] = samples
        # With one worker, independent fresh processes must be deterministic.
        if threads == 1 and len({(x['depth'], x['score'], x['move'], x['nodes']) for x in samples}) != 1:
            raise AssertionError(f'{label}: single-thread fresh-process search was not reproducible: {samples}')
        scores = [x['score'] for x in samples]
        depths = [x['depth'] for x in samples]
        print(f"PASS: {label} Threads={threads}: {repeats} legal searches; depths {min(depths)}–{max(depths)}, score range {min(scores)}–{max(scores)}")
        if threads > 1:
            print(f"NOTE: parallel scheduling variation is measured, not forced to produce identical scores/moves: {samples}")
print('PASS: all selected results obey deepest-worker/later-tie reduction and aggregate node accounting')
print('NOTE: non-zero synthetic network only; this is not official-network evaluation or playing-strength parity.')
PY
