# Calvin 6.1.1 — Stage 69 release readiness

**Status: release candidate source package; not yet certified for tournament use.**

## Android build requirements

The Android build is configured for **ARM64 / ARMv8-A + NEON**, Android **API 24**, Android NDK **r27c (27.2.12479018)**, and generic CPU scheduling (`-mtune=generic`). The GitHub Actions workflow installs the pinned NDK with `nttld/setup-ndk@v1`, verifies its exact revision, builds the engine, and checks the ELF architecture, 16 KiB load-segment alignment, NEON instructions, and absence of `libc++_shared.so`.

The workflow expects the original network to already be present in the repository at either `calvin/calvin1024_8b.nnue` or `src/main/resources/calvin1024_8b.nnue`. It may also be supplied with `CALVIN_NET_FILE` when running `build-android.sh` manually.

## Required original NNUE file

The engine must be built with the original Calvin network, not a substitute:

- File name: `calvin1024_8b.nnue`
- Exact size: `12,589,120` bytes
- Required SHA-256: `85959e702a2147cceaf6829a6933211865e2c271d434f394ac46063b90f7a6b3`

The file is intentionally **not included** in this source ZIP. The Android build script and CMake configuration reject a missing or mismatched network. Do not bypass this check, and do not ship an executable built with a zero-filled or otherwise synthetic test network.

## Manual build

From the repository root, after the exact network is present:

```bash
cd calvin
export ANDROID_NDK_HOME=/path/to/android-ndk-r27c
API=24 CALVIN_CPU_TUNE=generic bash build-android.sh
```

Expected output: `calvin/out-android/calvin`. The NNUE weights are embedded in the executable, so no separate network sidecar should be needed at runtime.

## Required phone validation before a tournament

After the workflow succeeds, copy the produced `calvin` binary to the phone and verify it there before adding it to Chess For All:

1. Confirm it is an ELF 64-bit AArch64 executable and that the file is executable.
2. Run `uci` and `isready`; confirm `uciok` and `readyok`.
3. Run `position startpos` followed by `go depth 10`; confirm a legal `bestmove` is returned.
4. Test a FEN position, `ucinewgame`, and a stopped/infinite search; confirm the engine remains responsive and does not crash.
5. Run several games at the intended tournament settings, then check for hangs, illegal moves, abnormal evaluation output, and thermal/battery impact.

A successful CI build alone does not establish device stability, rating, playing strength, or tournament readiness. Do not treat a successful compile as a substitute for the phone tests above.

## Stage 69 checks performed during source review

The following checks were run on a host Clang build with a temporary all-zero network whose only purpose was to allow the native executable to start. These are correctness checks, not real-network evaluation tests:

- Native host compile and `--version` smoke test passed.
- Six standard perft totals passed: start position depth 4, Kiwipete depth 3, en-passant/endgame depth 4, and three promotion/middlegame fixtures.
- UCI identity, `uciok`/`readyok` path, 133 advertised options, 128 SPSA tunables, and `go perft 2` passed.
- Native diagnostics passed for fused accumulator updates, move-generated accumulator updates, king-bucket/mirror refresh, accumulator and feature-row alignment, NNUE forward scalar/SIMD comparison, new-game TT reset, null move, repetition, Chess960, move picker, 107,648 slider blocker subsets, 66,176 attack queries, board bitboards, incremental Zobrist hashes, fixed move buffers, TT stripes, and worker-history isolation.
- A UCI search smoke test returned `bestmove` with the temporary network.
- Java/C++ FEN parser acceptance parity passed for 162 fixtures.
- The AArch64 API-24 compiler flag probe emitted an AArch64 object with `-march=armv8-a+simd -mtune=generic`.

The Java/C++ FEN-roundtrip test and Java-vector fused-accumulator parity test did not finish within the available execution window. The complete Android NDK link, real-network run, on-phone UCI tests, and tournament games have not been performed here. The all-zero test network and host executable are not included in this package.
