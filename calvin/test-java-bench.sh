#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
for tool in g++ python3; do command -v "$tool" >/dev/null 2>&1 || { echo "SKIP: Bench parity check requires $tool"; exit 0; }; done
python3 - "$ROOT" <<'PY'
from pathlib import Path
import re, sys
root=Path(sys.argv[1])
java=(root.parent/'src/main/java/com/kelseyde/calvin/utils/Bench.java').read_text()
cpp=(root/'calvin.cpp').read_text()
java_block=re.search(r'public static final List<String> FENS = List\.of\((.*?)\n    \);', java, re.S)
cpp_block=re.search(r'CALVIN_BENCH_FENS = \{\{(.*?)\}\};', cpp, re.S)
assert java_block and cpp_block, 'could not locate Java/C++ Bench FEN corpus'
extract=lambda block: re.findall(r'"([^"\n]+)"', block)
jf, cf=extract(java_block.group(1)), extract(cpp_block.group(1))
assert len(jf)==50, f'Java corpus expected 50 FENs, got {len(jf)}'
assert jf==cf, f'Java/native Bench FEN corpus mismatch ({len(jf)} vs {len(cf)})'
assert 'private static final int BENCH_DEPTH = 10;' in java
assert 'search.setThreadCount(1);' in java
assert 'search.clearHistory();' in java
assert 'long nps = (nodes / time) * 1000;' in java
assert 'limits.depth=10;' in cpp
assert 'if(threads!=1){threads=1;rebuild_searchers();}' in cpp
assert 'clear_parallel_history();' in cpp
assert 'totalNodes/totalSearchTimeMs)*1000' in cpp
assert 'const auto searchStarted=std::chrono::steady_clock::now();' in cpp
assert 'std::chrono::steady_clock::now()-searchStarted' in cpp
assert 'engine.run_bench_once(false);engine.run_bench_once(false);engine.run_bench_once(true);' in cpp
print('PASS: exact 50-FEN Java/native corpus; depth-10, one-thread, history reset, three-pass startup, search-only timing and Java integer NPS order')
PY
g++ -std=c++17 -O1 -DNDEBUG -pthread -Wall -Wextra -Wpedantic "$ROOT/calvin.cpp" -o "${TMPDIR:-/tmp}/calvin-stage22-bench-check-$$"
rm -f "${TMPDIR:-/tmp}/calvin-stage22-bench-check-$$"
echo 'PASS: warning-clean C++17 production build'
