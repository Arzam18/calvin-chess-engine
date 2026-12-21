#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CALVIN="$ROOT/calvin"
for tool in javac java g++ python3; do command -v "$tool" >/dev/null 2>&1 || { echo "SKIP: Pretty parity requires $tool"; exit 0; }; done
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/classes" "$TMP/native"
python3 - "$TMP/native/calvin1024_16b_hobbes_data.nnue" "$TMP/classes/calvin1024_16b_hobbes_data.nnue" <<'PY'
import pathlib, struct, sys
size=(16*768*1024+1024+2*1024+1)*2
b=bytearray(size); struct.pack_into('<h',b,size-2,5)
for name in sys.argv[1:]: pathlib.Path(name).write_bytes(b)
PY
find "$ROOT/src/main/java" -name '*.java' -print0 | xargs -0 javac --add-modules jdk.incubator.vector -d "$TMP/classes"
javac --add-modules jdk.incubator.vector -cp "$TMP/classes" -d "$TMP/classes" "$CALVIN/JavaPrettyParityDriver.java"
g++ -std=c++17 -O1 -DNDEBUG -pthread -Wall -Wextra -Wpedantic "$CALVIN/calvin.cpp" -o "$TMP/native/calvin-pretty-test"
python3 - "$TMP/classes" "$TMP/native/calvin-pretty-test" "$TMP/native" <<'PY'
import subprocess, sys
classes, binary, cwd = sys.argv[1:]
fixtures = [
    (12,20,123,9876,1234567,654321,123.4,'e2e4,e7e5,g1f3'),
    (3,7,-45,8,999,9999,1000.0,'d2d4,d7d5'),
    (1,1,0,0,0,0,0.0,''),
    (18,27,32766-7,15000,987654321,123456789,999.9,'e2e4,e7e5,g1f3'),
    (18,30,-(32766-9),150001,1000000000,999999999,0.1,'d2d4,d7d5'),
]
java_input=''.join('|'.join(map(str,row))+'\n' for row in fixtures)
java=subprocess.run(['java','--add-modules','jdk.incubator.vector','-cp',classes,'JavaPrettyParityDriver'],input=java_input+'BANNER\nENGINE_INFO\n',text=True,capture_output=True,check=True,timeout=120)
expected=[line for line in java.stdout.splitlines() if line.startswith(' [34m')]
java_banner_line=next((line for line in java.stdout.splitlines() if line.startswith('BANNER ')),None)
if java_banner_line is None: raise SystemExit('Java Pretty oracle emitted no banner')
expected_engine_info=java.stdout.split('PRETTY_ENGINE_INFO_BEGIN\n',1)[1].split('PRETTY_ENGINE_INFO_END',1)[0]
import base64
expected_banner=base64.b64decode(java_banner_line.split(' ',1)[1]).decode('utf-8')
if len(expected)!=len(fixtures): raise SystemExit(f'Java Pretty oracle emitted {len(expected)} rows, expected {len(fixtures)}')
native=subprocess.run([binary],cwd=cwd,input='verify-pretty\nquit\n',text=True,capture_output=True,check=True,timeout=120)
actual=[line for line in native.stdout.splitlines() if line.startswith(' \x1b[34m')]
if len(actual)!=len(fixtures): raise SystemExit(f'native Pretty probe emitted {len(actual)} rows, expected {len(fixtures)}\n{native.stdout}')
for i,(a,e) in enumerate(zip(actual,expected)):
    if a!=e:
        raise SystemExit(f'Pretty mismatch at fixture {i+1}\nJava:   {e!r}\nNative: {a!r}')
banner=subprocess.run([binary],cwd=cwd,input='verify-pretty-banner\nquit\n',text=True,capture_output=True,check=True,timeout=120)
try:
    actual_banner=banner.stdout.split('PRETTY_BANNER_BEGIN\n',1)[1].split('PRETTY_BANNER_END',1)[0]
except IndexError:
    raise SystemExit('native Pretty banner probe did not emit its markers')
if actual_banner!=expected_banner:
    raise SystemExit(f'Pretty banner mismatch\nJava:   {expected_banner!r}\nNative: {actual_banner!r}')
engine_info=subprocess.run([binary],cwd=cwd,input='verify-pretty-engine-info\nquit\n',text=True,capture_output=True,check=True,timeout=120)
try:
    actual_engine_info=engine_info.stdout.split('PRETTY_ENGINE_INFO_BEGIN\n',1)[1].split('PRETTY_ENGINE_INFO_END',1)[0]
except IndexError:
    raise SystemExit('native Pretty engine-info probe did not emit its markers')
if actual_engine_info!=expected_engine_info:
    raise SystemExit(f'Pretty engine-info mismatch\nJava:   {expected_engine_info!r}\nNative: {actual_engine_info!r}')
print('PASS: native ANSI Pretty banner and engine-info block exactly match Java')
print('PASS: native ANSI Pretty search-info output exactly matches Java for positive/negative/zero scores, mate scores, padding, hashfull and PV')

def live_search(commands):
    process = subprocess.Popen([binary], cwd=cwd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                               stderr=subprocess.PIPE, text=True, bufsize=1)
    assert process.stdin is not None and process.stdout is not None and process.stderr is not None
    for command in commands:
        process.stdin.write(command + '\n')
        process.stdin.flush()
    rows=[]
    while True:
        line=process.stdout.readline()
        if not line: break
        rows.append(line.rstrip('\n'))
        if line.startswith('bestmove '): break
    process.stdin.write('quit\n'); process.stdin.flush(); process.stdin.close()
    stderr=process.stderr.read()
    code=process.wait(timeout=30)
    if code != 0: raise SystemExit(f'live UCI search exited {code}: {stderr}')
    return rows

pretty_rows=live_search(['setoption name Pretty value true','position startpos','go depth 4'])
rendered=[line for line in pretty_rows if line.startswith(' \x1b[34m')]
if len(rendered)!=3 or not any(line.startswith('bestmove ') for line in pretty_rows):
    raise SystemExit(f'Pretty-enabled live search did not render the three completed rows plus bestmove: {pretty_rows!r}')
if any(line.startswith('info depth ') for line in pretty_rows):
    raise SystemExit(f'Pretty-enabled search leaked normal UCI info rows: {pretty_rows!r}')
print('PASS: live Pretty-enabled search through completed depth 3 renders ANSI rows and retains bestmove')

uci_reset_rows=live_search(['setoption name Pretty value true','uci','position startpos','go depth 2'])
if not any(line.startswith('info depth ') for line in uci_reset_rows) or any(line.startswith(' \x1b[34m') for line in uci_reset_rows):
    raise SystemExit(f'uci did not disable Pretty output: {uci_reset_rows!r}')
print('PASS: receiving uci resets Pretty output to standard UCI info')
PY
