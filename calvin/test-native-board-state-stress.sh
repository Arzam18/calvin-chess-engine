#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CALVIN="$ROOT/calvin"
command -v g++ >/dev/null 2>&1 || { echo 'SKIP: native Board-state stress test requires g++'; exit 0; }
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
g++ -std=c++17 -O2 -Wall -Wextra -Wpedantic -pthread \
  "$CALVIN/NativeBoardStateStressVerifier.cpp" -o "$TMP/board-state-stress"
"$TMP/board-state-stress"
