#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CALVIN="$ROOT/calvin"
for tool in javac java g++ python3; do
  command -v "$tool" >/dev/null 2>&1 || { echo "SKIP: tunable parity requires $tool"; exit 0; }
done
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/classes" "$TMP/native"

# Deterministic test-only NNUE fixture. It is not Calvin's official network.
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
        a = ((feature * 13 + bucket * 7) % 9) - 4
        b = ((feature * 3 + bucket * 5) % 7) - 3
        struct.pack_into('<hh', out, base + feature * hidden * 2, a, b)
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
  "$CALVIN/JavaTunableParityDriver.java"
g++ -std=c++17 -O1 -DNDEBUG -pthread -Wall -Wextra -Wpedantic \
  "$CALVIN/calvin.cpp" -o "$TMP/native/calvin-tunables-test"

python3 - "$TMP/classes" "$TMP/native/calvin-tunables-test" "$TMP/native" "$ROOT" <<'PY'
import re, subprocess, sys, pathlib
classes, binary, cwd, root = sys.argv[1:]
java_base = ['java', '--add-modules', 'jdk.incubator.vector', '-cp', classes,
             'com.kelseyde.calvin.engine.JavaTunableParityDriver']

def run_java(args=()):
    return subprocess.run(java_base + list(args), cwd=classes, text=True,
                          capture_output=True, check=True, timeout=90).stdout

def run_native(commands):
    return subprocess.run([binary], cwd=cwd, input='\n'.join(commands + ['quit'])+'\n',
                          text=True, capture_output=True, check=True, timeout=90).stdout

def parse_records(text):
    tunables, see, lmr, spsa = {}, {}, {}, {}
    for line in text.splitlines():
        p = line.split('\t')
        if p[0] == 'TUNABLE' and len(p) == 6:
            tunables[p[1]] = tuple(map(int, p[2:]))
        elif p[0] == 'SPSA' and len(p) == 2:
            spsa[p[1].split(',', 1)[0]] = p[1]
        elif p[0] == 'SEE' and len(p) == 3:
            see[int(p[1])] = int(p[2])
        elif p[0] == 'LMR' and len(p) == 5:
            lmr[tuple(map(int, p[1:4]))] = int(p[4])
    return tunables, see, lmr, spsa

# 1) Source metadata and UCI defaults must agree exactly for every tunable.
print('TUNABLE TEST: metadata', flush=True)
java_meta = run_java()
java_rows, java_see, java_lmr, java_meta_spsa = parse_records(java_meta)
if len(java_rows) != 128:
    raise SystemExit(f'FAIL: Java oracle exposed {len(java_rows)} tunables, expected 128')
print('TUNABLE TEST: native metadata', flush=True)
native_uci = run_native(['uci', 'verify-tunables'])
native_rows, native_see, native_lmr, native_uci_spsa = parse_records(native_uci)
if java_rows != native_rows:
    keys = sorted(set(java_rows) | set(native_rows))
    diffs = [(k, java_rows.get(k), native_rows.get(k)) for k in keys if java_rows.get(k) != native_rows.get(k)]
    raise SystemExit(f'FAIL: Java-exposed tunable metadata/default mismatch: {diffs[:20]}')
if java_see != native_see:
    raise SystemExit(f'FAIL: default derived SEE values differ: Java={java_see}, C++={native_see}')
if java_lmr != native_lmr:
    diffs = [(k, java_lmr.get(k), native_lmr.get(k)) for k in sorted(set(java_lmr)|set(native_lmr))
             if java_lmr.get(k) != native_lmr.get(k)]
    raise SystemExit(f'FAIL: default derived LMR reductions differ: {diffs[:20]}')
option_rows = {}
for name, default, minimum, maximum in re.findall(
        r'^option name (\w+) type spin default (-?\d+) min (-?\d+) max (-?\d+)$',
        native_uci, re.M):
    if name in java_rows:
        option_rows[name] = (int(default), int(minimum), int(maximum))
if len(option_rows) != 128:
    raise SystemExit(f'FAIL: native UCI advertised {len(option_rows)} tunables, expected 128')
for name, (default, minimum, maximum, step) in java_rows.items():
    if option_rows.get(name) != (default, minimum, maximum):
        raise SystemExit(f'FAIL: UCI metadata mismatch for {name}: {option_rows.get(name)}')
