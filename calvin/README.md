# Calvin 6.1.1 — Native C++ Port (Stage 6)

The native implementation remains in the intentionally **flat** `calvin/` directory. The native UCI identity and `--version` output both report `Calvin 6.1.1`. The original Java project is retained at its original paths and is unchanged.

## Current status

Stage 6 continues the native search and utility port under the requested Calvin 6.1.1 engine identity:

- Calvin's transposition table now uses the original four-entry bucket scheme, the 16-byte two-`uint64_t` entry encoding, Java's 32-bit Zobrist key matching/indexing and replacement policy, and Java-compatible mate-score normalization.
- All 129 `EngineConfig` tunables are exposed through UCI `option` declarations and `setoption`; `params` emits the matching SPSA rows. Their values are connected to the native search/evaluation/time-management call sites.
- Added `threats`, `params`, `hashfull`, `fen`, `display`/`d`, `pretty` toggle, `go perft`, sorted perft divide output, and the Java 50-position `bench` suite (including the three-run startup behavior).
- Added the Java `scoredata` training-data scoring workflow with 20 workers, 64 MB per-worker TT, soft/hard node limits, 30-second search cap, 10,000-row batches and resume offsets.
- Added a portable `data-debugger <input> <output>` command implementing the Java data filter and flushing the final partial batch.
- Corrected invalid-FEN handling so a failed `position fen` command does not replace the existing board.

**This is still not a complete feature-for-feature or algorithm-for-algorithm port.** The native search still generates all legal moves before selecting among stages; it does not yet reproduce Java's lazy `MoveGenerator` filters and staged move arrays. The scoredata implementation still needs full Java differential testing (including the Java 15-second future timeout); actual Pretty terminal rendering and the remaining SAN/PGN and standalone utility facilities are not fully ported. Full branch-by-branch search equivalence and Lazy SMP scheduling equivalence are not proven. See [`PORT-AUDIT.md`](PORT-AUDIT.md).

## Required network

The uploaded source archive does not contain the official `calvin1024_8b.nnue`. The exact expected file is 12,589,120 bytes with SHA-256:

`85959e702a2147cceaf6829a6933211865e2c271d434f394ac46063b90f7a6b3`

Place that **unchanged official file** at `src/main/resources/calvin1024_8b.nnue` or directly inside `calvin/`, or set `CALVIN_NET_FILE` / `-DCALVIN_NET_FILE=...`. CMake checks the exact size and hash before embedding. A missing or different file is rejected. No placeholder, zero-weight, or fabricated network is shipped.

## Host build

```sh
cmake -S calvin -B build-calvin -DCMAKE_BUILD_TYPE=Release
cmake --build build-calvin -j2
ctest --test-dir build-calvin --output-on-failure
```

With the official network available, run:

```sh
./calvin/test-native.sh ./build-calvin/calvin
```

The test script includes the recorded Java NNUE output parity expectations and therefore requires the original verified network. It must not be run against a synthetic fixture and interpreted as an NNUE test.

## Native commands

- UCI options: `Hash`, `Threads`, `Ponder`, `UCI_Chess960`, `Pretty`, plus all 129 Java tunables.
- UCI commands: `uci`, `isready`, `ucinewgame`, `position`, `go`, `stop`, `ponderhit`, `setoption`, `scoredata`, `quit`.
- Search: `depth`, `movetime`, `nodes`, `wtime`/`btime`, `winc`/`binc`, `infinite`, `ponder`, `searchmoves`, and `go perft <depth>`.
- Diagnostics/utilities: `perft`, `fen`, `display`/`d`, `eval`, `hashfull`, `threats`, `params`, `pretty`, `bench`, `verifyaccum`, `verify960`.
- Offline data filter: `calvin data-debugger <input-file> <output-file>`.

`scoredata input <file> output <file> [soft <nodes>] [hard <nodes>] [resume <offset>]` runs the native training-data scorer. It allocates 20 workers with 64 MB hash tables each (about 1.28 GB for TT storage), so it is a desktop/offline utility, not an A16-friendly command. It processes full 10,000-row batches like the Java implementation. The `pretty` command/option currently preserves the toggle interface; the full Java ANSI console presentation remains outstanding.

## Android build

The project retains its Android NDK build script/workflow for ARM64 Bionic, API 24 and NDK r27c (`27.2.12479018`), using ARMv8-A NEON. The Stage 4 Android build was **not** run in this environment; the official network is also required. Do not treat host builds or sanitizer checks as Android verification.

## Search comparison

`compare-depth.py` remains available for matched Java/native searches. The included Stage 3 synthetic depth comparison is historical and predates the Stage 4 TT/tunable changes. Rerun the harness with the same official network, options, positions and limits before drawing conclusions. Zero-weight fixtures test only plumbing and mechanics; they do not measure real evaluation, playing strength or A16 performance.
