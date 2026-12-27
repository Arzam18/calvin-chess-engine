#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CALVIN="$ROOT/calvin"
for tool in javac java g++ python3; do
  command -v "$tool" >/dev/null 2>&1 || { echo "SKIP: Stage 12 Java/C++ tests require $tool"; exit 0; }
done
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/classes" "$TMP/native"

# Test-only deterministic non-zero network. This is NOT Calvin's official NNUE.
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
        v = ((feature * 13 + bucket * 7) % 9) - 4
        w = ((feature * 3 + bucket * 5) % 7) - 3
        struct.pack_into('<hh', out, base + feature * hidden * 2, v, w)
struct.pack_into('<hh', out, weights_bytes, 100, 80)
struct.pack_into('<hh', out, output_offset, 100, -40)
struct.pack_into('<hh', out, output_offset + hidden * 2, -70, 90)
struct.pack_into('<h', out, len(out) - 2, 5)
for path in sys.argv[1:]:
    pathlib.Path(path).write_bytes(out)
PY

find "$ROOT/src/main/java" -name '*.java' -print0 \
  | xargs -0 javac --add-modules jdk.incubator.vector -d "$TMP/classes"
javac --add-modules jdk.incubator.vector -cp "$TMP/classes" -d "$TMP/classes" \
  "$CALVIN/JavaSearchParityDriver.java" \
  "$CALVIN/JavaParallelParityDriver.java" \
  "$CALVIN/JavaEvalParityDriver.java" \
  "$CALVIN/JavaEvalChildrenDriver.java" \
  "$CALVIN/JavaNullMoveParityDriver.java" \
  "$CALVIN/JavaRepetitionParityDriver.java"
g++ -std=c++17 -O1 -DNDEBUG -pthread -Wall -Wextra -Wpedantic -DCALVIN_SEARCH_DEBUG \
  "$CALVIN/calvin.cpp" -o "$TMP/native/calvin-stage12-test"

python3 - "$TMP/classes" "$TMP/native/calvin-stage12-test" "$TMP/native" <<'PY'
import re, select, subprocess, sys, time
classes, binary, cwd = sys.argv[1:]
java_base = ['java', '--add-modules', 'jdk.incubator.vector', '-cp', classes]
positions = {
    'start position': 'rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1',
    'Kiwipete': 'r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1',
    'en-passant endgame': '8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1',
    'middlegame': 'r4rk1/1pp1qppp/p1np1n2/2b1p1B1/2B1P1b1/P1NP1N2/1PP1QPPP/R4RK1 w - - 0 10',
}

def native_commands(commands):
    p = subprocess.run([binary], cwd=cwd, input='\n'.join(commands + ['quit']) + '\n',
                       text=True, capture_output=True, timeout=90, check=True)
    return p.stdout.splitlines(), p.stderr

def native_search(threads, fen, depth):
    p = subprocess.Popen([binary], cwd=cwd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                         stderr=subprocess.PIPE, text=True, bufsize=1)
    assert p.stdin and p.stdout and p.stderr
    p.stdin.write(f'setoption name Threads value {threads}\nposition fen {fen}\ngo depth {depth}\n')
    p.stdin.flush()
    out = []
    while True:
        line = p.stdout.readline()
        if not line:
            break
        out.append(line.rstrip('\n'))
        if line.startswith('bestmove '):
            break
    p.stdin.write('quit\n')
    p.stdin.flush()
    p.stdin.close()
    err = p.stderr.read()
    p.wait(timeout=10)
    if p.returncode != 0:
        raise RuntimeError(f'native search exited {p.returncode}: {err[-1000:]}')
    return out, err

# ucinewgame must clear the shared TT as ParallelSearcher.clearHistory() does.
newgame_out, _ = native_commands(['position fen 4k3/8/8/8/8/8/8/4K2R w - - 0 1', 'verify-newgame'])
if not any('new-game TT reset verification PASS' in line for line in newgame_out):
    raise AssertionError(f'native ucinewgame TT reset check failed: {newgame_out}')
print('PASS: native ucinewgame clears shared TT and resets board/history')

