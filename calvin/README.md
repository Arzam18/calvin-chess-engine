# Calvin 6.2.0-SNAPSHOT — Native C++ Port (Stage 3)

The native engine is kept in this intentionally **flat** `calvin/` directory. The original Java source tree remains at its original project paths and is retained unchanged.

## Current status

Stage 3 adds Chess960 castling, Shredder-FEN rook origins, incremental Chess960 NNUE deltas, persistent histories, correction-history tables, expanded PVS/pruning/reduction/extension logic, Lazy SMP workers, thread-safe shared TT access, and UCI `Ponder`/`ponderhit` behavior.

**This is not yet a full feature- or algorithm-parity port.** In particular, the Java staged move picker now has closer incremental selection/classification behavior, but the native implementation still generates the complete legal-move list up front rather than using Java’s lazy stage filters; the full 129-option EngineConfig tuning surface is not exposed/applied; and Java's pretty console, Bench, scoredata/training, SAN/PGN and utility facilities are not all ported. See [`PORT-AUDIT.md`](PORT-AUDIT.md) for the full coverage and remaining work.

## Required network

The uploaded source archive does not contain the official `calvin1024_8b.nnue`. The exact expected file is 12,589,120 bytes with SHA-256:

`85959e702a2147cceaf6829a6933211865e2c271d434f394ac46063b90f7a6b3`

Place that **unchanged official file** at `src/main/resources/calvin1024_8b.nnue` or directly inside `calvin/`, or set `CALVIN_NET_FILE` / `-DCALVIN_NET_FILE=...`. The CMake build checks the exact size and hash before embedding. A missing or different file is rejected. No placeholder, zero-weight, or fabricated network is shipped.

## Host build

```sh
cmake -S calvin -B build-calvin -DCMAKE_BUILD_TYPE=Release
cmake --build build-calvin -j2
ctest --test-dir build-calvin --output-on-failure
```

With the official network available, run the full native checks:

```sh
./calvin/test-native.sh ./build-calvin/calvin
```

The `test-native.sh` script includes the recorded Java NNUE output parity expectations and therefore requires the original verified network. It must not be run against a synthetic fixture and interpreted as an NNUE test.

## UCI surface currently implemented

- `Hash`, `Threads`, `Ponder`, `UCI_Chess960`
- `uci`, `isready`, `ucinewgame`, `position`, `go`, `stop`, `ponderhit`, `setoption`, `quit`
- Search limits: depth, movetime, nodes, wtime/btime, winc/binc, infinite, ponder and searchmoves
- Native diagnostics: `perft`, `d`, `eval`, `verifyaccum`, `verify960`, `help`

The Java engine exposes many additional tunable options and commands. These are not silently claimed as implemented in C++.

## Android build

The project retains its Android NDK build script/workflow for ARM64 Bionic, API 24 and NDK r27c (`27.2.12479018`), using ARMv8-A NEON. The native build was **not** run in this environment; the official network is also required. Do not treat the host build/sanitizer checks as Android verification.

## Depth comparison

Use `compare-depth.py` to compare the Java and native UCI engines with identical positions, Hash, Threads and limits. The harness supports repeated warm-up on a separate FEN so the measured positions do not inherit warm-up TT entries. Both engines must use the same original verified NNUE. A zero-weight fixture can only smoke-test UCI/search plumbing; it cannot measure real search quality or strength. The included `SYNTHETIC-DEPTH-COMPARISON.csv` is explicitly a synthetic-only diagnostic, not a benchmark.
