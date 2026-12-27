#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CALVIN="$ROOT/calvin"
for tool in javac java g++ python3; do command -v "$tool" >/dev/null 2>&1 || { echo "SKIP: SAN parity requires $tool"; exit 0; }; done
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/classes" "$TMP/native"
python3 - "$TMP/native/calvin1024_16b_hobbes_data.nnue" <<'PY'
import pathlib, struct, sys
size=(16*768*1024+1024+2*1024+1)*2
b=bytearray(size); struct.pack_into('<h',b,size-2,5); pathlib.Path(sys.argv[1]).write_bytes(b)
PY
find "$ROOT/src/main/java" -name '*.java' -print0 | xargs -0 javac --add-modules jdk.incubator.vector -d "$TMP/classes"
javac --add-modules jdk.incubator.vector -cp "$TMP/classes" -d "$TMP/classes" "$CALVIN/JavaSanParityDriver.java"
g++ -std=c++17 -O1 -DNDEBUG -pthread -Wall -Wextra -Wpedantic "$CALVIN/calvin.cpp" -o "$TMP/native/calvin-san-test"
python3 - "$TMP/classes" "$TMP/native/calvin-san-test" "$TMP/native" <<'PY'
import subprocess,sys
classes,binary,cwd=sys.argv[1:]
fens=[
('start','rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1'),
('kiwipete','r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1'),
('ep','4k3/8/8/3pP3/8/8/8/4K3 w - d6 0 1'),
('promotion','7k/P7/8/8/8/8/8/4K3 w - - 0 1'),
('disambiguation','4k3/8/8/8/8/2N1N3/8/4K3 w - - 0 1'),
('castle','r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1'),
('mate','7k/6pp/5K2/8/8/8/8/6Q1 w - - 0 1'),
]
java_in=''.join(f'{i}|{fen}\n' for i,(label,fen) in enumerate(fens))
j=subprocess.run(['java','--add-modules','jdk.incubator.vector','-cp',classes,'com.kelseyde.calvin.utils.notation.JavaSanParityDriver'],input=java_in,text=True,capture_output=True,check=True,timeout=120)
jmap={}
for line in j.stdout.splitlines():
 p=line.split(' ',3)
 if len(p)==4:jmap[(p[1],p[2])]=p[3]
commands=[]
for i,fen in enumerate(fens):commands += [f'position fen {fen[1]}','san']
n=subprocess.run([binary],cwd=cwd,input='\n'.join(commands+['quit'])+'\n',text=True,capture_output=True,check=True,timeout=120)
groups=[]; current=None
for line in n.stdout.splitlines():
 if line=="SAN_BEGIN": current=[]
 elif line=="SAN_END":
  if current is not None: groups.append(current)
  current=None
 elif current is not None:
  p=line.split()
  if len(p)==2: current.append((p[0],p[1]))
if len(groups)!=len(fens): raise SystemExit(f'wrong native fixture groups: {len(groups)}')
compared=0
for i,group in enumerate(groups):
 for uci,san in group:
  expected=jmap.get((str(i),uci))
  if expected is None: raise SystemExit(f'Java missing {i} {uci}')
  if expected!=san: raise SystemExit(f'FAIL fixture={fens[i][0]} move={uci}: Java={expected} C++={san}')
  compared+=1
print(f'PASS: Java/C++ SAN exact match for {compared} legal moves across {len(fens)} fixtures')
PY
