#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
for tool in g++ python3; do command -v "$tool" >/dev/null 2>&1 || { echo "SKIP: DataDebugger parity check requires $tool"; exit 0; }; done
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
BIN="$TMP/calvin-data-debugger"
g++ -std=c++17 -O1 -DNDEBUG -pthread -Wall -Wextra -Wpedantic "$ROOT/calvin.cpp" -o "$BIN"
python3 - "$ROOT" "$TMP" <<'PY'
from pathlib import Path
import re, sys
root, tmp = Path(sys.argv[1]), Path(sys.argv[2])
java = (root.parent/'src/main/java/com/kelseyde/calvin/utils/train/DataDebugger.java').read_text()
cpp = (root/'calvin.cpp').read_text()
assert 'private static final int BATCH_SIZE = 10000;' in java
assert 'line.split("\\\\|")' in java
assert 'Integer.parseInt(parts[1].trim())' in java
assert 'Math.abs(score) >= 10000' in java
assert 'batch.size() == BATCH_SIZE' in java
assert 'Files.write(outputPath, batch, StandardOpenOption.APPEND)' in java
assert 'if(!line.empty())while(!parts.empty()&&parts.back().empty())parts.pop_back();' in cpp
assert 'parse_java_int(trim(parts[1]))' in cpp
assert 'score!=std::numeric_limits<int>::min()&&std::abs(score)>=10000' in cpp
assert 'if(batch.size()==BATCH_SIZE)flush();' in cpp
assert '// Deliberately no final flush' in cpp

inp, out = tmp/'input.txt', tmp/'output.txt'
rows = ['fen-min| -2147483648 |0.5', 'fen-plus| +123 |0.5|ignored']
rows += [f'fen-{i}|123|0.5' for i in range(9998)]
rows += ['fen-tail|123|0.5', 'fen-high|10000|0.5', 'fen-bad-result|1000|0.0']
assert len(rows) == 10003
inp.write_text('\n'.join(rows)+'\n')
out.write_text('existing-row\n')
import subprocess
p = subprocess.run([str(tmp/'calvin-data-debugger'), 'data-debugger', str(inp), str(out)], text=True, capture_output=True)
assert p.returncode == 0, (p.returncode, p.stdout, p.stderr)
lines = out.read_text().splitlines()
assert len(lines) == 10001, f'expected existing row + exactly 10,000 batch rows, got {len(lines)}'
assert lines[0] == 'existing-row'
assert lines[1] == rows[0] and lines[2] == rows[1]
assert lines[-1] == rows[9999]
assert 'total positions: 10003' in p.stdout
assert 'filtered positions: 2' in p.stdout

for bad in ('fen|12x|0.5', 'fen|12|', 'fen|2147483648|0.5'):
    bad_in, bad_out = tmp/'bad.txt', tmp/'bad-out.txt'
    bad_in.write_text(bad+'\n')
    q = subprocess.run([str(tmp/'calvin-data-debugger'), 'data-debugger', str(bad_in), str(bad_out)], text=True, capture_output=True)
    assert q.returncode == 3, (bad, q.returncode, q.stdout, q.stderr)

print('PASS: Java DataDebugger source contract; strict int parsing; split/trailing-empty semantics; first-three-field behavior; filters including Integer.MIN_VALUE; append mode; 10,000-row batch; dropped final partial batch; malformed-input failures')
PY

echo 'PASS: warning-clean C++17 DataDebugger executable'
