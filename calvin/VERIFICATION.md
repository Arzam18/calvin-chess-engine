# Calvin Native Port — Verification Record (Stage 41 current; prior stages retained)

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
- `data-debugger` Stage 23 regression: complete 10,000-row batches are appended; a final partial batch is intentionally not flushed, matching the original Java utility.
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


## Stage 7 — Java-style staged move picker and filter-aware generation

**Date:** 15 December 2026  
**Input:** uploaded `calvin-chess-engine-main.zip` Stage 6 baseline.  
**Engine identity:** `Calvin 6.1.1`; this stage does not change UCI name/version.

### Build and picker validation

- GCC C++17 host build: passed with `-O1 -DNDEBUG -pthread -Wall -Wextra -Wpedantic`; no warnings emitted.
- `verify-movepicker`: passed on:
  - Start position.
  - Kiwipete.
  - An in-check/evasion position.
  - A promotion position.
  - A discovered-check position (`4k3/8/8/8/4B3/8/8/K3R3 w - - 0 1`), reporting 11 discovered quiet checks classified according to Java's direct-check filter behavior.
- The diagnostic checks the duplicate-free union of Java-style `NOISY` and `QUIET` filtered move sets against all legal moves, PVS stage output, dedicated quiet-killer de-duplication, `skipQuiets`, and quiescence's SEE-qualified candidates.
- Six perft regression totals passed:
  - Start position depth 4: 197,281.
  - Kiwipete depth 3: 97,862.
  - En-passant endgame depth 4: 43,238.
  - Promotion/castling depth 3: 9,467.
  - Perft position 5 depth 3: 62,379.
  - Perft position 6 depth 3: 89,890.
- `verifyaccum`: passed against full accumulator refresh with the temporary zero-weight fixture.
- `verify960`: passed castling/FEN/overlap/undo and accumulator mechanics.
- ASan/UBSan: passed MovePicker checks on start position and an in-check position plus perft depth 3; no AddressSanitizer or UndefinedBehaviorSanitizer diagnostic.

### Test-fixture and limitation disclosure

The uploaded repository contains no official `calvin1024_8b.nnue`. For mechanics tests, a temporary zero-weight sidecar of the required minimum byte length was placed in `calvin/` and deleted after each run. It is not in the source tree or archives. These tests do not establish NNUE evaluation parity, search strength, benchmark performance or A16 results.

The generator now defers quiet generation until after good noisies and killers and implements Java-style filter categories/direct-check target semantics. It still uses native candidate loops, make/unmake legality validation and a Java-inspired ordering key instead of Java's optimized bitboard-mask/pin/check generator. The tests verify category/set correctness on the listed positions, not exact Java generation order or a Java runtime differential.

### Still not verified / not complete

- Direct bitboard-mask `MoveGenerator` algorithm and exact generated-order parity.
- Java-vs-C++ score-by-score MovePicker and search differential across a broad FEN corpus.
- Full branch-by-branch `Searcher` parity and `ParallelSearcher`/Lazy SMP scheduling/result behavior.
- `scoredata` 15-second worker timeout, progress and error propagation equivalence.
- Full Java Pretty terminal output, remaining SAN/PGN and all standalone utility coverage.
- Real NNUE output parity (official file absent).
- Android NDK r27c/API 24 build, AArch64 ELF/disassembly checks, DroidFish launch and Samsung Galaxy A16 runtime/performance testing.

**Stage 7 decision:** the former eager all-legal-list PVS picker is replaced by a stage-deferred, filter-aware native picker, and the host mechanics regression suite above passes. Calvin is still not a fully feature/algorithm/strength-validated port.

## Stage 8 verification addendum — 15 December 2026

- GCC C++17 `-O2 -Wall -Wextra -Wpedantic` host compile: passed without warnings.
- Six perft regressions: 197281, 97862, 43238, 9467, 62379 and 89890: passed.
- `verify-movepicker`: passed on start position, Kiwipete, in-check evasions, promotions and discovered-check classification.
- `verifyaccum` and `verify960`: passed using a temporary zero-weight network fixture.
- UCI version remains `Calvin 6.1.1`; 134 UCI options and 129 SPSA rows verified.
- `go perft` and DataDebugger checks passed.
- Stage 7 vs Stage 8 candidate/perft-divide comparison: 38 sampled legal positions passed.
- ASan/UBSan: passed startpos perft, Kiwipete perft, MovePicker and Chess960 smoke checks.

The official network is missing from the uploaded source. Evaluation-parity checks that require the official NNUE were not run. A zero-weight fixture was used only to allow mechanics tests to execute; it is not part of the deliverables. This verification does not establish exact Java MoveGenerator parity, search parity, Android build/runtime, A16 performance or playing strength.


## Stage 9 — Java magic attacks, checker/evasion masks and pin-ray generation

**Date:** 15 December 2026  
**Input:** uploaded Stage 8 complete-source archive.  
**Engine identity:** `Calvin 6.1.1` unchanged.

### Build and move-generation validation

- GCC C++17 warning-enabled host compile passed with `-O1 -DNDEBUG -pthread -Wall -Wextra -Wpedantic`.
- `verify-movegen` passed: 107,648 exhaustively enumerated rook/bishop blocker subsets returned the same attacks through Java's magic lookup indexing and the independent directional ray implementation.
- Start-position perft depth 4: **197,281**.
- Kiwipete depth 3: **97,862**.
- En-passant endgame depth 4: **43,238**.
- Promotion/castling position depth 3: **9,467**.
- Perft-suite position 5 depth 3: **62,379**.
- Perft-suite position 6 depth 3: **89,890**.
- `verify-movepicker` passed on start position, Kiwipete, in-check/evasion, promotion and discovered-check fixtures.
- Stage 8 reference vs Stage 9 native legal move sets matched at **800 randomized legal positions** (20 games, up to 40 plies each). Stage 8 is the previous make/unmake native generator; this does not substitute for a Java runtime comparison.
- 42 original Java test FENs from `PinCalculatorTest`, `CheckTest` and `PseudoLegalTest` produced matching Stage 8/Stage 9 legal move sets.
- `verify-movegen` additionally passed six pin-mask fixtures, slider and knight single-check masks/evasion masks, and double-check king-only generation.
- ASan/UBSan full mechanics suite passed with leak detection and halt-on-error enabled; it covered the six perft cases, UCI/options/SPSA, accumulator, Chess960, MovePicker fixtures, and magic/pin/check/evasion verification.

### Implementation and test qualifications

The C++ implementation now imports Java's rook/bishop magic multipliers and shifts, recreates the Java edge-excluding masks and table indexing, calculates checkers, single-check capture/push masks, pinned pieces and pin rays, and masks ordinary non-king moves before emission. En-passant remains make/unmake validated; king moves and castling receive direct attack/path checks. The board is still mailbox-backed, with side/type bitboards rebuilt from its 64 squares for each generation call. Exact Java generated-array ordering and all special edge semantics are not yet runtime-differentially proven.

A temporary all-zero network sidecar was used to execute the native host binary. It was not included in the source tree or archives and cannot establish NNUE output parity or playing strength. The official `calvin1024_8b.nnue` is still absent. Android NDK r27c/API24 compilation, AArch64 ELF/disassembly, DroidFish installation and Samsung Galaxy A16 runtime/performance were not tested.

**Stage 9 decision:** the move-generation algorithm has advanced substantially and the listed host mechanics tests passed. The full Calvin port remains incomplete because search/parallel-search parity, residual utilities, official-network parity and Android/device validation remain open.


## Stage 10 — Java ordered move-generation differential

**Date:** 15 December 2026  
**Baseline:** `Calvin-6.1.1-Stage9-Complete-Source.zip`  
**UCI identity:** `Calvin 6.1.1`

### Direct Java-vs-C++ move-list comparison

| Corpus group | Positions | Filters per position |
|---|---:|---:|
| Deterministic Java-generated randomized legal positions | 800 | 4 |
| Original Java pin/check/pseudo-legal tests and perft-suite FENs | 167 | 4 |
| Original Java Chess960 castling fixtures | 11 | 4 |
| **Total** | **978** | **4** |

