#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CALVIN="$ROOT/calvin"
for tool in g++ python3; do
  command -v "$tool" >/dev/null 2>&1 || { echo "SKIP: TT search stability test requires $tool"; exit 0; }
done
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/work"
# Deterministic non-zero synthetic network; this is not the official Calvin NNUE.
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
  "$CALVIN/calvin.cpp" -o "$TMP/work/calvin-tt-stability-test"
python3 - "$TMP/work/calvin-tt-stability-test" "$TMP/work" <<'PY'
import re, subprocess, sys
binary, cwd = sys.argv[1:]
p = subprocess.Popen([binary], cwd=cwd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                     stderr=subprocess.PIPE, text=True, bufsize=1)
assert p.stdin and p.stdout and p.stderr

def send(command):
    p.stdin.write(command + '\n'); p.stdin.flush()

def search(position, threads=1, depth=5):
    send(f'setoption name Threads value {threads}')
    send(f'position {position}')
    send(f'go depth {depth}')
    lines=[]
    while True:
        line=p.stdout.readline()
        if not line:
            raise AssertionError('engine exited before bestmove')
        line=line.rstrip('\n'); lines.append(line)
        if line.startswith('bestmove '): break
    best=lines[-1].split()[1]
    infos=[]
    for line in lines:
        m=re.match(r'^info depth (\d+).*?score cp (-?\d+).*?nodes (\d+)',line)
        if m: infos.append(tuple(map(int,m.groups())))
    if not infos: raise AssertionError(f'no UCI search info: {lines}')
    depth_seen,score,nodes=infos[-1]
    return {'best':best,'depth':depth_seen,'score':score,'nodes':nodes,'lines':lines}

try:
    send('uci');
    while True:
        line=p.stdout.readline()
        if not line: raise AssertionError('no uciok')
        if line.strip()=='uciok': break
    send('isready')
    while p.stdout.readline().strip()!='readyok': pass

    target='startpos'
    cold=search(target,1,5)
    warm=search(target,1,5)
    if (cold['depth'],cold['score']) != (warm['depth'],warm['score']):
        raise AssertionError(f'warm TT changed completed depth/score: cold={cold}, warm={warm}')
    if warm['best'] not in ['a2a3','a2a4','b2b3','b2b4','c2c3','c2c4','d2d3','d2d4','e2e3','e2e4','f2f3','f2f4','g2g3','g2g4','h2h3','h2h4','b1a3','b1c3','g1f3','g1h3']:
        raise AssertionError(f'warm TT returned illegal bestmove: {warm}')
    if warm['nodes'] > cold['nodes'] * 2:
        raise AssertionError(f'warm search node count unexpectedly exploded: cold={cold["nodes"]}, warm={warm["nodes"]}')
    print(f"PASS: warm single-thread TT preserved completed depth/score ({cold['depth']}, {cold['score']}); legal bestmove may vary with TT move ordering ({cold['best']} -> {warm['best']}); nodes cold={cold['nodes']} warm={warm['nodes']}")

    send('ucinewgame')
    reset=search(target,1,5)
    if (cold['depth'],cold['score'],cold['best']) != (reset['depth'],reset['score'],reset['best']):
        raise AssertionError(f'ucinewgame TT reset did not restore cold result: cold={cold}, reset={reset}')
    print(f"PASS: ucinewgame reset restored cold-search result ({reset['depth']}, {reset['score']}, {reset['best']})")

    # Search another position, then return to the original position without
    # clearing the TT. Position keys must prevent unrelated entries leaking.
    other='fen 4k3/8/8/8/8/8/8/4K2R w K - 0 1'
    search(other,1,4)
    returned=search(target,1,5)
    if (cold['depth'],cold['score']) != (returned['depth'],returned['score']):
        raise AssertionError(f'other-position TT entries changed completed depth/score: cold={cold}, returned={returned}')
    if returned['best'] not in ['a2a3','a2a4','b2b3','b2b4','c2c3','c2c4','d2d3','d2d4','e2e3','e2e4','f2f3','f2f4','g2g3','g2g4','h2h3','h2h4','b1a3','b1c3','g1f3','g1h3']:
        raise AssertionError(f'returned target search produced illegal bestmove: {returned}')
    print('PASS: switching positions preserved completed depth/score; TT move-order tie variation remained legal')

    legal=['a2a3','a2a4','b2b3','b2b4','c2c3','c2c4','d2d3','d2d4','e2e3','e2e4','f2f3','f2f4','g2g3','g2g4','h2h3','h2h4','b1a3','b1c3','g1f3','g1h3']
    for threads in (2,4):
        result=search('startpos',threads,5)
        if result['best'] not in legal:
            raise AssertionError(f'Threads={threads}: illegal bestmove {result["best"]}')
        if result['depth'] < 1 or result['nodes'] < 1:
            raise AssertionError(f'Threads={threads}: invalid completed search metadata {result}')
        print(f"PASS: Threads={threads} completed legal parallel search: depth={result['depth']} score={result['score']} bestmove={result['best']} nodes={result['nodes']}")

    send('quit'); p.stdin.close()
    stderr=p.stderr.read()
    p.wait(timeout=15)
    if p.returncode != 0: raise AssertionError(f'engine exit {p.returncode}: {stderr[-1500:]}')
    rows=re.findall(r'^PARALLEL_RESULT selected=(\d+) depth=(-?\d+) score=(-?\d+) move=(\S+) nodes=(\d+) seldepth=(\d+)$',stderr,re.M)
    if len(rows) < 7: # three warm/reset/return single searches + other + 2 parallel
        raise AssertionError(f'expected diagnostic result rows for all searches, found {len(rows)}: {stderr[-1500:]}')
    print('PASS: every search emitted a parallel-result diagnostic; worker selection remains observable')
    print('NOTE: synthetic NNUE only; this test is not official-network evaluation or strength parity.')
except Exception:
    try:
        p.kill(); p.wait(timeout=5)
    except Exception: pass
    raise
PY
