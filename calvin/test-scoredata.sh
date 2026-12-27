#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
for tool in g++ python3; do command -v "$tool" >/dev/null 2>&1 || { echo "SKIP: scoredata regression requires $tool"; exit 0; }; done
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/run"
python3 - "$TMP/run/calvin1024_16b_hobbes_data.nnue" "$TMP/scoredata.txt" "$TMP/bad.txt" <<'PY'
import pathlib, sys
net, data, bad = map(pathlib.Path, sys.argv[1:])
size = (16 * 768 * 1024 + 1024 + 2 * 1024 + 1) * 2
blob = bytearray(size)
blob[-2:] = (5).to_bytes(2, 'little', signed=True)
net.write_bytes(blob)
fen = 'rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1'
with data.open('w') as f:
    f.write(f'{fen} | 0 | 0.5\n')
    for _ in range(9999): f.write('ignored | 10000 | 0.5\n')
    f.write('ignored | 10000 | 0.5\n')
with bad.open('w') as f:
    f.write('malformed row\n')
    for _ in range(9999): f.write('ignored | 10000 | 0.5\n')
PY
g++ -std=c++17 -O1 -DNDEBUG -pthread -Wall -Wextra -Wpedantic "$ROOT/calvin.cpp" -o "$TMP/run/calvin"
g++ -std=c++17 -O1 -DNDEBUG -pthread -Wall -Wextra -Wpedantic -DCALVIN_SCOREDATA_TIMEOUT_SECONDS=-1 "$ROOT/calvin.cpp" -o "$TMP/run/calvin-timeout"
# One genuine 10,000-row batch: one quiet start-position search plus 9,999 prefiltered rows.
printf 'setoption name Pretty value true\nscoredata input %s output %s soft 100 hard 1000\nquit\n' \
  "$TMP/scoredata.txt" "$TMP/scored.txt" | (cd "$TMP/run" && ./calvin) > "$TMP/pretty.log"
grep -q $'\033\[34mBeginning Data Scoring\033\[0m' "$TMP/pretty.log"
grep -q 'Input File    :' "$TMP/pretty.log"
grep -q 'Soft Limit    :' "$TMP/pretty.log"
grep -q 'total .*since resume .*scored .*excluded .*time .*pos/s .*remaining pos .*remaining time' "$TMP/pretty.log"
[[ "$(wc -l < "$TMP/scored.txt")" -eq 1 ]]
grep -q 'score data complete' "$TMP/pretty.log"
echo 'PASS: Pretty scoredata start summary, full-batch processing, progress/ETA and one scored output row'
# Partition exceptions must propagate as a batch error and not emit partial batch output.
printf 'scoredata input %s output %s\nquit\n' "$TMP/bad.txt" "$TMP/error-out.txt" | \
  (cd "$TMP/run" && ./calvin) > "$TMP/error.log"
grep -q 'info error Failed to score batch: Failed to score partition [0-9][0-9]*: malformed training-data row' "$TMP/error.log"
[[ ! -s "$TMP/error-out.txt" ]]
echo 'PASS: scoredata partition exception propagates and prevents partial-batch writes'
# Compile-time shortened timeout is test-only; production default remains 15 seconds.
printf 'scoredata input %s output %s\nquit\n' "$TMP/scoredata.txt" "$TMP/timeout-out.txt" | \
  (cd "$TMP/run" && ./calvin-timeout) > "$TMP/timeout.log"
grep -q 'info error Failed to score batch: worker future timed out after -1 seconds' "$TMP/timeout.log"
[[ ! -s "$TMP/timeout-out.txt" ]]
echo 'PASS: accelerated timeout regression cancels and joins all workers without partial output'