- Java runtime output records: 3,912.
- C++ runtime output records: 3,912.
- Exact record mismatches: **0**.
- Individual emitted moves compared (including order and move flags): **54,405**.
- Mismatched move encodings/order positions: **0**.
- Filters: `ALL`, `NOISY`, `QUIET`, `CAPTURES_ONLY`.
- Chess960 fixtures ran with the original Java `UCI.Options.chess960` and native `UCI_CHESS960` enabled.

The executable test is `calvin/test-java-movegen.sh`. It compiles the unchanged Java production source into a temporary directory, compiles `JavaMovegenOracle.java`, compiles the C++ adapter against the actual `calvin.cpp`, and compares line-for-line output against `movegen-reference-corpus.txt`. No NNUE is required for this test.

### Stage 10 implementation changes

- Removed the post-generation stable sort and approximate ordering-key functions. The native generator now emits moves in Java's traversal sequence directly.
- Matched Java's pass ordering for king moves, pawn move classes, promotions, en-passant, knights, slider groups and castling wings.
- Matched Java's en-passant file-only state behavior when parsing FEN: the native internal target rank is derived from side-to-move, not copied from the FEN token.
- Removed obsolete unused native filtering helpers; retained the direct-check predicate used by MovePicker diagnostics.
- Preserved Java source files unchanged.

### Other regression/build checks

- GCC C++17 host executable compiled warning-clean with `-O1 -DNDEBUG -pthread -Wall -Wextra -Wpedantic`.
- `test-native.sh` passed six perft references: 197,281; 97,862; 43,238; 9,467; 62,379; 89,890.
- UCI identity remained `Calvin 6.1.1`; 134 UCI options and 129 SPSA entries passed.
- `go perft 2` returned 400 nodes; DataDebugger smoke test passed.
- `verifyaccum`, `verify960`, five `verify-movepicker` positions and the 107,648 magic blocker-subset check passed.
- ASan/UBSan build of the Java differential C++ adapter passed the full 978-position corpus with no sanitizer report.

### Qualification and remaining work

A temporary zero-weight sidecar file of 12,589,120 bytes was used only in the private test directory so that the native UCI executable could start. It was removed after testing and is not part of either archive. The Stage 10 Java move-generation differential itself does not require a network. The official `calvin1024_8b.nnue` is still absent, so real NNUE output parity and evaluation quality remain unverified.

The 978-position corpus is broad source-grounded coverage, not an exhaustive enumeration of all legal states. The native board remains mailbox-backed and rebuilds type/side bitboards at each generation call. This stage does not validate MovePicker score parity, search branches/node counts, Lazy SMP scheduling, training utility parity, SAN/PGN/Pretty completeness, Android NDK output, DroidFish runtime, Galaxy A16 performance or playing strength.

**Stage 10 decision:** the Java and C++ move generators produce identical ordered moves and flags for every record in the checked-in corpus. The full Calvin port remains incomplete.

## Stage 11 — Java Searcher differential

`./calvin/test-java-search.sh` builds the original Java production tree and a test-only Java search oracle, creates a temporary zero-weight network fixture under `mktemp`, and compiles a native diagnostic build with per-root-move node reporting. The fixture is deleted automatically on exit and is not part of the source tree or packages.

Passed on 15 December 2026:

- Start position: six iteration records, 20 root moves, best move `a2a3`.
- Kiwipete: six iteration records, 48 root moves, best move `e2a6`.
- En-passant endgame: six iteration records, 14 root moves, best move `b4f4`.
- Promotion/castling: six iteration records, 6 root moves, best move `g1h1`.
- Middlegame: six iteration records, 46 root moves, best move `g5f6`.
- In-check: six iteration records, 4 root moves, best move `e8d7`.
- Mate-tactic: six iteration records, 7 root moves, best move `g1f1`.
- Open-rook castling: six iteration records, 26 root moves, best move `a1a8`.

Totals: **48/48** per-iteration records (depth, score and nodes) matched; **171/171** root-move node counts matched; **8/8** final best moves matched.

The synthetic zero-weight fixture results in zero-centipawn evaluation. This is controlled search-mechanics verification only. It does not validate real NNUE evaluation, evaluation-dependent pruning/history behavior over realistic scores, all possible search branches, multi-thread Lazy SMP parity or playing strength.

The Stage 11 host regression rerun also passed the six perft references, UCI identity/options/SPSA, go-perft, DataDebugger, accumulator checks, Chess960 checks, five MovePicker fixtures, exhaustive 107,648-subset magic-table verification and the Stage 10 Java move-generation differential (978 positions, 3,912 filter records, 54,405 moves). ASan/UBSan passed native MovePicker and perft smoke tests.

Official `calvin1024_8b.nnue` was not present in the Stage 10 upload. The all-zero fixture was created only by the test script in a temporary directory; no network file is included in the release packages. Android NDK/device runtime verification was not performed.


Stage 12 — Lazy SMP aggregation, lifecycle and non-zero evaluation diagnostics — 15 December 2026

- Added exact Java-compatible `Score.isDefined()` / `Score.isMate()` semantics, including the undefined `Score.MIN` sentinel and inclusive mate threshold. Applied the same definition to TT mate-score normalization and native mate-dependent search guards.
- Fixed result depth when iterative search exits immediately after a completed mating iteration; Java and C++ now report the same completed depth on the forced-mate fixture.
- Added native parallel result selection matching Java's deepest-result / later-worker-on-tie rule and total-node aggregation. Java and C++ independently passed the invariant checks at Threads=2 and Threads=4 on start position and Kiwipete.
- Native four-thread stop/restart test passed: `go infinite`, `stop`, bestmove, then a fresh search and second bestmove. The same search/stop/restart smoke sequence passed in an ASan/UBSan build without sanitizer diagnostics.
- The forced-mate Java/C++ fixture matched score, best move, node count and completed depth.
- Added a temporary deterministic non-zero synthetic NNUE. Full-refresh Java/C++ evaluation matched on four positions (start=36, Kiwipete=34, en-passant endgame=45, middlegame=36). Java incremental-vs-fresh and native update/full-refresh checks matched on 48 Kiwipete child positions; native `verifyaccum` passed.
- **Known failure, not a pass:** evaluation-dependent single-thread search differs on all four non-zero diagnostic positions. Start position, Java versus C++ by depth 1–6: `(-23,20), (29,60), (-16,121), (-17,394), (6,957), (1,3306)` versus `(-23,20), (29,60), (-16,121), (-14,416), (25,962), (3,4937)`. Kiwipete, en-passant endgame and middlegame also show score/node differences by later iterations. The harness prints these as `KNOWN SEARCH DIVERGENCE`, and exits successfully only because this known mismatch is explicitly recorded rather than treated as a passing assertion.
- `test-java-parallel.sh` passed the parallel selection/aggregation, forced-mate, synthetic evaluation and incremental accumulator checks; it also confirms the unresolved evaluation-dependent search mismatches and verifies native stop/restart.
- `test-native.sh` passed all six perft totals; UCI 6.1.1 identity; 134 options; 129 SPSA parameters; go-perft; DataDebugger flush/filter; accumulator and Chess960 checks; five MovePicker fixtures; 107,648 magic blocker subsets; exact 978-position / four-filter Java movegen differential; and the eight-position zero-network Java search mechanics differential (48 depth records and 171 root-move node counts).
- Final warning-clean GCC C++17 host build passed. ASan/UBSan four-thread search, stop and restart completed without reported memory or undefined-behavior errors.
- Compared 62 production Java files, 26 test Java files, `pom.xml` and `LICENSE` against the Stage 11 archive: all 90 checked files are byte-identical. All Stage 12 harness additions remain flat inside `calvin/`.
- Official `calvin1024_8b.nnue` is absent. The non-zero synthetic and zero-weight sidecars were created only in temporary test directories and are excluded from source archives. No official-network parity, full search equivalence, playing-strength result, Android NDK build, AArch64 disassembly, DroidFish runtime or Galaxy A16 test is claimed.

