# Calvin 6.1.1 — Native C++ Port (Stage 9)

The native implementation remains in the intentionally **flat** `calvin/` directory. The native UCI identity and `--version` output both report `Calvin 6.1.1`. The original Java project is retained at its original paths and has not been modified.

## Current status

Stage 9 translates the core of Calvin Java's optimized move-generation algorithm into the native C++ implementation:

- Imports Calvin Java's 64 rook and 64 bishop magic multipliers and their exact shifts.
- Recreates Java's edge-excluding movement masks and blocker-subset attack tables; slider queries use occupancy-masked magic indexing instead of directional ray scans.
- Computes side/type bitboards once per generation call, followed by Java-style checker masks, single-check capture/push evasion masks, pinned-piece masks and per-piece pin rays.
- Generates king moves first with temporary king removal and opponent attack tests; double check returns only those legal king moves.
- Uses Java-compatible pawn single/double pushes, captures, promotions, en-passant legality checks, knight/sliding attack masks, direct-check filter masks and castling restrictions.
- Ordinary non-king moves are filtered by check-evasion and pin-ray masks rather than applying every candidate with make/unmake. En-passant still uses make/unmake king-safety validation because it can expose horizontal slider attacks; king moves and castling use attack/path checks.
- Keeps the Stage 7 deferred PVS/quiescence move-picker stages, Java-style filter categories and Java-inspired stable generation ordering.
- Adds `verify-movegen`, which checks all 107,648 rook/bishop blocker subsets against an independent directional ray-attack implementation.

The source-derived attack/pin/evasion implementation passes the listed standard perft cases, 800 randomized legal-position move-set comparisons, and 42 original Java move-generation test FENs against the Stage 8 make/unmake generator. Those comparisons are not a Java runtime comparison. Exact array ordering, all malformed-position edge semantics, and complete Java MoveGenerator differential testing remain open. The board itself is still mailbox-backed; side/type bitboards are reconstructed from its 64 squares at each generation call.

**Calvin is still not a complete feature-for-feature, algorithm-for-algorithm, or strength-validated port.** Searcher/ParallelSearcher parity, all support utilities, official-network evaluation parity and Android/device testing remain outstanding. See [`PORT-AUDIT.md`](PORT-AUDIT.md) and [`VERIFICATION.md`](VERIFICATION.md).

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
- Diagnostics/utilities: `perft`, `fen`, `display`/`d`, `eval`, `hashfull`, `threats`, `params`, `pretty`, `bench`, `verifyaccum`, `verify960`, `verify-movepicker`, `verify-movegen`.
- Offline data filter: `calvin data-debugger <input-file> <output-file>`.

`scoredata input <file> output <file> [soft <nodes>] [hard <nodes>] [resume <offset>]` runs the native training-data scorer. It allocates 20 workers with 64 MB hash tables each (about 1.28 GB for TT storage), so it is a desktop/offline utility, not an A16-friendly command. It processes full 10,000-row batches like the Java implementation. The `pretty` command/option currently preserves the toggle interface; the full Java ANSI console presentation remains outstanding.

## Android build

The project retains its Android NDK build script/workflow for ARM64 Bionic, API 24 and NDK r27c (`27.2.12479018`), using ARMv8-A NEON. The Stage 9 Android build was **not** run in this environment; the official network is also required. Do not treat host builds or sanitizer checks as Android verification.

## Search comparison

`compare-depth.py` remains available for matched Java/native searches. The included Stage 3 synthetic depth comparison is historical and predates the Stage 4 TT/tunable changes. Rerun the harness with the same official network, options, positions and limits before drawing conclusions. Zero-weight fixtures test only plumbing and mechanics; they do not measure real evaluation, playing strength or A16 performance.
