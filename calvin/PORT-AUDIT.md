# Calvin 6.2.0-SNAPSHOT — Native Port Audit (Stage 3)

**Audit date:** 14 December 2026  
**Reference archive:** `calvin-chess-engine-main (1).zip`  
**Native source layout:** flat `calvin/` directory; original Java project retained at its original paths.

## 1. Reference-source inventory

| Component | Observed contents |
|---|---:|
| Java production source | 62 files; approximately 10,320 lines |
| Java test source | 26 files |
| Java engine configuration tunables | 129 `Tunable` declarations in `EngineConfig.java` |
| Native implementation | One flat C++17 translation unit (`calvin.cpp`) plus build, test and documentation files |
| Official NNUE in uploaded archive | **Absent** |

The original Java files are preserved byte-for-byte in this package. The native implementation is an independent C++ implementation based on the Java source; matching file counts would not demonstrate algorithmic parity.

## 2. Stage 3 native functionality added or expanded

### Board, variants and evaluation lifecycle

- Standard-chess make/unmake, legal move generation, perft, FEN, Zobrist keys and draw checks remain present.
- Added Chess960 rook-origin castling rights and Shredder-FEN file-letter castling rights.
- Added `UCI_Chess960` behavior for Chess960 castling move encoding and FEN output. The engine accepts GUI-supplied FRC/DFRC positions through FEN; it does not generate random starting positions itself (the Java source likewise relies on the GUI-provided position).
- Castling make/unmake handles stationary king, stationary rook and king/rook overlap cases.
- Incremental NNUE accumulator deltas now use the actual Chess960 king and rook origin/destination squares.
- Added `verify960` and extended `verifyaccum` self-checks.

### Search

- Searcher objects and their history state persist across `go` commands; `ucinewgame` clears them.
- Added quiet, capture and continuation-history structures, killer updates and pawn/non-pawn/counter correction-history tables.
- Expanded the alpha-beta/PVS search with TT-PV/bound handling, IIR, aspiration-window retry, pruning and reduction/extension logic, fail-high tracking and history updates.
- Changed move selection to incremental selection-sort rather than sorting the entire move list eagerly; it preserves the staged-priority bands used by Calvin (TT, good noisy, killers, good quiet, bad noisy, bad quiet).
- Matched the quiet-check/quiet-killer classification more closely, including quiet checking killers in the killer stage.
- Implemented the `skipQuiets(true)` effect: after quiet futility, history, or late-move pruning triggers, remaining quiet moves are skipped and do not increment the move count.
- Added Lazy-SMP-style parallel workers: each worker has its own board and search state, with a synchronized shared transposition table and shared stop signal.
- Corrected in-check extension direction and made the depth limit match the Java engine's reported completed-iteration semantics.
- Added `Ponder`, `go ponder`, `ponderhit`, and optional ponder-move output using the child-position TT entry.
- Corrected TT-move classification to match Java `MoveType.TT_MOVE` (not a normal quiet/good-noisy move, with zero history score).
- Corrected soft-time stability accounting: the fallback root move is not counted as previous-best evidence during the first completed iteration, matching Java `ThreadData` behavior.

## 3. Remaining parity gaps — do not mark the port complete

The Stage 3 implementation is substantially closer, but it is **not yet a fully feature-for-feature or algorithm-for-algorithm port**.

### Search and move ordering

- The Java `StandardMovePicker` and `QuiescentMovePicker` use explicit lazy stages (TT move, generated noisy moves, good noisy, killers, quiets, bad noisy and bad quiet). The C++ implementation now uses incremental selection and closer stage-priority/classification behavior, but still generates the full legal-move list before selecting the next move. It does not yet translate Java’s lazy `MoveGenerator` filters and staged arrays directly.
- The C++ search contains native versions of many pruning, reduction, extension and history mechanisms, but it has not been verified branch-by-branch against all 1,052 lines of Java `Searcher.java` or all associated configuration-dependent behavior.
- Exact SEE threshold/ordering parity, all search-stack bookkeeping, fail-high/fail-low behavior, aspiration widening and helper-thread scheduling still require differential verification.
- `EngineConfig.java` declares 129 tunables. The native engine currently hard-codes the implemented defaults and does **not** expose or apply the full 129-option UCI tuning surface.
- Lazy SMP shares a synchronized TT and stops helpers when the main worker completes, but its scheduling and result aggregation are not proven identical to Java `ParallelSearcher`.

### UCI and support utilities

