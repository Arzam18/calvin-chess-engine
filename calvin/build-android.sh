#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
NDK="${ANDROID_NDK_HOME:-${ANDROID_NDK_ROOT:-}}"
if [[ -z "$NDK" || ! -d "$NDK" ]]; then
  echo "ERROR: Set ANDROID_NDK_HOME to Android NDK r27c (27.2.12479018)." >&2
  exit 2
fi
API="${API:-24}"
# Keep instruction selection at the ARMv8-A + NEON baseline while using
# generic scheduling by default. A device-specific tune may be supplied only
# after measuring it on the intended phone.
CPU_TUNE="${CALVIN_CPU_TUNE:-generic}"
OUT="${OUT_DIR:-$ROOT/out-android}"
mkdir -p "$OUT"
CLANG="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android${API}-clang++"
if [[ ! -x "$CLANG" ]]; then echo "ERROR: Missing compiler: $CLANG" >&2; exit 2; fi

# Accept either the flat native-folder copy or the original Java resource path.
NET="${CALVIN_NET_FILE:-}"
if [[ -z "$NET" ]]; then
  if [[ -f "$ROOT/calvin1024_8b.nnue" ]]; then
    NET="$ROOT/calvin1024_8b.nnue"
  elif [[ -f "$ROOT/../src/main/resources/calvin1024_8b.nnue" ]]; then
    NET="$ROOT/../src/main/resources/calvin1024_8b.nnue"
  fi
fi
if [[ -z "$NET" || ! -f "$NET" ]]; then
  echo "ERROR: Missing original Calvin network calvin1024_8b.nnue." >&2
  echo "Place it in calvin/ or src/main/resources/, or set CALVIN_NET_FILE." >&2
  echo "This uploaded ZIP does not contain the NNUE file." >&2
  exit 2
fi
NET_SIZE="$(stat -c '%s' "$NET")"
NET_SHA="$(sha256sum "$NET" | awk '{print $1}')"
if [[ "$NET_SIZE" != "12589120" || "$NET_SHA" != "85959e702a2147cceaf6829a6933211865e2c271d434f394ac46063b90f7a6b3" ]]; then
  echo "ERROR: Calvin NNUE file does not match the source snapshot." >&2
  echo "Expected: 12589120 bytes, SHA-256 85959e702a2147cceaf6829a6933211865e2c271d434f394ac46063b90f7a6b3" >&2
  echo "Actual:   ${NET_SIZE} bytes, SHA-256 ${NET_SHA}" >&2
  exit 2
fi
EMBED="$OUT/calvin_embed.S"
sed "s|@CALVIN_NET_PATH@|$NET|g" "$ROOT/calvin_embed.S.in" > "$EMBED"
"$CLANG" -std=c++17 -O3 -DNDEBUG -fno-rtti \
  -march=armv8-a+simd "-mtune=${CPU_TUNE}" -static-libstdc++ \
  -Wl,-z,max-page-size=16384 -Wl,-z,common-page-size=16384 \
  -DCALVIN_EMBEDDED_NET=1 "$ROOT/calvin.cpp" "$EMBED" -o "$OUT/calvin"
"$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-readelf" -h "$OUT/calvin" | grep -E 'Class:|Machine:|Type:'
"$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-readelf" -l "$OUT/calvin" | grep -E 'LOAD|INTERP'
file "$OUT/calvin"
echo "Built: $OUT/calvin"
echo "NNUE is embedded; no sidecar network file is required at runtime."