def validate_reduction(lines, label):
    thread_re = re.compile(r'^PARALLEL_THREAD (\d+) depth=(-?\d+) score=(-?\d+) move=(\S+) nodes=(\d+) seldepth=(\d+)$')
    result_re = re.compile(r'^PARALLEL_RESULT selected=(\d+) depth=(-?\d+) score=(-?\d+) move=(\S+) nodes=(\d+) seldepth=(\d+)$')
    workers = [tuple(m.groups()) for line in lines if (m := thread_re.match(line))]
    result = next((result_re.match(line) for line in lines if result_re.match(line)), None)
    if not workers or result is None:
        raise AssertionError(f'{label}: missing per-thread/result diagnostics')
    rows = [(int(i), int(d), int(s), m, int(n), int(sd)) for i,d,s,m,n,sd in workers]
    expected = max(rows, key=lambda row: (row[1], row[0]))
    got = tuple(map(lambda x: int(x) if x.isdigit() or (x.startswith('-') and x[1:].isdigit()) else x, result.groups()))
    selected, depth, score, move, nodes, seldepth = got
    if selected != expected[0] or depth != expected[1] or score != expected[2] or move != expected[3] or seldepth != expected[5]:
        raise AssertionError(f'{label}: selected result does not follow deepest/later-tie rule; workers={rows}, result={got}')
    if nodes != sum(row[4] for row in rows):
        raise AssertionError(f'{label}: aggregate nodes {nodes} != worker sum {sum(row[4] for row in rows)}')
    return rows, got

# Java's Board.makeNullMove() clears en-passant and resets the halfmove clock.
null_fixture = 'rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq e3 27 14'
java_null = subprocess.run(java_base + ['com.kelseyde.calvin.search.JavaNullMoveParityDriver', null_fixture],
                           text=True, capture_output=True, check=True, timeout=60)
null_rows = {line.split(' ', 1)[0]: line.split(' ', 1)[1] for line in java_null.stdout.splitlines()}
initial_fields = null_rows.get('INITIAL', '').split()
null_fields = null_rows.get('NULL', '').split()
if (len(initial_fields) != 6 or len(null_fields) != 6
        or null_rows.get('UNDO') != null_rows.get('INITIAL')
        or null_fields[0] != initial_fields[0]
        or null_fields[1] == initial_fields[1]
        or null_fields[2] != initial_fields[2]
        or null_fields[3] != '-'
        or null_fields[4] != '0'
        or null_fields[5] != initial_fields[5]):
    raise AssertionError(f'Java null-move oracle mismatch: {null_rows}')
null_verify, _ = native_commands(['verifynull'])
if not any('null-move verification PASS' in line for line in null_verify):
    raise AssertionError(f'C++ Java-compatible null-move check failed: {null_verify}')
print('PASS: Java/C++ null-move semantics: clear en-passant, reset halfmove clock, exact undo')

# Java deliberately treats a single prior same-side occurrence as an effective draw.
java_draw = subprocess.run(java_base + ['com.kelseyde.calvin.search.JavaRepetitionParityDriver'],
                           text=True, capture_output=True, check=True, timeout=60)
draw_rows = dict(line.split(' ', 1) for line in java_draw.stdout.splitlines() if ' ' in line)
if draw_rows != {'INITIAL_DRAW': 'false', 'AFTER_CYCLE_DRAW': 'true', 'AFTER_UNDO_DRAW': 'false', 'UNDO_RESTORED': 'true'}:
    raise AssertionError(f'Java effective-draw oracle mismatch: {draw_rows}')
draw_verify, _ = native_commands(['verifydraw'])
if not any('repetition verification PASS' in line for line in draw_verify):
    raise AssertionError(f'C++ Java-compatible single-repetition check failed: {draw_verify}')
print('PASS: Java/C++ single-prior-occurrence effective-draw semantics and undo')

# Exact static NNUE output parity on four materially different positions.
eval_commands = []
for label, fen in positions.items():
    j = subprocess.run(java_base + ['com.kelseyde.calvin.search.JavaEvalParityDriver', fen],
                       text=True, capture_output=True, check=True, timeout=60)
    java_eval = int(re.search(r'EVAL (-?\d+)', j.stdout).group(1))
    eval_commands.extend([f'position fen {fen}', 'eval'])
native_out, _ = native_commands(eval_commands)
native_evals = [int(line) for line in native_out if re.fullmatch(r'-?\d+', line.strip())]
if len(native_evals) != len(positions):
    raise AssertionError(f'expected {len(positions)} native static evaluations, got {native_evals}')