if java_meta_spsa != native_uci_spsa:
    raise SystemExit('FAIL: Java/native SPSA row definitions differ')
print('PASS: all 128 Java-exposed tunable names/defaults/min/max/steps/UCI options/SPSA rows match Java')
print('PASS: derived SEE values match (6 piece entries)')
print(f'PASS: full derived LMR lookup tables match ({len(java_lmr)} cells)')

# 2) Set every tunable to its minimum, then maximum, in both runtimes.
for label, index in [('minimum', 1), ('maximum', 2)]:
    print(f'TUNABLE TEST: {label} boundary updates', flush=True)
    pairs = [f'{name}={values[index]}' for name, values in sorted(java_rows.items())]
    java_set = parse_records(run_java(pairs))
    native_commands = [f'setoption name {name} value {values[index]}'
                       for name, values in sorted(java_rows.items())]
    native_set = parse_records(run_native(native_commands + ['verify-tunables']))
    if java_set != native_set:
        j_t, j_s, j_l, j_sp = java_set; c_t, c_s, c_l, c_sp = native_set
        diff_t = [(k, j_t.get(k), c_t.get(k)) for k in sorted(set(j_t)|set(c_t)) if j_t.get(k)!=c_t.get(k)]
        diff_s = [(k, j_s.get(k), c_s.get(k)) for k in sorted(set(j_s)|set(c_s)) if j_s.get(k)!=c_s.get(k)]
        diff_l = [(k, j_l.get(k), c_l.get(k)) for k in sorted(set(j_l)|set(c_l)) if j_l.get(k)!=c_l.get(k)]
        diff_sp = [(k, j_sp.get(k), c_sp.get(k)) for k in sorted(set(j_sp)|set(c_sp)) if j_sp.get(k)!=c_sp.get(k)]
        raise SystemExit(f'FAIL: {label} perturbation mismatch; values={diff_t[:12]}, SEE={diff_s[:8]}, LMR={diff_l[:8]}, SPSA={diff_sp[:8]}')
    print(f'PASS: all 128 Java-exposed tunables set to {label}; native state and derived SEE/LMR state match Java')

# 3) Match EngineConfig.setTunable()'s range-warning-but-still-assign behavior.
print('TUNABLE TEST: out-of-range updates', flush=True)
for value in (49, 101):  # LmrBase is [50, 100].
    print(f'TUNABLE TEST: out-of-range LmrBase={value} Java', flush=True)
    arg = [f'LmrBase={value}']
    j = parse_records(run_java(arg))
    print(f'TUNABLE TEST: out-of-range LmrBase={value} C++', flush=True)
    c_out = run_native([f'setoption name LmrBase value {value}', 'verify-tunables'])
    c = parse_records(c_out)
    if j != c or j[0]['LmrBase'][0] != value:
        raise SystemExit(f'FAIL: out-of-range assignment {value} differs; Java={j[0].get("LmrBase")}, C++={c[0].get("LmrBase")}')
    if f'info error value {value} is out of range for option LmrBase' not in c_out:
        raise SystemExit(f'FAIL: C++ did not emit Java-compatible range warning for {value}')
print('PASS: out-of-range tunables warn but still assign, matching Java')

# Java's getInt(..., -1, false) treats -1 as the missing-value sentinel.
print('TUNABLE TEST: -1 sentinel', flush=True)
java_minus_one = parse_records(run_java(['DynamicPolicyMin=-1']))
native_minus_one_text = run_native(['setoption name DynamicPolicyMin value -1', 'verify-tunables'])
native_minus_one = parse_records(native_minus_one_text)
if java_minus_one != native_minus_one or java_minus_one[0]['DynamicPolicyMin'][0] != java_rows['DynamicPolicyMin'][0]:
    raise SystemExit('FAIL: special -1 setter behavior differs from Java')
if 'info error missing required option value' not in native_minus_one_text:
    raise SystemExit('FAIL: native did not report Java-compatible missing-value sentinel')
print('PASS: special -1 missing-value behavior matches Java')

print('PASS: Stage 17 Java/native tunable parity suite (128 exposed definitions, 256 boundary updates, derived tables)')
PY
