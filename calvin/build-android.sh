#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
NDK="${ANDROID_NDK_HOME:-${ANDROID_NDK_ROOT:-}}"
if [[ -z "$NDK" || ! -d "$NDK" ]]; then
  echo "ERROR: Set ANDROID_NDK_HOME to Android NDK r27c (27.2.12479018)." >&2
  exit 2
fi
API="${API:-24}"
OUT="${OUT_DIR:-$ROOT/out-android}"
mkdir -p "$OUT"
CLANG="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android${API}-clang++"
if [[ ! -x "$CLANG" ]]; then echo "ERROR: Missing compiler: $CLANG" >&2; exit 2; fi
EMBED="$OUT/calvin_embed.S"
sed "s|@CALVIN_NET_PATH@|$ROOT/calvin1024_8b.nnue|g" "$ROOT/calvin_embed.S.in" > "$EMBED"
"$CLANG" -std=c++17 -O3 -DNDEBUG -fno-rtti \
  -march=armv8-a+simd -mtune=cortex-a76 -static-libstdc++ \
  -Wl,-z,max-page-size=16384 -Wl,-z,common-page-size=16384 \
  -DCALVIN_EMBEDDED_NET=1 "$ROOT/calvin.cpp" "$EMBED" -o "$OUT/calvin"
"$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-readelf" -h "$OUT/calvin" | grep -E 'Class:|Machine:|Type:'
"$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-readelf" -l "$OUT/calvin" | grep -E 'LOAD|INTERP'
file "$OUT/calvin"
echo "Built: $OUT/calvin"
echo "NNUE is embedded; no sidecar network file is required at runtime."
