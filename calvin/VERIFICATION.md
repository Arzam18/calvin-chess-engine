# Calvin Stage 3 — Verification Record

**Date:** 14 December 2026  
**Input:** `calvin-chess-engine-main (1).zip` (Calvin 6.2.0-SNAPSHOT)

## Input limitations

The uploaded source includes 62 Java production source files and 26 Java test source files, and does not include the official `calvin1024_8b.nnue`. Its expected SHA-256 is `85959e702a2147cceaf6829a6933211865e2c271d434f394ac46063b90f7a6b3`. The only network available for local host testing was a temporary zero-weight fixture. The fixture was used only for executable/search plumbing and accumulator-delta checks, then removed. It is not a Calvin model and does not provide valid evaluation parity or strength measurements.

## Stage 3 host checks

- Fresh GCC host build: C++17, `-O3 -DNDEBUG -pthread`, with `-Wall -Wextra -Wpedantic`; completed with no compiler warnings after the promotion-score bounds guard and unused-variable cleanup.
- Standard perft suite:
  - Start position depth 4: 197,281.
  - Kiwipete depth 3: 97,862.
  - En-passant endgame depth 4: 43,238.
  - Promotion/castling position depth 3: 9,467.
  - Perft position 5 depth 3: 62,379.
  - Perft position 6 depth 3: 89,890.
- `verifyaccum`: all legal child positions in the built-in standard and Chess960 test set matched a full accumulator refresh. This verifies state-delta mechanics with the fixture, not official NNUE outputs.
- `verify960`: passed Shredder-FEN, Chess960 castling move encoding, stationary king/rook and overlap cases, undo restoration, and incremental accumulator deltas.
- ASan/UBSan: passed start-position perft, Kiwipete perft, `verifyaccum`, and `verify960`.
- ThreadSanitizer: final-source four-thread, 2,000-node UCI smoke search completed (depth 8 reached) without a ThreadSanitizer race report.
- UCI smoke test: handshake, fixed-depth `go`, `Ponder` option, optional `bestmove ... ponder ...`, `go ponder`, and `ponderhit` passed.
- Java-vs-C++ compare harness completed two alternating fixed-depth and fixed-time rounds after a separate warm-up FEN, with Hash=16 / Threads=1. It used the temporary zero-weight fixture, so its metrics are diagnostic only. See `DEPTH-COMPARISON.md` and `SYNTHETIC-DEPTH-COMPARISON.csv`.
- Latest search-loop changes also pass the six-position perft suite, ASan/UBSan, final-source four-thread ThreadSanitizer smoke search and UCI Ponder/ponderhit smoke test.
- Matched Java source review found and corrected a first-iteration best-move/score stability bug in the native soft-time budget. A post-fix synthetic host comparison (zero network fixture) is recorded in `DEPTH-COMPARISON.md`; it is not an A16 performance result.

## Not verified

- Real Java-vs-C++ NNUE output parity. The actual network is missing.
- Clean CMake embedded-network build, because a valid official network was not supplied.
- Android NDK r27c/API 24 build and AArch64 ELF/disassembly checks. NDK r27c is not installed in the host environment.
- Samsung Galaxy A16/DroidFish runtime, NEON performance, on-device depth comparison or paired-game strength test.
- Exact search/feature parity with all Java source classes, including the staged move picker, the entire 129-option tuning surface, and supporting UCI/utility functions. See `PORT-AUDIT.md`.

**Conclusion:** the Stage 3 host implementation passes the listed rules, accumulator-mechanics, Chess960, sanitizer, and UCI smoke tests. It must not be represented as a complete or strength-equivalent Calvin port until the remaining parity tasks and real-network/device tests are done.
