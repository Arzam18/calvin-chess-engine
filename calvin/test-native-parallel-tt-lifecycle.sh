#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CALVIN="$ROOT/calvin"
for tool in g++ python3; do
  command -v "$tool" >/dev/null 2>&1 || { echo "SKIP: TT lifecycle test requires $tool"; exit 0; }
done
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/work"
# This zero-filled file only satisfies startup; no evaluation result is tested.
python3 - "$TMP/work/calvin1024_16b_hobbes_data.nnue" <<'PY'
import pathlib, sys
size = (16 * 768 * 1024 + 1024 + 2 * 1024 + 1) * 2
pathlib.Path(sys.argv[1]).write_bytes(bytes(size))
PY
g++ -std=c++17 -O2 -DNDEBUG -pthread -Wall -Wextra -Wpedantic \
  "$CALVIN/calvin.cpp" -o "$TMP/work/calvin-tt-lifecycle"
python3 - "$TMP/work/calvin-tt-lifecycle" "$TMP/work" <<'PY'
import re, subprocess, sys
binary, cwd = sys.argv[1:]
commands = ["uci", "verify-tt-stripes", "verify-tt-lifecycle", "quit"]
run = subprocess.run([binary], cwd=cwd, input="\n".join(commands)+"\n", text=True,
                     capture_output=True, timeout=90)
if run.returncode:
    print(run.stdout); print(run.stderr, file=sys.stderr)
    raise SystemExit(f"FAIL: engine exited with status {run.returncode}")
for marker, description in [
    ("TT stripe verification PASS:", "independent lock-stripe concurrency"),
    ("TT lifecycle verification PASS:", "concurrent store/probe with clear, resize and generation changes"),
]:
    if marker not in run.stdout:
        print(run.stdout); print(run.stderr, file=sys.stderr)
        raise SystemExit(f"FAIL: {description} regression did not pass")
print("PASS: independent TT stripes remain safe under concurrent store/probe")
print("PASS: TT clear/resize/generation lifecycle operations serialize safely with workers")
print("PASS: generation refresh and post-clear key invalidation")
print("NOTE: zero-filled NNUE sidecar is a startup fixture only; no evaluation-quality claim")
PY