for (label, fen), native_eval in zip(positions.items(), native_evals):
    j = subprocess.run(java_base + ['com.kelseyde.calvin.search.JavaEvalParityDriver', fen],
                       text=True, capture_output=True, check=True, timeout=60)
    java_eval = int(re.search(r'EVAL (-?\d+)', j.stdout).group(1))
    if java_eval != native_eval:
        raise AssertionError(f'{label}: Java NNUE {java_eval} != C++ NNUE {native_eval}')
    print(f'PASS: synthetic NNUE full-refresh parity: {label} = {java_eval}')

# Compare Java incremental evaluation with fresh Java and C++ refresh for every Kiwipete child.
kiwipete = positions['Kiwipete']
children = subprocess.run(java_base + ['com.kelseyde.calvin.search.JavaEvalChildrenDriver', kiwipete],
                         text=True, capture_output=True, check=True, timeout=90)
child_rows = []
for line in children.stdout.splitlines():
    if line.startswith('CHILD '):
        _, move, incremental, fresh, fen = line.split(' ', 4)
        if incremental != fresh:
            raise AssertionError(f'Java incremental accumulator mismatch after {move}: {incremental} != {fresh}')
        child_rows.append((move, int(incremental), fen))
if not child_rows:
    raise AssertionError('Java child-evaluation oracle emitted no children')
child_commands = []
for _, _, fen in child_rows:
    child_commands.extend([f'position fen {fen}', 'eval'])
child_out, _ = native_commands(child_commands)
child_cpp = [int(line) for line in child_out if re.fullmatch(r'-?\d+', line.strip())]
if len(child_cpp) != len(child_rows):
    raise AssertionError('native child evaluation count differs from Java child corpus')
for (move, java_eval, _), cpp_eval in zip(child_rows, child_cpp):
    if java_eval != cpp_eval:
        raise AssertionError(f'child {move}: Java incremental {java_eval} != C++ full-refresh {cpp_eval}')
print(f'PASS: non-zero synthetic NNUE incremental/full-refresh parity: {len(child_rows)} Kiwipete child positions')

# The native accumulator self-check now uses the same non-zero test network.
verify, _ = native_commands(['position startpos', 'verifyaccum'])
if not any('verification PASS' in line for line in verify):
    raise AssertionError('native non-zero accumulator verification failed')
print('PASS: native non-zero accumulator refresh/update verification')

# Parallel Lazy SMP: validate result selection and summed node accounting internally in each engine.
parallel_fens = {'start position': positions['start position'], 'Kiwipete': kiwipete}
for label, fen in parallel_fens.items():
    for threads in (2, 4):
        j = subprocess.run(java_base + ['com.kelseyde.calvin.search.JavaParallelParityDriver', str(threads), '5', fen],
                           text=True, capture_output=True, check=True, timeout=120)
        validate_reduction(j.stdout.splitlines(), f'Java {label} Threads={threads}')
        print(f'PASS: Java Lazy SMP selection/node aggregation: {label}, Threads={threads}')
        out, err = native_search(threads, fen, 5)
        rows, result = validate_reduction(err.splitlines(), f'C++ {label} Threads={threads}')
        best_line = next((line for line in out if line.startswith('bestmove ')), None)
        if best_line is None or best_line.split()[1] != result[3]:
            raise AssertionError(f'C++ {label} Threads={threads}: UCI bestmove does not match selected worker')
        print(f'PASS: C++ Lazy SMP selection/node aggregation: {label}, Threads={threads}')

# Mate termination must report the completed iteration, not the next depth.
mate_fen = '7k/5Q2/6K1/8/8/8/8/8 w - - 0 1'
java_mate = subprocess.run(java_base + ['com.kelseyde.calvin.search.JavaSearchParityDriver', '5', mate_fen],
                           text=True, capture_output=True, check=True, timeout=90)
match = re.search(r'^RESULT depth=(\d+) score=(-?\d+) move=(\S+) nodes=(\d+) seldepth=(\d+)$', java_mate.stdout, re.M)
if not match:
    raise AssertionError('Java mate oracle returned no result')
java_mate_result = tuple(map(lambda x: int(x) if x.lstrip('-').isdigit() else x, match.groups()))
out, err = native_search(1, mate_fen, 5)
_, native_mate = validate_reduction(err.splitlines(), 'C++ forced-mate search')
# Native reduction contains selected/depth/score/move/nodes/seldepth.
if native_mate[1:] != java_mate_result:
    raise AssertionError(f'forced-mate result mismatch: Java={java_mate_result}, C++={native_mate[1:]}')
