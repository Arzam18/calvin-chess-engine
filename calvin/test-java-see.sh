#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CALVIN="$ROOT/calvin"
for tool in javac java g++ python3; do
  command -v "$tool" >/dev/null 2>&1 || { echo "SKIP: SEE differential requires $tool"; exit 0; }
done
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/classes" "$TMP/native"
python3 - "$TMP/classes/calvin1024_16b_hobbes_data.nnue" "$TMP/native/calvin1024_16b_hobbes_data.nnue" <<'PY'
import pathlib,sys
size=(16*768*1024+1024+2*1024+1)*2
for name in sys.argv[1:]: pathlib.Path(name).write_bytes(bytes(size))
PY
find "$ROOT/src/main/java" -name '*.java' -print0 | xargs -0 javac --add-modules jdk.incubator.vector -d "$TMP/classes"
javac --add-modules jdk.incubator.vector -cp "$TMP/classes" -d "$TMP/classes" "$CALVIN/JavaSeeParityDriver.java"
g++ -std=c++17 -O1 -DNDEBUG -pthread -Wall -Wextra -Wpedantic -DCALVIN_SEARCH_DEBUG "$CALVIN/calvin.cpp" -o "$TMP/native/calvin-see-test"
python3 - "$TMP/classes" "$TMP/native/calvin-see-test" "$ROOT/calvin/movegen-reference-corpus.txt" "$TMP/native" <<'PY'
import subprocess,sys
classes,binary,corpus,cwd=sys.argv[1:]
java=['java','--add-modules','jdk.incubator.vector','-cp',classes,'com.kelseyde.calvin.search.JavaSeeParityDriver']
rows=[]
with open(corpus,encoding='utf-8') as f:
    for line in f:
        fields=line.rstrip('\n').split('|',2)
        if len(fields)==3 and fields[1]=='std': rows.append((fields[0],fields[2]))
java_input=''.join(f'{ident}|{fen}\n' for ident,fen in rows)
j=subprocess.run(java,input=java_input,text=True,capture_output=True,check=True,timeout=180)

def parse_sections(output, java_mode=False):
    result={}; current=None
    for line in output.splitlines():
        if line.startswith('SEE_BEGIN'):
            parts=line.split(); current=parts[1] if len(parts)>1 else None
            if current is None: raise AssertionError('missing SEE section id')
            result[current]={}
        elif line.startswith('SEEVALUE '):
            if current is None: raise AssertionError('SEE value outside section')
            _,move,value=line.split(); result[current][move]=int(value)
        elif line.startswith('SEE_END'):
            parts=line.split(); end=parts[1] if len(parts)>1 else current
            if end!=current: raise AssertionError('SEE section boundary mismatch')
            current=None
    if current is not None: raise AssertionError('unterminated SEE section')
    return result
expected=parse_sections(j.stdout,True)
commands=[]
for ident,fen in rows:
    commands.extend([f'position fen {fen}','verify-see'])
commands.append('quit')
p=subprocess.run([binary],cwd=cwd,input='\n'.join(commands)+'\n',text=True,capture_output=True,check=True,timeout=180)
# Native diagnostic has no corpus id; sections occur in the same input order.
actual_sections=[]; current=None
for line in p.stdout.splitlines():
    if line=='SEE_BEGIN': current={}
    elif line.startswith('SEEVALUE '):
        if current is None: raise AssertionError('native SEE value outside section')
        _,move,value=line.split(); current[move]=int(value)
    elif line=='SEE_END':
        if current is None: raise AssertionError('native SEE section end without begin')
        actual_sections.append(current); current=None
if current is not None: raise AssertionError('unterminated native SEE section')
if len(actual_sections)!=len(rows): raise AssertionError(f'native emitted {len(actual_sections)} sections for {len(rows)} positions')
for (ident,_),actual in zip(rows,actual_sections):
    exp=expected.get(ident)
    if exp is None: raise AssertionError(f'Java missing section {ident}')
    if exp!=actual:
        missing=set(exp)^set(actual)
        differences=[(m,exp.get(m),actual.get(m)) for m in sorted(set(exp)&set(actual)) if exp[m]!=actual[m]]
        raise SystemExit(f'FAIL: corpus position {ident}: missing={sorted(missing)[:8]} differences={differences[:12]}')
print(f'PASS: Java/C++ SEE integer values matched for {sum(len(x) for x in actual_sections)} legal moves across {len(rows)} standard positions')
PY
