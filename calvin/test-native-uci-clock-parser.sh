#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CALVIN="$ROOT/calvin"
if ! command -v g++ >/dev/null 2>&1; then
  echo "SKIP: UCI clock-parser test requires g++"
  exit 0
fi
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
g++ -std=c++17 -O2 -DNDEBUG -pthread -Wall -Wextra -Wpedantic \
  "$CALVIN/calvin.cpp" -o "$TMP/calvin-uci-clock-parser-test"
"$TMP/calvin-uci-clock-parser-test" --selftest-uci-clock-parser
