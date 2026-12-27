#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CALVIN="$ROOT/calvin"
NET="${CALVIN_REAL_NET_FILE:-$ROOT/src/main/resources/calvin1024_16b_hobbes_data.nnue}"
EXPECTED_SHA="${CALVIN_EXPECTED_NET_SHA256:-4dabf80d99c36c8f5df1f2a6f6e4f817532f821e899510d50633f697e8638421}"
EXPECTED_SIZE=25172032
for tool in javac java g++ python3 sha256sum; do
  command -v "$tool" >/dev/null 2>&1 || { echo "SKIP: real-network Java/native parity requires $tool"; exit 0; }
done
if [[ ! -f "$NET" ]]; then
  echo "SKIP: official Calvin NNUE not found at $NET"
  exit 0
fi
SIZE="$(stat -c '%s' "$NET")"
SHA="$(sha256sum "$NET" | awk '{print $1}')"
if [[ "$SIZE" != "$EXPECTED_SIZE" ]]; then
  echo "FAIL: official NNUE size mismatch: expected $EXPECTED_SIZE, got $SIZE" >&2
  exit 1
fi
if [[ "$SHA" != "$EXPECTED_SHA" ]]; then
  echo "FAIL: official NNUE SHA-256 mismatch: expected $EXPECTED_SHA, got $SHA" >&2
  exit 1
fi
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/classes" "$TMP/native"
cp "$NET" "$TMP/classes/calvin1024_16b_hobbes_data.nnue"
cp "$NET" "$TMP/native/calvin1024_16b_hobbes_data.nnue"
find "$ROOT/src/main/java" -name '*.java' -print0 | xargs -0 javac --add-modules jdk.incubator.vector -d "$TMP/classes"
javac --add-modules jdk.incubator.vector -cp "$TMP/classes" -d "$TMP/classes" "$CALVIN/JavaEvalBatchParityDriver.java"
g++ -std=c++17 -O3 -DNDEBUG -pthread -Wall -Wextra -Wpedantic "$CALVIN/calvin.cpp" -o "$TMP/native/calvin-real-net-test"

# Cover every square for the white king and black king independently, with
# additional pieces present so the real input rows and output layer are used.
python3 - "$TMP/fens.txt" <<'PY'
import sys
out=[]
files='abcdefgh'
def sq_name(s): return files[s%8]+str(s//8+1)
def make_fen(wk,bk,stm):
    board=[['.' for _ in range(8)] for _ in range(8)]
    def put(s,p):
        f=s%8; r=s//8
        if board[r][f]=='.': board[r][f]=p
    put(wk,'K'); put(bk,'k')
    for s,p in [(0,'R'),(7,'R'),(56,'r'),(63,'r'),(9,'P'),(14,'P'),(49,'p'),(54,'p'),(18,'N'),(45,'n'),(26,'B'),(37,'b'),(3,'Q'),(59,'q')]: put(s,p)
    rows=[]
    for rank in range(7,-1,-1):
        row=''; empty=0
        for file in range(8):
            c=board[rank][file]
            if c=='.': empty+=1
            else:
                if empty: row+=str(empty); empty=0
                row+=c
        if empty: row+=str(empty)
        rows.append(row)
    return '/'.join(rows)+f' {stm} - - 0 1'
for sq in range(64):
    bk=60 if sq!=60 else 63
    out.append(make_fen(sq,bk,'w' if sq%2==0 else 'b'))
for sq in range(64):
    wk=4 if sq!=4 else 0
    out.append(make_fen(wk,sq,'b' if sq%2==0 else 'w'))
with open(sys.argv[1],'w') as f:
    f.write('\n'.join(out)+'\n')
PY

java --add-modules jdk.incubator.vector -cp "$TMP/classes" \
  com.kelseyde.calvin.search.JavaEvalBatchParityDriver < "$TMP/fens.txt" \
  | awk '{print $3}' > "$TMP/java-evals.txt"
(
  while IFS= read -r fen; do
    printf 'position fen %s\neval\n' "$fen"
  done < "$TMP/fens.txt"
  printf 'quit\n'
) | (cd "$TMP/native" && ./calvin-real-net-test) \
  | awk '/^-?[0-9]+$/ {print}' > "$TMP/native-evals.txt"
if ! diff -u "$TMP/java-evals.txt" "$TMP/native-evals.txt"; then
  echo "FAIL: Java/native real-network evaluation mismatch" >&2
  exit 1
fi
COUNT="$(wc -l < "$TMP/java-evals.txt" | tr -d ' ')"
[[ "$COUNT" -eq 128 ]] || { echo "FAIL: expected 128 evaluations, got $COUNT" >&2; exit 1; }
# Also check that the native SIMD/scalar forward implementation agrees with
# its independent scalar reference under the official network parameters.
(cd "$TMP/native" && printf 'verify-nnue-forward\nquit\n' | ./calvin-real-net-test) \
  | grep -q 'NNUE forward-kernel verification PASS:'
echo "PASS: Java/native official-network evaluation parity ($COUNT positions; SHA-256 $SHA)"
echo "PASS: native NNUE forward kernel vs scalar reference using official network"
