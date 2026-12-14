> **Historical Stage 3 diagnostic only.** Stage 4 subsequently changed TT layout/replacement and search-tunable wiring. These synthetic zero-network numbers are not a Stage 4 benchmark or strength comparison.

# Calvin Java vs C++ — synthetic depth diagnostic

## Critical limitation

The uploaded Calvin source ZIP does not contain the official `calvin1024_8b.nnue`. A temporary all-zero fixture with the expected file length was used locally only to let both executables run through their UCI/search paths. It has no meaningful evaluation and is not the genuine Calvin model. The fixture is not included in this package. These figures are diagnostic only; they are not strength, real-NNUE, Android, or Galaxy A16 benchmarks.

## Test setup

- Java reference: the uploaded original Java source; C++: the current native build. Both used the same synthetic zero-weight fixture.
- Hash=16 MiB, Threads=1, five identical FENs, two measurement rounds with the engine order alternated.
- Before measurement, each engine searched a separate warm-up FEN to target depth 18 (completed depth 17); warm-up results were excluded and the measured positions did not inherit the warm-up transposition entries.
- Fixed-depth target: `go depth 10` (both engines report completed depth 9 under Calvin’s maximum-depth convention).
- Fixed-time target: `go movetime 500`. The actual UCI `info time` can be below the requested limit because the search ends between completed iterations after its soft-limit logic.
- Full rows and PVs are in `SYNTHETIC-DEPTH-COMPARISON.csv`.

## Fixed-depth comparison

Both engines completed reported depth 9 in all five positions and both measurement rounds. Mean node counts by position:

| Position | Java nodes | C++ nodes | C++ / Java |
|---|---:|---:|---:|
| startpos | 1486 | 1922 | 1.29x |
| kiwipete | 4495 | 6919 | 1.54x |
| ep-endgame | 2022 | 1914 | 0.95x |
| promotion-castling | 1404 | 2288 | 1.63x |
| rook-endgame | 3469 | 4704 | 1.36x |

Across all ten pairs, C++ searched **1.38x** as many nodes in total at the same reported depth. Best moves matched in 8/10 comparisons. This shows that the native and Java search trees are still not identical.

## Fixed 500 ms comparison

Mean results over two rounds:

| Position | Java depth | C++ depth | Java nodes | C++ nodes |
|---|---:|---:|---:|---:|
| startpos | 20.0 | 22.0 | 26298 | 70528 |
| kiwipete | 17.0 | 15.5 | 39599 | 40471 |
| ep-endgame | 18.5 | 22.5 | 77799 | 107070 |
| promotion-castling | 26.0 | 22.0 | 100544 | 78036 |
| rook-endgame | 13.0 | 16.5 | 93497 | 89522 |

Across ten time-limited searches, average completed depth was **18.9 Java** versus **19.7 C++**. Mean reported NPS was **156,800 Java** versus **212,834 C++**, with mean reported time **407 ms** versus **362 ms**. Best moves matched in 8/10 comparisons. Native depth still varies by position: C++ is shallower in some positions and deeper in others.

## Time-management finding

The source comparison found a concrete mismatch in the native soft-time logic. Calvin Java starts with no previous best move and only updates best-move/score stability after it has completed an iteration with a previous best. C++ initialized a fallback best move from the first legal root move and incorrectly counted the first completed iteration as stability evidence. That could shrink the soft-time budget prematurely. The native loop now gates both stability counters on `completedDepth > 0`, preserving the fallback best move only for safe `bestmove` output. The follow-up synthetic host comparison shows C++ average depth slightly ahead of Java (19.7 vs 18.9), but run-to-run and position variation remain; this is suggestive evidence that the fix addressed a real source-level bug, not a final device validation.

## Interpretation and remaining limits

1. The fixed-depth node-count gap remains: native C++ still searches about 1.38x as many nodes across these test pairs at reported depth 9. Search policy/tree differences remain.
2. The time-management bug described above has been fixed, and the synthetic host comparison no longer shows a lower average C++ depth. Position-level results remain mixed.
3. The native implementation has closer incremental move selection, quiet-check/quiet-killer classification, and skip-remaining-quiets behavior, but still generates all legal moves before choosing the next move. Java uses lazy move-generator stages and a full 129-option tuning surface; these remain parity work.
4. A zero-weight network changes the evaluation workload, and JVM/host scheduling still affect the results. No conclusion about actual NNUE SIMD performance or chess strength follows.

## What is needed to answer the A16 question

To verify the remaining on-device behavior, both engines must run the exact official NNUE on the same Samsung Galaxy A16, with identical FENs, Hash, Threads, UCI options and time controls. Capture `depth`, `seldepth`, `nodes`, `nps`, `time`, score and best move. Compare Java/C++ evaluation outputs and verify actual Android ARM64 NEON/DotProd instructions. The official network was not in the uploaded ZIP, and no Android build or phone run was available here.

**Conclusion:** one concrete early-soft-stop bug was found and fixed. Synthetic host testing now shows the native version slightly ahead on average completed depth, but the exact A16 result cannot be established without the original network and on-device comparison.