**Stage 12 result:** parallel reduction/lifecycle mechanics and the listed host regressions passed. Evaluation-dependent search parity is still demonstrably incomplete; Stage 12 is not a full-port completion milestone.


## Stage 13 — Search-history and SEE parity checks

Passed on 15 December 2026:

- `bash calvin/test-java-see.sh`: Java and native SEE integer scores matched for **25,744 legal moves across 967 standard-chess positions**. The Java oracle derives the exact integer score from `SEE.see(...)` by binary-searching the threshold accepted by Java; the native side checks the corresponding `see_ge(...)` predicate.
- `bash calvin/test-java-movegen.sh`: exact ordered move records and move flags matched for 978 positions × 4 filters (3,912 records; 54,405 moves).
- `bash calvin/test-java-search.sh`: eight zero-network search-mechanics fixtures passed all 48 per-iteration depth/score/node records and all 171 root-move node counts.
- `bash calvin/test-java-parallel.sh`: synthetic non-zero full-refresh evaluation matched on four positions; incremental/full-refresh evaluation matched on 48 Kiwipete child positions; Java and native Lazy SMP reduction invariants passed at Threads=2 and Threads=4 on start position and Kiwipete; forced-mate result depth/score/bestmove/nodes matched; native Threads=4 stop/restart passed.
- Native perft, UCI/options, MovePicker, magic-table, Chess960 and accumulator coverage remains as recorded in the earlier verification sections.

### Stage 13 search changes

- Fail-low update now mirrors Java's quiet-history-only update for the previous mover, with previous mover colour and piece type taken from the stack. It no longer updates continuation history or the killer list on this path.
- LMR full-depth re-search continuation history now uses the post-move side-to-move, as Java does while the move is applied.
- Dynamic-policy eligibility now uses the stored `MovePicker` quiet classification (`ScoredMove.isQuiet`) rather than guessing from capture and promotion state.

### Known non-zero search differences — not passing parity

The synthetic non-zero network produces matching static evaluation and the tested incremental accumulator outputs, but search still differs. Current Stage 13 `test-java-parallel.sh` output on the four diagnostic FENs:

| Position | Java depth 1–6 (score cp / nodes) | Native depth 1–6 (score cp / nodes) |
|---|---|---|
| Start | (-23,20), (29,60), (-16,121), (-17,394), (6,957), (1,3306) | (-23,20), (29,60), (-16,121), (-17,394), (7,961), (10,2091) |
| Kiwipete | (-7,72), (-6,171), (42,507), (29,769), (27,3424), (27,6335) plus Java's final depth-6 line (18,14013) | (-7,72), (-6,174), (42,512), (29,774), (19,3521), (9,8520) |
| En-passant endgame | (33,17), (36,72), (27,286), (35,754), (18,1466), (19,3322) | (33,17), (36,72), (25,230), (29,686), (19,1381), (19,2783) |
| Middlegame | (26,74), (-19,331), (-13,546), (19,1091), (10,2890), (4,8262) | (26,74), (-19,331), (-9,546), (19,1064), (17,2598), (6,13989) |

This mismatch is deliberately printed as `KNOWN SEARCH DIVERGENCE`, and the script does not mislabel the four positions as passing. Exact root-cause analysis and correction remain Stage 14 work. The synthetic network is test data, not Calvin's official NNUE, and cannot establish playing strength.

The SEE differential remains independently runnable with `test-java-see.sh`; the broader parallel/evaluation diagnostics remain independently runnable with `test-java-parallel.sh`. The official `calvin1024_8b.nnue` remains absent from the archive. Android NDK r27c/API 24 compilation, AArch64 instruction verification, DroidFish installation/runtime, Galaxy A16 performance and playing-strength comparison have not been performed.


## Stage 14 — Zobrist and correction-key differential — 15 December 2026

Passed:

- `bash calvin/test-java-hash.sh`: Java and C++ matched exactly for six FENs, for each of the full position key, pawn key, White non-pawn key and Black non-pawn key. The fixtures cover the start position, Kiwipete, en-passant endgame, middlegame, castling-rights state and an en-passant target. There were 24 exact 64-bit key comparisons and zero mismatches.
- `bash calvin/test-native.sh <stage14-host-binary>`: all six perft totals passed (197,281; 97,862; 43,238; 9,467; 62,379; 89,890); UCI identity `Calvin 6.1.1`; 134 options; 129 SPSA parameters; go-perft; data-debugger filtering/flush; accumulator and Chess960 checks; five MovePicker fixtures; 107,648 magic-table blocker subsets; exact Java move generation for 978 positions × four filters (3,912 records / 54,405 moves); and eight zero-network search-mechanics fixtures (48 per-depth results / 171 root-move node counts).
- `bash calvin/test-java-parallel.sh`: synthetic non-zero full-refresh evaluation matched Java on four positions (start=36, Kiwipete=34, en-passant endgame=45, middlegame=36); non-zero incremental/full-refresh outputs matched on 48 Kiwipete child positions; Java and native Lazy SMP aggregation invariants passed for Threads=2 and Threads=4 on start and Kiwipete; forced-mate result depth/score/bestmove/nodes matched; native four-thread stop/restart passed.
- Current non-zero search diagnostic (synthetic network; score cp / nodes):

| Position | Java depth 1–6 | Native depth 1–6 |
|---|---|---|
| Start | (-23,20), (29,60), (-16,121), (-17,394), (6,957), (1,3306) | (-23,20), (29,60), (-16,121), (-17,394), (6,957), (1,3326) |
| Kiwipete | (-7,72), (-6,171), (42,507), (29,769), (27,3424), (27,6335), plus Java's aspiration retry line (18,14013) | (-7,72), (-6,171), (42,507), (29,769), (27,3485), (13,13713) |
| En-passant endgame | (33,17), (36,72), (27,286), (35,754), (18,1466), (19,3322) | (33,17), (36,72), (27,296), (17,901), (19,1611), (19,8177) |
| Middlegame | (26,74), (-19,331), (-13,546), (19,1091), (10,2890), (4,8262) | (26,74), (-19,331), (-13,546), (19,1088), (10,2868), (3,8339) |

**Known failure, not parity:** the synthetic non-zero evaluation-dependent search diagnostic still diverges on 4/4 positions. Start matches score and node count through depth 5, but depth-6 nodes differ. Kiwipete matches through depth 4 but differs by depth 5; en-passant and middlegame diverge by later iterations. The script prints all four as `KNOWN SEARCH DIVERGENCE` and exits successfully only because the residual mismatch is deliberately diagnostic rather than silently accepted.

- Fresh ASan/UBSan build: start-position perft depth 3 = 8,902 nodes; `verify960` and `verifyaccum` passed, with leak detection enabled and no sanitizer diagnostics.
- A byte comparison against the Stage 13 input archive confirmed no original Java production/test file, `pom.xml` or `LICENSE` was changed. The new Java hash oracle is a test driver inside `calvin/`, not a modification to the Java project.

Not performed / not established: official-network `calvin1024_8b.nnue` parity (network absent), complete Searcher or Lazy SMP equivalence, 129-tunable paired perturbation coverage, all residual utilities, Android NDK r27c/API 24 build, AArch64 feature/disassembly inspection, DroidFish runtime, Galaxy A16 performance and playing-strength comparison. The synthetic fixture is test data only and is not included in the source archive.

**Stage 14 result:** hash/key parity improved and is directly verified; evaluation-dependent search remains incomplete. Calvin is not a final full port.


## Stage 15 — null-move clock and first-divergence correction — 15 December 2026

### Root-cause trace

A qsearch trace of the deterministic non-zero synthetic-network start-position search isolated a null-move leaf at key `ef6267257c716f4f`, ply 3, with the move-stack prefix `c2c3`, `b8a6`, followed by a null move. Java's `Board.makeNullMove()` resets the half-move clock to zero; native `Board::do_null()` previously retained it. The half-move clock is not hashed, but NNUE evaluation applies 50-move scaling, so identical Zobrist keys could produce different leaf evaluations. Before the fix: Java raw evaluation 12 cp, native 11 cp; both correction values were -6. After the fix, both runtimes use halfmove 0 and report raw 12 cp / stand-pat 6 cp on that path.