- Core UCI handshake, position/go/stop, Hash, Threads, Ponder and UCI_Chess960 are implemented.
- The `Pretty` console presentation, Java `bench` command and full `scoredata`/training-data commands are not ported.
- Java SAN/PGN notation, training debugger/scorer, and other standalone utility classes do not all have native C++ equivalents. These are still open port-coverage decisions.

### Network, platform and strength validation

- The uploaded archive contains no official `calvin1024_8b.nnue` network. The build system rejects a missing or hash-mismatched network. No synthetic/zero network is included in the deliverables.
- Real Java-vs-C++ NNUE output parity and real-network incremental-evaluation parity cannot be rerun from this archive.
- Android NDK r27c/API 24 compilation, AArch64 ELF/disassembly verification, Android runtime/DroidFish testing and Samsung Galaxy A16 performance testing have not been performed in this environment.
- No playing-strength equivalence is claimed.

## 4. Depth investigation — evidence and limits

The original source ZIP has no official `calvin1024_8b.nnue`. A temporary all-zero fixture was used solely to exercise Java and C++ UCI/search loops, then excluded from the deliverables. Both engines ran Hash=16, Threads=1 on five identical positions. A separate warm-up FEN was searched to target depth 18 before two alternating measurement rounds. Full rows are in `DEPTH-COMPARISON.md` and `SYNTHETIC-DEPTH-COMPARISON.csv`.

At fixed target `go depth 10` (both report completed depth 9), C++ searched **1.38x** as many nodes in total across the ten paired samples, so search-tree behavior is still different. At fixed `go movetime 500`, average reported depth was **18.9 Java vs 19.7 C++**, and average reported NPS was **156,800 Java vs 212,834 C++**. Mean reported search time was 407 ms vs 362 ms. C++ went deeper in some positions and less deep in others; best moves matched in 8/10 time-limited comparisons. These are synthetic host results only, not device or strength results.

A concrete soft-time mismatch was found and fixed. Java does not count best-move or score stability until there is a previous completed iteration. C++ previously counted its fallback first legal move as stability evidence in the first iteration, which could prematurely lower its soft-time budget. The native code now updates those counters only when `completedDepth > 0`. The post-fix synthetic host comparison is slightly better for C++ average completed depth, but position-level variability remains.

The quiet-skip, incremental-selection, TT-move classification and soft-time corrections reduce identified mismatches. They do not prove complete parity: lazy generation stages, exact search branch logic and all tunables remain. A conclusive A16 diagnosis requires the official NNUE in both engines, Java-vs-C++ evaluation parity, an Android ARM64 build with instruction verification, and matched searches on the device. Compare depth with nodes, NPS, time, score and best move.

## 5. Verification actually run for Stage 3

| Check | Result | Qualification |
|---|---|---|
| Fresh host C++17 `-O3 -DNDEBUG` build | Passed | GCC host build; not Android |
| Start-position perft depth 4 | 197,281 — passed | Standard chess |
| Kiwipete perft depth 3 | 97,862 — passed | Standard chess |
| En-passant endgame perft depth 4 | 43,238 — passed | Standard chess |
| Promotion/castling perft depth 3 | 9,467 — passed | Standard chess |
| Perft-suite position 5 depth 3 | 62,379 — passed | Standard chess |
| Perft-suite position 6 depth 3 | 89,890 — passed | Standard chess |
| Incremental accumulator self-check | Passed | Uses synthetic zero-weight fixture; checks delta/update mechanics only |
| Chess960 self-check | Passed | Four castling overlap/origin cases, FEN, undo and accumulator mechanics |
| ASan + UBSan | Passed | Perft, accumulator and Chess960 self-checks |
| ThreadSanitizer | Passed | Four-thread depth-7 smoke search; no race report |
| UCI Ponder/ponderhit smoke test | Passed | Host UCI process |
| Java-vs-C++ depth harness | Completed | Synthetic zero network only; see section 4 |
| Real NNUE score parity | **Blocked** | Official network missing |
| Clean CMake embedded-network build | **Blocked as expected** | No verified network file supplied |
| Android NDK build / runtime | Not run | NDK r27c unavailable in this environment |
| Device depth/NPS and playing strength | Not run | Requires real network and A16 testing |

## 6. Completion decision

**Stage 3 is a useful, tested native development baseline, not a finished full port.** The most important remaining search task is translating the Java staged move picker and validating the complete search/configuration behavior against the Java reference. The 129 configurable tunables and the non-search utility/UCI surface also remain incomplete. Restore the exact original NNUE file before real evaluation comparisons, then run the Android build and on-device differential/strength tests.