print('PASS: Java/C++ forced-mate score, best move, nodes and completed depth')

# Expose evaluation-dependent search divergence. This is deliberately diagnostic,
# not a passing parity gate: exact parity is not yet established with non-zero evals.
search_fens = {
    'start position': positions['start position'],
    'Kiwipete': kiwipete,
    'en-passant endgame': positions['en-passant endgame'],
    'middlegame': positions['middlegame'],
}
known_divergences = 0
for label, fen in search_fens.items():
    j = subprocess.run(java_base + ['com.kelseyde.calvin.search.JavaSearchParityDriver', '7', fen],
                       text=True, capture_output=True, check=True, timeout=120)
    info_re = re.compile(r'info depth (\d+).*?score cp (-?\d+).*?nodes (\d+)')
    java_info = [(int(d), int(s), int(n)) for d,s,n in info_re.findall(j.stdout)]
    out, err = native_search(1, fen, 7)
    cpp_info = [(int(d), int(s), int(n)) for d,s,n in info_re.findall('\n'.join(out))]
    # Java reports failed aspiration attempts as additional info lines at the
    # same depth, while native reports the completed iteration only. Compare
    # the final record for each depth, then score and node parity separately.
    def final_by_depth(rows):
        final = {}
        for d, score, nodes in rows:
            final[d] = (score, nodes)
        return sorted(final.items())
    java_final = final_by_depth(java_info)
    cpp_final = final_by_depth(cpp_info)
    java_map = dict(java_final)
    cpp_map = dict(cpp_final)
    depths = sorted(set(java_map) & set(cpp_map))
    score_mismatches = [(d, java_map[d][0], cpp_map[d][0]) for d in depths if java_map[d][0] != cpp_map[d][0]]
    node_mismatches = [(d, java_map[d][1], cpp_map[d][1]) for d in depths if java_map[d][1] != cpp_map[d][1]]
    if score_mismatches or set(java_map) != set(cpp_map):
        known_divergences += 1
        print(f'KNOWN SEARCH SCORE/DEPTH DIVERGENCE (not a pass): {label}')
        print(f'  Java final-by-depth: {java_final}')
        print(f'  C++ final-by-depth:  {cpp_final}')
    elif node_mismatches:
        known_divergences += 1
        print(f'KNOWN SEARCH NODE-COUNT DIVERGENCE (scores match): {label}')
        print(f'  Final-by-depth scores match; node mismatches: {node_mismatches}')
        print(f'  Java records: {java_info}')
        print(f'  C++ records:  {cpp_info}')
    else:
        print(f'PASS: non-zero evaluation-dependent score/node parity: {label}')
if known_divergences:
    print(f'REMAINING: evaluation-dependent single-thread search is not yet exact on {known_divergences}/{len(search_fens)} diagnostic positions')
else:
    print('PASS: all non-zero evaluation-dependent search diagnostic positions')

# Verify asynchronous stop followed by a fresh search doesn't leave cancellation stuck.
p = subprocess.Popen([binary], cwd=cwd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                     stderr=subprocess.PIPE, text=True, bufsize=1)
assert p.stdin and p.stdout and p.stderr
p.stdin.write('setoption name Threads value 4\nposition startpos\ngo infinite\n')
p.stdin.flush()
time.sleep(0.12)
p.stdin.write('stop\n')
p.stdin.flush()
def read_bestmove(proc, seconds=15):
    lines=[]; deadline=time.time()+seconds
    while time.time()<deadline:
        ready,_,_=select.select([proc.stdout],[],[],0.25)
        if not ready: continue
        line=proc.stdout.readline()
        if not line: break
        lines.append(line.rstrip('\n'))
        if line.startswith('bestmove '): return lines
    raise AssertionError('timed out waiting for bestmove')
first = read_bestmove(p)
p.stdin.write('position startpos\ngo depth 3\n')
p.stdin.flush()
second = read_bestmove(p)
p.stdin.write('quit\n')
p.stdin.flush()
p.stdin.close(); p.wait(timeout=15)
if p.returncode != 0:
    raise AssertionError('native engine failed after stop/restart')
print('PASS: native Threads=4 stop -> bestmove -> fresh search -> bestmove')
print('NOTE: synthetic network is deterministic test data, not the official Calvin NNUE.')
print('NOTE: parallel worker counts depend on scheduling; validation checks each engine’s selection/sum rules, not identical cross-runtime worker timing.')
PY