Native null moves now save the original board metadata in `Undo`, clear en-passant, reset `halfmove` to zero, flip side-to-move and refresh the position key. Undo restores the exact previous state.

### New null-move regression

- `JavaNullMoveParityDriver.java` emits the Java runtime's initial, null-move and unmade FEN states.
- Native `verifynull` checks the same side/en-passant/halfmove/fullmove semantics and exact undo restoration.
- `test-java-parallel.sh` now runs both checks before its synthetic evaluation/search checks.
- `test-native.sh` now includes `verifynull` as a required native check.

### Test runs

- `test-java-parallel.sh`: null semantics PASS; 4-position synthetic full-refresh parity PASS; 48 child incremental/full-refresh comparisons PASS; `verifyaccum` PASS; Java/native Lazy SMP reduction invariants PASS at Threads=2/4; forced-mate result PASS; native four-thread stop/restart PASS.
- Non-zero single-thread search still differs: start Java depth-6 reports score 1 / 3,306 nodes; C++ score 1 / 3,326 nodes. Kiwipete, en-passant endgame and middlegame remain divergent. These are marked as known failures in the test log, not passes.
- A normalized start-position qsearch-trace prefix of 1,406 records now matches after the null-clock fix; the next qsearch event is reached from a different key/window, showing that further parent-search parity work is necessary.
- `test-java-hash.sh`: six fixtures, full/pawn/White non-pawn/Black non-pawn 64-bit keys, PASS.
- `test-java-movegen.sh`: 978 positions × four filters, 3,912 records / 54,405 ordered moves, PASS.
- `test-java-see.sh`: 25,744 legal moves across 967 positions, exact SEE values, PASS.
- Native host regression portion: six perft references; Calvin 6.1.1 identity; 134 options; 129 SPSA parameters; go-perft; DataDebugger; accumulator; null-move; Chess960; five MovePicker fixtures; 107,648 magic blocker subsets, all PASS.
- ASan/UBSan: start-position perft depth 3 (8,902 nodes), `verifynull` and `verifyaccum`, PASS without sanitizer diagnostics.
- `test-java-search.sh` was included in a combined run but exceeded the 300-second execution limit before completing. No new Stage 15 pass is claimed for that script.
- Stage 14 source comparison: 62 original production Java files, 26 Java test files, `pom.xml` and `LICENSE` all byte-identical (90/90).

The official NNUE remains absent. The synthetic non-zero network is test-only and excluded from the release archives. No Android NDK build, AArch64 inspection, DroidFish/A16 runtime or playing-strength comparison was performed.

**Stage 15 status:** null-move state and the associated qsearch leaf evaluation mismatch are corrected. Full evaluation-dependent `Searcher` parity and all other previously recorded port gaps remain open.


## Stage 15 continuation — effective-draw and non-zero search retest — 15 December 2026

### Draw-rule correction

The first-prior-occurrence rule in Java `Score.isDoubleRepetition()` is an effective search draw (not strict threefold). Native `Board::drawn()` previously waited for a second prior match. It now returns true on the first prior matching same-side key within the reversible half-move window. This corrected an en-passant search leaf that Java returned as 0 while native previously continued to evaluate.

- `JavaRepetitionParityDriver.java`: PASS. Initial position not drawn; after `e1f1 e8f8 f1e1 f8e8`, the returned position is drawn; after four undos it is not drawn. A rook remains on board to exclude insufficient-material as the reason.
- Native `verifydraw`: PASS. It confirms exactly one prior same-side key match, draw detection and exact history/state restoration after undo.

### Latest host verification

- `bash calvin/test-java-parallel.sh`: PASS for Java/native null-move semantics and single-repetition effective-draw semantics; synthetic non-zero full-refresh evaluation on four positions (start=36, Kiwipete=34, en-passant=45, middlegame=36); incremental/full-refresh parity on 48 Kiwipete child positions; native accumulator refresh/update; Java and C++ Lazy SMP reduction invariants at Threads=2/4 on start and Kiwipete; forced-mate score/bestmove/nodes/depth; and native four-thread stop/restart.
- Final completed-iteration synthetic search **scores** match at every reported depth for all seven diagnostics. Exact node-count comparison: start and middlegame match; Kiwipete final depth-6 score +18 cp with Java 14,013 nodes vs native 14,619; en-passant final depth-6 score +19 cp with Java 3,322 nodes vs native 3,550. The test harness normalizes Java's extra failed aspiration-attempt info line to the final record for that depth; it still reports the two node-count differences as `KNOWN SEARCH NODE-COUNT DIVERGENCE`. Search path/node parity is not complete.
- `bash calvin/test-java-hash.sh`: six fixtures / 24 64-bit key comparisons passed.
- `bash calvin/test-java-movegen.sh`: 978 positions × four filters = 3,912 identical result records / 54,405 ordered moves passed.
- `bash calvin/test-java-see.sh`: 25,744 legal move SEE values across 967 positions passed.
- `bash calvin/test-native.sh` using a temporary synthetic NNUE sidecar passed six perft references (197,281; 97,862; 43,238; 9,467; 62,379; 89,890), UCI identity/version, 134 options, 129 SPSA tunables, go-perft, DataDebugger, accumulator, null-move, single-repetition draw, Chess960, five MovePicker fixtures, 107,648 magic-table blocker subsets and the Java ordered-move differential. It timed out at 300 seconds while the final `test-java-search.sh` subtest was running; that subtest is not claimed as freshly passed.
- Fresh ASan/UBSan build: start-position perft depth 3 (8,902 nodes), `verifynull`, `verifydraw`, `verifyaccum` and `verify960` all passed without sanitizer diagnostics.
- Byte comparison to the uploaded Stage 15 complete-source baseline: all 62 production Java files, 26 Java test files, `pom.xml` and `LICENSE` remain byte-identical (90 source/build/license entries unchanged). All original project files under `src/` are unchanged.

### Remaining status

This continuation corrects the effective repetition rule but does not complete exact search parity. Kiwipete and en-passant retain the final-depth node-count differences above. The official `calvin1024_8b.nnue` remains absent; synthetic evaluation results are mechanics tests only. Full search/Lazy SMP parity, 129-tunable perturbation parity, remaining scoredata/Pretty/SAN/PGN utilities, official NNUE evaluation, Android NDK r27c/API24/AArch64 verification, DroidFish runtime on the Galaxy A16 and playing-strength comparisons remain outstanding. No final full-port or strength-equivalence claim is made.


## Stage 15 continuation — LMR/PVS adjusted-depth correction — 15 December 2026

> **Current Stage 15 status:** this section supersedes the earlier four-position node-count mismatch report above. The PVS adjusted-depth correction now yields exact final completed records on the seven-position synthetic non-zero search corpus listed below. The complete multithreaded `test-java-parallel.sh` suite has not yet completed after this correction.

### Change under test

Java mutates its per-move `newDepth` after calculating LMR deeper/shallower re-search adjustments and reuses that value in the later full-window PV search. Native C++ previously passed the adjusted depth only to the null-window re-search, then called the PV search with the original `childDepth`. The native implementation now keeps `adjustedChildDepth` mutable and passes it to both re-searches. The capture-array overflow branch was also made source-equivalent to Java's `else if` fallthrough.

### Exact synthetic non-zero search differential

`bash calvin/test-java-nonzero-search.sh` — **PASS**. The script generated a deterministic non-zero test network in a temporary directory (not the official Calvin network), compiled the unchanged Java source and native C++ engine, and compared final completed search records for depths 1–6, root-move node totals and best moves:

| Position | Java/C++ final scores and nodes at depths 1–6 | Root-move nodes | Best move |
|---|---|---:|---|
| Start | `-23/20, 29/60, -16/121, -17/394, 6/957, 1/3306` — exact | 20/20 exact | `a2a3` |
| Kiwipete | `-7/72, -6/171, 42/507, 29/769, 27/3424, 18/14013` — exact final records | 48/48 exact | `e1g1` |
| En-passant endgame | `33/17, 36/72, 27/286, 35/754, 18/1466, 19/3322` — exact | 14/14 exact | `a5a6` |
| Middlegame | `26/74, -19/331, -13/546, 19/1091, 10/2890, 4/8262` — exact | 46/46 exact | `c3d5` |
| Promotion and castling | `25/56, -37/586, -31/989, -17/2403, -5/5172, -6/19060` — exact | 6/6 exact | `b4c5` |
| In-check | `-33/69, 0/262, 0/350, 0/831, -22/1848, -28/3576` — exact | 4/4 exact | `e8d8` |
| Open-rook castling | `47/43, 42/180, 37/608, 21/1317, 19/2458, 38/5917` — exact | 26/26 exact | `h1h8` |

The Java Kiwipete oracle prints a failed aspiration retry at depth 6 (`27 cp / 6,335 nodes`) before the completed depth-6 result (`18 cp / 14,013 nodes`). The test intentionally compares the final completed record for each depth, as the native UCI output reports the completed iteration.

### Other fresh checks

- `bash calvin/test-java-search.sh`: PASS — eight zero-network positions, six completed depths each, 48 records and all root-move node counts exact.
- `bash calvin/test-java-hash.sh`: PASS — six fixtures, 24 64-bit hash comparisons.
- `bash calvin/test-java-movegen.sh`: PASS — 978 positions × four filters, 3,912 records and 54,405 ordered moves.
- `bash calvin/test-java-see.sh`: PASS — 25,744 legal move SEE values / 967 positions.
- `bash calvin/test-native.sh` with a temporary deterministic non-zero synthetic NNUE sidecar: PASS — six perft references; UCI 6.1.1 identity/version; 134 UCI options; 129 tunables; go-perft; DataDebugger; accumulator, null, draw and Chess960 checks; five MovePicker fixtures; 107,648 magic-table subsets; Java move-generation and zero-network search mechanics differential.
- ASan/UBSan: PASS — start-position perft depth 3 (8,902 nodes), `verifynull`, `verifydraw`, `verify960` and `verifyaccum`; no sanitizer diagnostics.
- `bash calvin/test-java-parallel.sh` was attempted after the PVS adjustment but exceeded the 300-second execution limit. Do not interpret this as a pass; complete Lazy SMP shared-TT/lifecycle verification remains outstanding.

### Limits

The seven-position synthetic non-zero search corpus now matches exact final per-depth scores, node totals, root-move node totals and best moves. That is strong evidence that the identified LMR/PVS depth bug and the prior two node-count differences are corrected, but it is not universal search parity. The official `calvin1024_8b.nnue` remains absent, so no official-network evaluation/incremental parity or playing-strength claim is made. Android NDK r27c/API 24, AArch64, DroidFish and Galaxy A16 tests remain unperformed.


## Stage 16 — Lazy SMP lifecycle and shared-TT clear correction

**Date:** 15 December 2026  
**Baseline:** `Calvin-6.1.1-Stage15-SearchParity-Complete-Source.zip`  
**Identity:** Calvin 6.1.1

### Implementation

- Fixed native `ucinewgame`: the command now stops the active search, clears pondering, restores start position, clears the shared four-way TT and clears every worker's private search/evaluation histories. This matches Java `Engine.newGame()` → `ParallelSearcher.clearHistory()` behavior.
- Fixed native `bench`: before every FEN, it now clears the shared TT and every worker history, matching Java `Bench.run()` calling `search.clearHistory()` for each test position. After the single-thread search returns, it advances the TT generation once, matching `ParallelSearcher.search()` calling `tt.birthday()`.
- Added `verify-newgame`, which stores and probes a marker TT entry, executes the exact reset routine used by `ucinewgame`, and verifies that the entry no longer probes and the board is the standard start position.
- Added the new-game reset diagnostic to both `test-java-parallel.sh` and `test-native.sh`.

### Test results

| Test | Result |
|---|---|
| `test-java-parallel.sh` | PASS; full script exit 0 |
| Java/C++ TT clear and new-game state | PASS; marker TT entry removed, board reset |
| Java/C++ Lazy SMP result reduction | PASS; Threads=2/4, start position and Kiwipete |
| Aggregate worker node accounting | PASS on the same 2/4-thread corpus |
| Forced-mate result handling | PASS |
| Threads=4 stop → bestmove → fresh search → bestmove | PASS |
| Non-zero synthetic single-thread search | PASS; 7 positions × 6 final depth records, 164 root-move node records |
| Zero-network search mechanics | PASS; 8 positions / 48 depth records |
| Zobrist keys | PASS; 6 fixtures / 24 key comparisons |
| Ordered move generation | PASS; 978 positions / 3,912 filters / 54,405 moves |
| SEE | PASS; 25,744 moves across 967 positions |
| Native perft | PASS; six reference totals |
| UCI identity/options/tunables | PASS; Calvin 6.1.1, 134 options, 129 tunables |
| MovePicker / magic tables / Chess960 / accumulator / null / repetition | PASS; all recorded fixtures |
| ASan/UBSan multi-thread smoke | PASS; new-game reset plus four-thread depth-6 search, no diagnostics |
| Warning-clean host compilation | PASS; C++17 / `-Wall -Wextra -Wpedantic` |

`test-native.sh` executed all native checks and the Java move-generation comparison, then the container's 20-second command cap interrupted the wrapper during its final Java search subtest. The same `test-java-search.sh` was run separately to completion and passed. The parallel, non-zero, hash, move-generation, SEE and zero-network search scripts were also run independently to completion.

### Qualification

The Java and C++ parallel tests check each runtime's deepest-worker selection, later-worker tie behavior, aggregate node count and bestmove consistency, as well as C++ stop/restart behavior. They do not establish deterministic equality of concurrent worker scheduling or shared-TT access interleavings. The test network is synthetic and temporary, not the official `calvin1024_8b.nnue`. No official-network, playing-strength, Android or device result is claimed.

**Stage 16 conclusion:** the native new-game/Bench shared-TT lifecycle discrepancy is fixed and regression-tested. Bounded SMP lifecycle and search checks pass; universal full-search/parallel parity remains open.


## Stage 17 — exposed tunable parity and boundary verification — 16 December 2026

### Fresh Stage 17 regression suite

- `bash calvin/test-native.sh <host-binary>`: **PASS**; six perft references, 133 UCI options, 128 SPSA tunables, go-perft, DataDebugger, accumulator, new-game TT reset, null-move, repetition, Chess960, MovePicker, 107,648 magic subsets, 978-position ordered movegen differential and eight-position zero-network search mechanics differential.
- `bash calvin/test-java-parallel.sh`: **PASS**; synthetic static and incremental evaluation, Java/C++ Threads=2/4 selection and node aggregation on start/Kiwipete, forced-mate, four-position evaluation-dependent search and Threads=4 stop/restart.
- `bash calvin/test-java-nonzero-search.sh`: **PASS**; seven synthetic-network FENs × six completed depths, 164 root-move node counts and best-move selection all matched.
- `bash calvin/test-java-tunables.sh`: **PASS**; exact 128-entry config/SPSA surface, 256 min/max updates, six SEE values, all 126,990 LMR cells, out-of-range warning-and-assignment and `-1` missing-value handling.
- `bash calvin/test-java-tunable-search.sh`: **PASS**; 128 one-at-a-time tunable perturbations all matched Java at Kiwipete completed depth 6.

### Java source inventory

A fresh source-level audit compared `EngineConfig` field declarations with `EngineConfig.getTunables()`. The original Java class declares 129 `Tunable` fields, but only 128 are exposed by `getTunables()`. `AspBetaWideningFactor` (default 135, min 110, max 200, step 10) is declared and used internally but omitted from the exposed set. Native UCI and SPSA reporting now match the actual Java API: 128 tunable options plus five built-in UCI options = 133 total options. The hidden aspiration parameter continues to use its Java default of 135. This supersedes earlier Stage 16 documentation that counted all 129 declarations as exposed tunables.

