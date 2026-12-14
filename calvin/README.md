# Calvin 6.2.0-SNAPSHOT — Native C++ Port

This folder is intentionally **flat**: every native-port source/build/documentation file is directly inside `calvin/`. The original Java source tree is kept separately and unmodified in the enclosing project.

**Important input requirement:** the uploaded ZIP does not contain `calvin1024_8b.nnue`. The build scripts therefore accept the original network either in this folder or at the Java source path `src/main/resources/calvin1024_8b.nnue`, and verify its recorded size and SHA-256 before embedding it. No placeholder network is supplied.

## Port details

- Native language: C++17.
- Source baseline: the uploaded Calvin `6.2.0-SNAPSHOT` archive.
- Evaluation: Calvin's supplied `calvin1024_8b.nnue` weights, loaded in the same little-endian layout defined by the Java `Network` loader.
- Architecture: 768 inputs, 1024 hidden units, 8 king buckets, horizontal mirroring, SCReLU, quantisation `[255, 64]`, scale `400`.
- NNUE accumulator updates use 16-bit operations; the AArch64 build uses NEON. The original network does not expose an int8 dot-product layer, so this build does not claim SDOT/UDOT acceleration.
- Android target: Bionic AArch64, API 24, NDK r27c `27.2.12479018`, one search thread.
- The Android binary embeds the NNUE weights, so it is a single engine executable with no runtime network sidecar.

## Build on Linux

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j2
ctest --test-dir build --output-on-failure
bash test-native.sh
```

To test a search through a pipe (the engine reads UCI asynchronously), keep the input open until the search finishes:

```sh
{ printf 'uci\nposition startpos\ngo depth 8\n'; sleep 2; printf 'quit\n'; } | ./build/calvin
```

CMake assembles the embedded network object from `calvin_embed.S.in`; no separate network file is needed at runtime.

## Build Android ARM64

Set `ANDROID_NDK_HOME` to NDK r27c, then run:

```sh
bash build-android.sh
```

The result is `out-android/calvin`. The included `android.yml` is a manual GitHub Actions workflow template; copy it to `.github/workflows/android.yml` in the repository to enable the workflow.

## Current scope and limitations

This is the first native conversion stage. It implements standard chess UCI, legal move generation, FEN positions, perft, repetition/fifty-move/insufficient-material draw detection, a transposition table, iterative deepening, PVS alpha-beta, quiescence, null-move pruning, LMR, basic history/killers, time controls, and Calvin's exact NNUE parameterisation and weight file.

It is **not yet a feature-for-feature translation** of every Java search enhancement. In particular, Lazy SMP, the Java continuation/correction-history tables, full Calvin time-stability heuristics, Chess960/DFRC castling, and Java diagnostic/utility commands are not implemented in this first port. `Threads` is restricted to 1. Do not treat its playing strength as equivalent to the Java release until it passes perft, NNUE parity, and head-to-head testing.

## Network provenance

The original network must be supplied separately at `src/main/resources/calvin1024_8b.nnue` or directly inside `calvin/`. Before embedding, the build checks for 12,589,120 bytes and SHA-256 `85959e702a2147cceaf6829a6933211865e2c271d434f394ac46063b90f7a6b3`. The Android executable then embeds the verified bytes with the assembly `.incbin` directive. The current archive itself does not include those bytes.
