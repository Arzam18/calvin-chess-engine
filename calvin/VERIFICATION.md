# Calvin Stage 5 — Verification Record

**Date:** 14 December 2026  
**Input:** `calvin-chess-engine-main (1).zip` (Calvin 6.2.0-SNAPSHOT)  
**Native layout:** flat `calvin/` directory; original Java source retained unchanged.

## Input limitation

The uploaded archive contains 62 Java production source files and 26 Java test source files. It does not contain the official `calvin1024_8b.nnue` (expected 12,589,120 bytes; SHA-256 `85959e702a2147cceaf6829a6933211865e2c271d434f394ac46063b90f7a6b3`). A temporary zero-weight file of the required byte length was used only to execute board/search/UCI mechanics tests. It was deleted and is not in the source or deliverables.

## Stage 5 host checks

- GCC C++17 host build at `-O1 -DNDEBUG -pthread -Wall -Wextra -Wpedantic`: passed.
- C++17 syntax/warnings check: passed.
- Exact TT unit smoke test: `sizeof(TTEntry)==16`; four-way table probe/store/clear and positive/negative mate-score normalization passed.
- Standard perft suite:
  - Start position depth 4: 197,281.
  - Kiwipete depth 3: 97,862.
  - En-passant endgame depth 4: 43,238.
  - Promotion/castling position depth 3: 9,467.
  - Perft position 5 depth 3: 62,379.
  - Perft position 6 depth 3: 89,890.
- `go perft 2` start position root divide: 400 total nodes.
- `verifyaccum`: passed against full accumulator refresh using the synthetic zero-weight fixture; this checks update mechanics, not real NNUE outputs.
- `verify960`: passed Shredder-FEN, Chess960 castling overlap cases, undo and accumulator mechanics.
- UCI handshake/options: 134 options observed (5 built-in + 129 EngineConfig tunables).
- `params`: 129 SPSA rows observed; setting `LmrBase` through UCI updated the reported parameter value.
- Java 50-position Bench command completed; synthetic fixture only. Result is not comparable to official Bench performance.
- `data-debugger` smoke test: five input rows, three excluded by Java filters, two retained; final partial batch was written.
- `scoredata` smoke test: one valid start-position row plus 9,999 prefiltered rows; output contained one scored row and excluded 9,999. The 20-worker/64 MB TT-per-worker setup peaked at approximately 1.37 GB RSS.
- ASan/UBSan: passed start-position perft depth 4, `verifyaccum` and `verify960`.

## Not verified / still incomplete

- Native `scoredata` is implemented and smoke-tested, but the Java 15-second future timeout and full progress/error behavior are not yet differential-tested. The standalone `DataDebugger` filter is also ported.
- Full Java Pretty ANSI console rendering is not ported; the Pretty toggle interface exists.
- Java SAN/PGN and all remaining standalone utility facilities are not all represented in C++.
- The C++ move picker still generates the complete legal-move list before selecting moves. It does not reproduce Java's lazy stage-specific move generation and arrays.
- Full Java `Searcher` branch-by-branch equivalence, exact fail-high/fail-low/stack behavior, and Lazy SMP scheduling/result aggregation are not proven, despite the native 129-option tunable surface being exposed and connected to native formulas.
- A fresh Stage 5 ThreadSanitizer run was not completed.
- Real Java-vs-C++ NNUE evaluation parity is blocked by the absent official network. The historical Stage 3 synthetic depth CSV is not a Stage 4 comparison.
- Clean CMake embedded-network build, Android NDK r27c/API 24 build, AArch64 ELF/instruction verification, DroidFish runtime and Samsung Galaxy A16 testing were not performed.
- No playing-strength equivalence is claimed.

**Conclusion:** Stage 4 is a substantially expanded and host-tested native baseline. It is not yet a completed full port. The remaining algorithmic move-picker/search parity and omitted support utilities, followed by official-network and Android/device validation, still block completion.


## Stage 6 — Calvin 6.1.1 UCI identity regression

| Check | Result | Qualification |
|---|---|---|
| `--version` | Passed | Built host test executable reports `Calvin 6.1.1 C++ Native Port`. |
| UCI `id name` | Passed | Built host test executable emits exactly `id name Calvin 6.1.1`. |
| Start-position perft depth 4 | 197,281 — passed | Test executable used a temporary zero-weight NNUE fixture; perft is evaluation-independent. |
| Kiwipete perft depth 3 | 97,862 — passed | Test executable used a temporary zero-weight NNUE fixture. |
| En-passant endgame perft depth 4 | 43,238 — passed | Test executable used a temporary zero-weight NNUE fixture. |

The temporary test executable was compiled from a temporary copy of `calvin.cpp` with a test-only zero-network loader. That test hook is **not** included in the deliverables. These checks do not validate the official NNUE, Android compilation, search parity or playing strength.