### `test-java-tunables.sh` — PASS

- All 128 Java-exposed tunable names, defaults, min/max/step values, native UCI option rows and SPSA output rows matched exactly.
- Applied the minimum and maximum to every exposed parameter in Java and native C++: 128 minimum updates + 128 maximum updates = 256 boundary updates; resulting native tunable state, SEE values and LMR-derived state matched Java.
- Six derived SEE piece-value entries matched.
- The complete Java/native LMR tables matched at all 126,990 valid cells: quiet and capture groups, depths 1–255 and move counts 1–249.
- Out-of-range `LmrBase=49` and `LmrBase=101` cases matched Java's warning-but-still-assign behavior.
- `DynamicPolicyMin=-1` matched Java's missing-required-value sentinel behavior and left the setting unchanged.
- Final script output: `PASS: Stage 17 Java/native tunable parity suite (128 exposed definitions, 256 boundary updates, derived tables)`.

### One-at-a-time search stress — PASS

- `bash calvin/test-java-tunable-search.sh`: **PASS**; all 128 Java-exposed tunables were perturbed independently to the boundary opposite their default, then Java/native Kiwipete searches were compared at completed depth 6.
- All 128 final completed search records matched exactly for depth, score, node count and best move.
- The Java driver sets `SearchLimits.maxDepth` to target depth + 1 and reports `SearchResult.depth() - 1`. This is intentional: Java increments `ThreadData.depth` after a completed iteration and the limit check observes that next-iteration counter. The native UCI side likewise requests `go depth 7` to complete depths 1–6.
- This is one position (Kiwipete), one chosen boundary per parameter and a deterministic synthetic network. It is not exhaustive multi-position search/tunable-interaction parity, official-network validation or playing-strength verification.

### Limitations and remaining work

- Testing both endpoints for all 128 exposed values and one-at-a-time search perturbations does not exhaust every intermediate step, every position or all 128-way interactions. The search stress test covers one Kiwipete position; broaden the corpus and perturbation combinations.
- `scoredata` timeout/error/progress and resume behavior, full Java Pretty ANSI output, remaining SAN/PGN utilities and other standalone utility parity are unfinished.
- Official `calvin1024_8b.nnue` was not present; test network files are generated temporarily and removed. No official-network evaluation, incremental evaluation, or playing-strength equivalence is claimed.
- Android NDK r27c/API 24, Android AArch64/NEON/DotProd disassembly, DroidFish integration/runtime, and Samsung Galaxy A16 tests have not been run.

**Stage 17 conclusion:** exact parity is established for the 128-entry exposed tunable metadata, tested setter semantics, 256 min/max updates, six SEE values, all 126,990 valid LMR cells and 128 one-at-a-time Kiwipete depth-6 search perturbations. This is bounded test-corpus evidence, not exhaustive tunable interaction coverage or official-network strength parity. Calvin is still not a completed full port.


## Stage 19 — PGN export and history lifecycle — 16 December 2026

| Check | Result |
|---|---|
| Warning-clean C++17 host compile (`-Wall -Wextra -Wpedantic`) | PASS |
| Java Board/SAN PGN oracle | PASS — six exact PGN strings |
| Fixtures | PASS — 8-ply opening after perft/search, both castling sides, en passant, promotion, empty start position, black-to-move FEN starting at fullmove 42 |
| SAN differential rerun | PASS — 138 legal moves / seven fixtures |
| `test-native.sh` with temporary zero-weight sidecar | PASS — six perft totals, UCI/options, diagnostics, movegen and zero-network search mechanics |
| `test-java-tunables.sh` | PASS — 128 definitions, 256 boundary updates, derived SEE/LMR tables and setter semantics |
| `test-java-parallel.sh` | PASS — null/repetition, synthetic evaluation, Threads=2/4 selection and aggregation, forced mate, stop/restart |
| `test-java-tunable-search.sh` Stage 19 rerun | INCOMPLETE — stopped at 80/128 cases after 240 seconds; prior Stage 17 completed pass remains separately documented |

The PGN oracle uses unchanged Java `Board`, `MoveGenerator` and `SAN` classes. It does not call `PGN.toPGN()` because the inspected source reverses the full-capacity move array, including unused null entries, and does not represent a valid chronological export for ordinary games. The native implementation produces the intended chronological format and adds `SetUp`/`FEN` tags for non-standard starting positions. No official NNUE, Android/device or playing-strength result is claimed.


## Stage 21 — TrainingDataScorer timeout/error/progress verification — 17 December 2026

| Check | Result |
|---|---|
| Warning-clean C++17 host build | PASS — `-Wall -Wextra -Wpedantic` |
| `test-scoredata.sh` Pretty full-batch run | PASS — one scored start-position row, 9,999 exclusions, Pretty start summary and progress/ETA output |
| `test-scoredata.sh` partition failure | PASS — future exception wrapped with partition/batch context; no partial batch written |
| `test-scoredata.sh` timeout cancellation | PASS — test-only immediate timeout branch cancelled and joined workers; no partial batch written |
| `test-native.sh` with temporary zero-weight NNUE sidecar | PASS — six perft, identity/options, native diagnostics, Java movegen and bounded zero-network search differential |
| `test-java-pretty.sh` | PASS — Pretty Java/native output fixtures and live UCI rendering |
| `test-java-pgn.sh` | PASS — six exact fixtures |
| `test-java-san.sh` | PASS — 138 legal moves / seven fixtures |
| `test-java-parallel.sh` | INCOMPLETE — exceeded the 300-second execution limit; not counted as a pass |

The scoredata full-batch test used the temporary zero-weight network only to initialize the engine and exercise mechanics; it does not establish official evaluation or strength parity. The timeout test compiles a separate test binary with a negative timeout to guarantee entry into the timeout branch. Production uses the default 15-second timeout; an actual 15-second overrun has not been triggered. Resume-offset and long-duration Java/native ETA differential testing remain outstanding. Peak RSS was approximately 1.38 GB for 20 workers with 64 MB hash tables each. Original Java source, Maven build files and license remain unchanged.

## Stage 22 — Java Bench timing/NPS verification — 17 December 2026

| Check | Result |
|---|---|
| `test-java-bench.sh` | PASS — exact 50-FEN order and source-contract checks |
| Depth / thread / history behavior | PASS — depth 10, one thread, per-FEN history clear verified against Java source |
| Startup warm-up policy | PASS — two discarded passes followed by reported third pass |
| Timing window | PASS — native accumulation now measures only each search call, like Java |
| Aggregate NPS integer order | PASS — `(nodes / time) * 1000`, matching Java |
| Warning-clean C++17 build | PASS — `-Wall -Wextra -Wpedantic` |
| Real depth-10 benchmark run | NOT RUN — official NNUE absent; synthetic-network NPS would not be meaningful |

No benchmark speed, evaluation parity or playing-strength conclusion is drawn from the source/static test.


## Stage 23 — DataDebugger source parity — 17 December 2026

- Input: Stage 22 complete-source archive. Original Java source files were retained unchanged.
- `test-java-data-debugger.sh`: **PASS**. The test compiled a warning-clean C++17 executable and validated Java-compatible `String.split("\\|")` trailing-empty handling, first-three-field parsing, strict signed 32-bit integer parsing, score/result filters, the `Integer.MIN_VALUE` absolute-value edge case, append mode, complete 10,000-row writes, dropped final partial batch and malformed-input failures.
- `test-java-bench.sh`: **PASS**; includes the Stage 22 exact 50-FEN corpus and timing/NPS source-contract checks.
- `test-scoredata.sh`: **PASS**; full-batch/Pretty progress, partition exception propagation and accelerated test-only timeout cancellation.
- `test-java-movegen.sh`: **PASS**; 978 positions, 3,912 filter result records and 54,405 emitted moves matched.
- `test-java-see.sh`: **PASS**; 25,744 legal moves across 967 positions matched.
- `test-java-search.sh`: **PASS**; 8 positions, 48 iterative-depth records and root-move node counts matched with the documented zero-weight mechanics fixture. This is not NNUE evaluation or strength parity.
- `test-java-san.sh`: **PASS**; 138 legal moves across 7 fixtures matched.
- `test-java-pgn.sh`: **PASS**; all 6 PGN fixtures matched.
- `test-java-pretty.sh` and `test-java-parallel.sh` were not rerun in this stage. The earlier parallel-suite run exceeded the 300-second execution limit.
- Official NNUE was absent; no real-network evaluation, performance, strength, Android NDK, AArch64 or Galaxy A16 result is claimed.

**Stage 23 result:** DataDebugger source-compatibility correction and documented host regression passed. Calvin is not yet a fully verified port.


## Stage 24 — FEN parser parity — 17 December 2026

| Check | Result |
|---|---|
| `test-java-fen.sh` | PASS — 162 fixtures; 135 accepted and 27 rejected identically; includes all 126 perft-suite FENs |
| Warning-clean production C++17 build | PASS — `-Wall -Wextra -Wpedantic` |
| ASan/UBSan FEN parser adapter | PASS — 162 fixtures, no diagnostics |
| `test-java-movegen.sh` | PASS — 978 positions × 4 filters; 54,405 moves |
| `test-java-hash.sh` | PASS — six root positions; full/pawn/two non-pawn keys match |
| `test-java-san.sh` | PASS — 138 legal moves across seven fixtures |
| `test-java-pgn.sh` | PASS — six fixtures matched exactly; separate rerun after combined timeout |
| `test-native.sh` end-to-end | NOT RUN — official NNUE sidecar unavailable; shell syntax checked |

The result is limited to Java FEN parser acceptance parity for the checked corpus. It does not prove exhaustive FEN serialization parity, complete search parity, official-network evaluation, Android/AArch64 behavior or device playing strength.


## Stage 25 — FEN.fromBoard() UCI output parity — 17 December 2026

| Check | Result |
|---|---|
| `test-java-fen-roundtrip.sh` | PASS — 9 Java/native FEN.fromBoard output fixtures matched byte-for-byte |
| `test-java-fen.sh` | PASS — 162 parser acceptance fixtures; 135 accepted and 27 rejected identically |
| `test-java-pgn.sh` | PASS — all 6 PGN fixtures matched; internal root-FEN preservation retained |
| `test-java-movegen.sh` | PASS — 978 positions × 4 filters; 54,405 emitted moves |
| C++ differential adapter warning flags | PASS — `-Wall -Wextra -Wpedantic` |

The new tests establish bounded FEN.fromBoard output compatibility, not exhaustive serialization parity, official-network parity, complete search parity or Android/device strength. `test-native.sh` was updated to include the new FEN round-trip differential when a JDK is available; it was not run end-to-end because the official NNUE sidecar is absent.


## Stage 26 — Perft output differential

- `test-java-perft.sh`: **PASS**, 15 exact Java/native output comparisons across five positions at depths 1–3.
- Depth-one output contains only `Nodes searched`; depth-two/three output matches Java's lexicographically sorted UCI root divide and total.
- Native C++17 warning-enabled compile passed.
- Temporary all-zero network fixtures were used only to initialize Java/native UCI engines for the test and were deleted with the temporary directory. No NNUE evaluation or strength claim is implied.

Stage 26 closes only the tested Perft utility output behavior. Search parity, official NNUE validation, Android/AArch64 and device validation remain outstanding.


## Stage 27 — UCI command parsing and option behavior

| Check | Result |
|---|---|
| `test-java-uci-command.sh` | PASS — Java parser expectations plus native UCI dispatch/option/position regressions |
| `test-java-perft.sh` | PASS — 15 Java/native output cases |
| `test-java-fen.sh` | PASS — 162 parser acceptance fixtures |
| `test-java-fen-roundtrip.sh` | PASS — 9 FEN serialization fixtures |
| `test-java-movegen.sh` | PASS — 978 positions × 4 filters; 54,405 emitted moves |
| `test-java-san.sh` | PASS — 138 moves across 7 fixtures |
| `test-java-pgn.sh` | PASS — 6 fixtures |
| `test-java-search.sh` | PASS — 8 positions, 48 depth results and root-move node counts (zero-weight NNUE mechanics only) |
| Java command dispatch | PASS — mixed-case command verb resolves to `IS_READY` |
| Integer parsing | PASS — `12abc` rejected, signed `+12` accepted; native tunable values reject suffixes and numeric -1 sentinel |
| Boolean parsing | PASS — `1` is false; `TRUE` is true |
| Position selection | PASS — `startpos` precedence, FEN/moves label behavior and invalid-position reset covered |
| Built-in option names | PASS — exact case-sensitive option lookup |
| Unknown/easter-egg commands | PASS — unknown command reporting and original barbeque response |
| Positive `go perft` | PASS — start-position depth 2 returns 400 nodes |
| Warning-enabled C++17 build | PASS — `-Wall -Wextra -Wpedantic` |

The test uses a temporary zero-weight NNUE file solely to permit native engine startup; it does not exercise evaluation or claim search/strength parity. Native tokenization still collapses general whitespace rather than reproducing Java `String.split(" ")` empty-token quirks, and exception stack-trace output is not byte-identical. Full UCI equivalence remains unclaimed. A combined Stage 27 rerun of `test-java-tunables.sh` timed out during its minimum-boundary update phase after the metadata/derived SEE/LMR checks; the previous Stage 17 complete pass remains historical evidence, not a fresh Stage 27 pass. The Stage 27 command regression independently covers malformed numeric values and the `-1` sentinel. The complete `test-native.sh` wrapper was not run end-to-end.


## Stage 28 — UCI tokenization differential

| Check | Result |
|---|---|
| `test-java-uci-command.sh` | PASS — Java parser oracle and native end-to-end UCI checks |
| Literal-space split | PASS — interior empty tokens retained; trailing empty tokens discarded |
| Java trim semantics | PASS — leading/trailing control characters <= U+0020 removed |
| Embedded tabs | PASS — not treated as internal separators; trailing tabs trimmed |
| Strict numeric/option/position regressions | PASS — previous Stage 27 cases retained |
| Warning-enabled C++17 compile | PASS — `-Wall -Wextra -Wpedantic` |

The regression uses a temporary zero-weight NNUE only to satisfy native startup; it makes no evaluation, search-strength or official-network claim. Exception stack-trace output remains different from Java. The full `test-native.sh` wrapper was not run end-to-end.

## Stage 29 — UCI command exception recovery

| Check | Result |
|---|---|
| `test-java-uci-command.sh` | PASS — Java parser oracle, native UCI dispatch/option/position checks and exception recovery |
| Per-command exception boundary | PASS — injected test exception emits `info error` and following `isready` returns `readyok` |
| Test hook isolation | PASS — exception injection is guarded by `CALVIN_TESTING` |
| Warning-enabled C++17 compile | PASS — `-Wall -Wextra -Wpedantic` |

The script creates a temporary zero-weight NNUE solely to permit process startup; no evaluation or playing-strength claim is made. Native exception output does not reproduce Java exception class/stack-trace text byte-for-byte. `test-native.sh` was not run end-to-end.

## Stage 30 — UCI stop and shutdown lifecycle

| Check | Result |
|---|---|
| `test-java-uci-command.sh` | PASS — parser, dispatch, option, position, exception recovery and stop lifecycle checks |
| Non-blocking `stop` smoke | PASS — `go infinite` → `stop` → `isready` → `quit`; `readyok` and `bestmove` observed |
| Warning-enabled C++17 compile | PASS — `-Wall -Wextra -Wpedantic` |

The test uses a temporary zero-weight NNUE only for startup. It does not validate official-network evaluation, search parity, engine strength, or exact Java thread scheduling/interrupt behavior. The complete `test-native.sh` wrapper was not run end-to-end.

## Stage 31 — UCI stop/ponder/restart lifecycle regression

- `bash calvin/test-java-uci-command.sh`: PASS.
- Java parser oracle and native UCI dispatch/option/position checks: PASS.
- Per-command exception isolation and continued input processing: PASS.
- Repeated stop (`go infinite`, `stop`, `stop`, `isready`, `quit`): PASS; `readyok` and `bestmove` observed.
- Ponder transition (`go ponder infinite`, `ponderhit`, `isready`, `stop`, `quit`): PASS; `readyok` and `bestmove` observed.
- Stop/restart (`go infinite`, `stop`, `go depth 1`, `quit`): PASS; both searches published `bestmove`.
- The script uses a temporary zero-weight NNUE only for startup. No official NNUE, evaluation parity, search strength, Android, or device claims are made.


## Stage 32 — NNUE SCReLU arithmetic differential

| Check | Result |
|---|---|
| `test-java-screlu.sh` | PASS — Java/native exact output on two FENs for signed-short overflow fixture (-244 cp) and no-final-clamp fixture (+34,962 cp) |
| Warning-enabled C++17 builds | PASS — `-Wall -Wextra -Wpedantic` for both adversarial network cases |
| `test-java-parallel.sh` | PASS — four synthetic full-refresh evals, 48 incremental child evals, accumulator refresh/update, Java/native Threads=2/4 reduction invariants, forced mate, four non-zero evaluation-dependent search diagnostics, and four-thread stop/restart |

The synthetic networks deliberately exercise arithmetic edge cases and are not the official Calvin NNUE. No official-network inference, Android NDK/AArch64 execution, DroidFish runtime or Galaxy A16 strength result is established.


## Stage 33 — NNUE accumulator multi-ply stack

- `bash calvin/test-java-accum-sequences.sh` — **PASS**. A temporary deterministic non-zero synthetic network was generated; warning-enabled C++17 compilation passed; the native diagnostic compared incremental accumulators and evaluations with full refresh for 480 deterministic legal plies across seven fixtures, then verified 480 reverse-unmake steps and restoration of the original board/accumulator stack.
- `bash calvin/test-java-screlu.sh` — **PASS** after Stage 33 changes. Java/native SCReLU results matched at -244 cp for the signed-short overflow fixture and +34,962 cp for the no-final-clamp fixture.

The sequence test is native incremental-versus-full-refresh verification, not a direct Java runtime comparison of every accumulator vector. Both tests use synthetic networks; the official `calvin1024_8b.nnue` remains absent. No Android NDK/AArch64, DroidFish, Galaxy A16 or playing-strength result is claimed.


## Stage 34 — exhaustive NNUE feature-index mapping

- `bash calvin/test-java-feature-index.sh` — **PASS**; Java `Feature.index()` and native `feature_index()` matched byte-for-byte for all 3,072 combinations (6 pieces × 64 squares × 2 piece colours × 2 perspectives × 2 mirror states).
- Native debug build passed `-Wall -Wextra -Wpedantic`; Java oracle compiled against the original production sources.

This test establishes feature-index arithmetic only. King-bucket maps, mirror/bucket transition decisions, cache behavior, official NNUE loading and real-network evaluation remain separate validation tasks.


## Stage 35 — NNUE king-state mapping and refresh predicate

- `bash calvin/test-java-king-state.sh` — **PASS**; Java/native king state matched for 128 records (all 64 king squares from both perspectives), and Java/native refresh decisions matched for 8,192 origin/destination pairs (all 64 × 64 transitions from both perspectives).
- Native debug build used C++17 `-Wall -Wextra -Wpedantic`; Java oracle compiled against the original production source.
- The diagnostic invokes the same native helper functions used by production accumulator rebuild/update paths. This validates mapping and refresh decisions, not Finny cache correctness, complete Java/native fused accumulator update parity, official NNUE loading, Android execution, or playing strength.


## Stage 37 — fused NNUE accumulator update forms

- `bash calvin/test-native-fused-accumulator.sh` — **PASS**; 192 fused-vs-sequential accumulator comparisons across all four Java update forms, both perspectives, and mirrored/unmirrored feature indexing. Deterministic non-zero synthetic feature weights exercise signed-16-bit wraparound.
- `bash calvin/test-native-input-bucket-cache.sh` — **PASS**; 24 cached-vs-uncached refresh comparisons plus 480-ply incremental-vs-refresh and 480 reverse-unmake checks.
- `bash calvin/test-java-feature-index.sh` — **PASS**; 3,072 Java/native feature-index combinations.
- `bash calvin/test-java-king-state.sh` — **PASS**; 128 king states and 8,192 transitions. The combined test command timed out at this suite, so it was rerun separately.
- `bash calvin/test-java-accum-sequences.sh` — **PASS**; 480 deterministic legal plies and 480 reverse unmake steps.
- Native builds used C++17 `-Wall -Wextra -Wpedantic`. The ARM NEON source path is implemented but no Android NDK/AArch64 compile or execution was performed. Tests use synthetic weights; no official-network evaluation, performance or playing-strength claim is made. Stage 38 adds a direct Java runtime comparison for the fused update forms; see the Stage 38 record below.


## Stage 38 — direct Java/native fused accumulator differential

- `bash calvin/test-java-fused-accumulator.sh` — **PASS**; direct calls to Java `Accumulator.apply()` compared against the native production fused kernel for 192 cases, all four update shapes, both perspectives, and both mirror states. All 1024 lanes per case contribute to the compared digest; matching digest: `f976eb79e19c81f2`.
- The driver compiles the unchanged Java production source. A valid-sized zero network resource is used only for `NNUE.NETWORK` static initialization; the test update arrays are deterministic, non-zero synthetic weights.
- The native `verifyfused` diagnostic emits the digest and `test-native.sh` now runs this direct differential after the native fused-vs-sequential test.
- The Java/native fused arithmetic comparison is now direct for the tested update forms. Official NNUE loading/evaluation, full search parity, Android NDK/AArch64 compilation/execution, Galaxy A16 performance, and playing strength remain unvalidated.


## Stage 39 — explicit move-generated NNUE updates

- `bash calvin/test-native-move-generated-accumulator.sh` — **PASS**; 7 explicit legal-move fixtures: quiet move, capture, en-passant, promotion, standard castling, Chess960 castling, and Chess960 king/rook overlap.
- Each fixture checks move classification, incremental accumulator equality against full refresh, evaluation equality, and accumulator restoration after undo.
- Uses deterministic non-zero synthetic weights. This is native production updater versus full-refresh validation, not a direct Java Board/NNUE move-execution differential. Official network, Android NDK/AArch64, device performance, and playing strength remain unvalidated.

## Stage 40 — king bucket/mirror refresh through legal moves

- `bash calvin/test-native-king-refresh.sh` — **PASS**; six legal king-move fixtures plus the seven Stage 39 move-generated fixtures. White/black bucket transitions, mirror-axis crossings, and same-bucket non-refresh moves all matched the expected refresh decision; incremental vectors and undo matched full refresh.
- Six legal fixtures cover white/black bucket changes, white/black mirror-axis crossings, and same-bucket moves for which refresh must not be required. Every case compares incremental accumulator lanes with a full refresh and checks undo restoration.
- Uses deterministic non-zero synthetic network weights. This does not validate official NNUE loading/evaluation or Android/AArch64 execution, DroidFish runtime, device performance, or playing strength.


## Stage 41 — Java NNUE move-execution lifecycle regression

- Added `JavaMoveExecutionParityDriver.java` and `test-java-move-execution-parity.sh`.
- The driver invokes the original Java `NNUE.makeMove()` before `Board.makeMove()`, then compares both perspective accumulators against a newly constructed `NNUE(board)` full refresh. It repeats the comparison after `NNUE.unmakeMove()` and `Board.unmakeMove()`.
- Eight fixtures cover quiet move, capture, en passant, quiet promotion, capture-promotion, standard castling, Chess960 castling, and a king transition crossing bucket/mirror state.
- The test uses deterministic non-zero synthetic network weights. This validates Java incremental make/unmake lifecycle against Java full refresh; it is not a direct Java-vs-native accumulator-vector comparison and does not establish official-network parity.
- Integrated the Java lifecycle test into `test-native.sh` when a JDK is available.
