# Calvin 6.1.1 — Native Port Audit (Stage 70, updated 21 December 2026)

## Stage 70 — 16-bucket Hobbes-data network port

The current native source is `calvin/calvin.cpp` (280,895 bytes in this package), not a Python replacement. The uploaded repository's Java source tree contains 62 production files; comparison against the Stage 69 complete source found only `NNUE.java` changed. Stage 70 takes that updated model configuration and ports it into the existing optimized C++ engine.

- `BUCKETS` is now 16 and the native 64-entry king-bucket map matches the new Java `inputBuckets` array. The pre-existing black-perspective rank flip and horizontal mirroring are retained.
- The model resource name is `calvin1024_16b_hobbes_data.nnue`; dimensions remain 768 inputs and 1024 hidden units. SCReLU quantisation remains QA=255 / QB=64 and the output scale is now 153.
- The C++ network loader, CMake checks, Android build script and Java/native fixtures now use the updated layout. The payload must be 25,171,970 bytes or 25,172,032 bytes with 64-byte trailing padding.
- Android Actions downloads the requested model from `Arzam18/calvin-chess-engine` at build time, validates its size and prints SHA-256. `CALVIN_EXPECTED_NET_SHA256` is an optional repository variable to pin the trusted hash after the first download.
- Synthetic-fixture tests passed Java/native feature-index and SCReLU parity, 16-bucket cache/accumulator checks, fused update checks, move-generated accumulator checks and a native host UCI/search smoke. CMake configure, all shell `bash -n` checks and workflow YAML parsing also passed.
- The binary is not in the uploaded ZIP and could not be downloaded by this environment. Official hash, real-weight parity, Android NDK linking, phone runtime and playing-strength equivalence remain unverified. One Java parallel test did not finish within the run window.

The remainder of this file records earlier native-port milestones and their scoped results; historical statements about the old 8-bucket network and Stage 69 release candidate are superseded by this Stage 70 section.

---

# Calvin 6.1.1 — Native Port Audit (Stage 69 release-candidate packaging)

**Audit date:** 21 December 2026  
**Reference archive:** `calvin-chess-engine-main.zip`  
**Native source layout:** flat `calvin/` directory; original Java project retained unchanged.  

## Stage 69 — release-candidate packaging status

- The latest native source baseline is Stage 68. Stage 69 hardens packaging, NDK setup and release-readiness documentation; it does not claim a new playing-strength improvement.
- Android target remains AArch64 / ARMv8-A+NEON, API 24, NDK r27c, with generic CPU tuning by default.
- The source export does not contain the original NNUE network. Its required size and SHA-256 are checked by the build scripts. No synthetic network may be used in a tournament binary.
- Host correctness checks using a temporary zero-filled network passed perft, board/hash/attack, accumulator, search-plumbing and UCI smoke diagnostics. Those checks do not verify real network weights or evaluation.
- The AArch64 flag probe passed, but a complete NDK link, actual-device run, and tournament stability/strength test remain outstanding. See `RELEASE-READINESS.md`.

**Historical coverage summary (earlier milestone):** The Java/native NNUE feature-index oracle now matches all 3,072 combinations across piece, square, colour, perspective and horizontal-mirror dimensions. This is an exhaustive index-formula check, not a complete NNUE feature-pipeline or official-network validation. The latest evaluator audit corrected Java SCReLU signed-short intermediate wrap and Java integer scaling semantics; adversarial Java/native tests cover signed-short overflow and scores above 20,000 cp. Synthetic-network evaluation and the four documented non-zero search diagnostics pass on the current host build. Stages 21–26 added scorer timeout/progress, Bench timing, DataDebugger, FEN parse/round-trip, and Perft output compatibility; Stage 27 audits UCI command parsing, option handling, and position/go argument behavior. The Stage 27 UCI parser/command regression and the listed FEN, move-generation, Perft, SAN, PGN and bounded search differentials pass on the host. These bounded checks do not establish universal search/parallel equivalence, official-network parity or playing-strength equivalence.

## 1. Reference-source inventory

| Component | Observed contents |
|---|---:|
| Java production source | 62 files; approximately 10,320 lines |
| Java test source | 26 files |
| Java engine configuration tunables | 129 `Tunable` declarations in `EngineConfig.java` |
| Native implementation | One flat C++17 translation unit (`calvin.cpp`) plus build, test and documentation files |
| Official NNUE in uploaded archive | **Absent** |

The original Java files are preserved byte-for-byte in the source package. Native file count is not evidence of algorithmic parity.

## 2. Stage 4 additions and corrections

### Board, variants and evaluation lifecycle

- Standard-chess make/unmake, legal move generation, perft, FEN, Zobrist keys and draw checks remain present.
- Chess960/Shredder-FEN rook-origin castling rights and `UCI_Chess960` move/FEN behavior remain present.
- Castling make/unmake handles stationary king, stationary rook and king/rook overlap cases; incremental NNUE accumulator updates use the actual castling origin/destination squares.
- Invalid `position fen` input is now parsed into a temporary board; a rejected FEN does not overwrite the current position.
- `verifyaccum` and `verify960` exercise accumulator-update mechanics and Chess960 board-state behavior.

### Transposition table

- Replaced the previous direct-mapped TT with four-entry buckets.
- `TTEntry` is exactly 16 bytes and stores two 64-bit words using Calvin Java's layout: 32-bit Zobrist key fragment, 16-bit age, 16-bit static evaluation; and 32-bit score, 16-bit move, 4-bit flag, PV nibble and 8-bit depth.
- Matched Java's folded-key index and four-entry alignment, low-32-bit key match, probe age refresh, exact/empty/same-key/age/depth replacement priorities, hashfull sampling, and mate-score normalization on store/retrieval.
- A direct TT smoke test verified the 16-byte size, positive and negative mate-score round trips, probe/store and clear behavior. This is not a complete Java TT differential test under concurrent load.

### Search and tuning

- Retains the Stage 3 native PVS search, histories, correction-history tables, pruning/reduction/extension logic, persistent searcher state, and Lazy-SMP-style workers.
- The native option registry now contains all 129 Java `EngineConfig` tunables with their Java defaults/min/max/step metadata. `uci` emits all 129 UCI spin options; `setoption` validates and updates them; `params` emits sorted SPSA rows.
- Tunable values are connected to native search/evaluation/time-management call sites, including SEE piece values, SEE thresholds, move-ordering history values, LMR, pruning, extensions, aspiration windows, correction weights, and clock allocation.
- At the Stage 6 baseline, the native move picker still generated the complete legal-move list before selecting the next move. Stage 7 replaces that eager path with stage-deferred PVS and quiescence pickers; see the Stage 7 update below.
- Searcher branches and stack bookkeeping have not been proven line-by-line identical to all Java `Searcher.java` paths. Stage 16 adds runtime checks for the shared-TT clear lifecycle, deepest-worker selection, later-worker tie-breaking, total-node aggregation and stop/restart at 2/4 workers. These checks validate the reduction/lifecycle invariants but do not make concurrent worker scheduling or shared-TT interleavings deterministic across Java and C++.

### UCI and support utilities

- Added `threats`, `params`, `hashfull`, `fen`, `display`/`d`, `pretty` toggle, `bench`, and `go perft` root-divide output.
- Ported the exact 50-position FEN list and depth target from Java `Bench`; startup `bench` runs three times and reports the third pass, matching the Java JIT warm-up policy.
- Added portable `data-debugger <input> <output>` filtering for the Java data-debugger score/result exclusions. Unlike the Java hard-coded paths, the C++ CLI accepts explicit paths and flushes the final partial batch.
- The Java scorer waits up to 15 seconds on each partition future; the native worker implementation currently joins worker threads without that timeout, so error/timeout behavior is not yet identical. The Java scorer also ignores a final partial batch; native code preserves that behavior.
- The `Pretty` option/toggle is present, but the full Java ANSI console banner and formatted search-info rendering are **not yet ported**.
- Java SAN/PGN notation and the remaining standalone utility facilities are not all represented in C++.

### Stage 5 — training-data scorer

- Added `scoredata input <file> output <file> [soft <nodes>] [hard <nodes>] [resume <offset>]`.
- Uses 20 worker searchers, a 64 MB four-way TT per worker, 10,000-row batches, Java default configuration values, soft/hard node limits, a 30-second search cap, and the source filters for original score/result, side-to-move check, missing best move, capture, mate and final score.
- Preserves the Java scorer's full-batch-only processing and resume offset behavior. The Java 15-second future timeout is not yet mirrored; native worker threads are joined without that timeout. The 20 hash tables require about 1.28 GB before other process memory, so this is a desktop/offline utility rather than an A16-friendly command.
- Smoke test: one valid start-position row plus 9,999 prefiltered rows produced one output row and 9,999 exclusions.


## Stage 7 update — lazy staged move-picker and filter-aware generation

Stage 7 changes the native search path rather than only changing its advertised version:

- Added `MoveGenFilter::ALL`, `NOISY`, `QUIET` and `CAPTURES_ONLY` entry points. PVS requests the noisy phase first and does not request the quiet phase until after good noisies and the killer stage have been consumed.
- Implemented Java's filter semantics: `NOISY` includes captures, promotions, direct checking destinations and all legal evasions while in check; `QUIET` excludes captures, promotions and the piece-specific direct-check destination mask; `CAPTURES_ONLY` includes captures plus quiet/capture promotions.
- Direct-check classification mirrors Java's piece-specific masks (reverse pawn origins, knight attacks, and bishop/rook rays from the enemy king). It intentionally does not broaden `NOISY` to all discovered-check moves merely because a make/unmake test observes check after the move. Such discovered quiet checks remain in the quiet filter, matching Java's filter-mask behavior.
- Added explicit PVS stages: TT move, generate noisy, good noisy, killer, generate quiet, good quiet, bad noisy, bad quiet, end. The bad-noisy and bad-quiet lists are retained separately and incrementally selection-sorted when consumed.
- Added the quiescence-specific TT / generated-noisy / noisy / end stages. It uses `ALL` when in check and `CAPTURES_ONLY` otherwise; SEE-rejected noisies are omitted outside check.
- The TT move and legal quiet killers are emitted through dedicated stages and skipped from generated arrays to avoid duplication. `skipQuiets` bypasses the later quiet stages without discarding bad noisies or a killer already offered through its dedicated stage.
- Search's root `searchmoves` filtering remains applied to moves as they are returned by the picker.
- Added UCI diagnostic `verify-movepicker`. It checks that Java-style NOISY and QUIET lists form an exact duplicate-free partition of legal moves, that PVS emits every legal move once, that a forced legal quiet killer is not duplicated/lost, that `skipQuiets` retains the expected categories, and that quiescence emits the expected SEE-qualified candidates. The diagnostic also checks discovered quiet checks are classified according to Java's direct-check filter semantics.

**Implementation qualification:** this is a stage-deferred, filter-aware native generator, not yet a literal translation of Java's optimized bitboard-mask generator. Candidate enumeration still uses native piece loops, make/unmake legality checks and a post-generation Java-inspired ordering key. It materially removes the former eager all-legal-list path from PVS, but does not prove identical generation cost, bitboard operation order or exact move-array ordering to Java.

## Stage 7 verification actually run

- Warning-clean GCC C++17 host build: `-O1 -DNDEBUG -pthread -Wall -Wextra -Wpedantic`.
- `verify-movepicker` passed on start position, Kiwipete, an in-check position, a promotion position and a discovered-check position. The discovered-check case reported 11 checking moves which remain categorized in the Java-style quiet filter rather than being promoted into `NOISY` just because the resulting position is check.
- Six standard perft counts passed: 197,281; 97,862; 43,238; 9,467; 62,379; and 89,890 at the documented depths.
- `verifyaccum` and `verify960` passed using the temporary zero-weight NNUE fixture. These check accumulator update mechanics and Chess960 castling/undo behavior, not real network output parity.
- ASan/UBSan build and smoke run passed `verify-movepicker` on start position and an in-check position plus perft depth 3, with no sanitizer diagnostic.
- UCI identity remains `id name Calvin 6.1.1` and `--version` remains `Calvin 6.1.1 C++ Native Port` from the Stage 6 path. No version bump was introduced by Stage 7.
- The temporary zero-weight fixture was removed. It is not included in either source archive.

## Stage 7 completion decision

**Stage 7 is a substantive move-picker and filter-generation improvement, not the final full port.** Remaining items include a direct bitboard-mask translation and Java runtime differential of generator order/scoring; branch-by-branch `Searcher` and `ParallelSearcher` parity; `scoredata` 15-second timeout/progress/error parity; full Pretty/SAN/PGN and remaining utility coverage; official NNUE score parity; and Android NDK r27c plus DroidFish/Galaxy A16 testing. No playing-strength equivalence is claimed.

## 3. Remaining parity gaps — do not mark the port complete

### Search and move ordering

- Stage 9 translated Java's magic slider lookup, checker/evasion masks, pin masks and pin-ray filtering. Stage 10 removed the approximate post-generation sort, matched Java's native traversal order, and normalized parsed en-passant state to Java's file-only representation.
- Stage 10's direct Java runtime oracle matched all generated moves, move flags and order for 978 positions across all four filters (3,912 records, 54,405 emitted moves), including 800 randomized legal positions, 167 original Java test/perft FENs and 11 Chess960 fixtures. This is strong corpus evidence, not exhaustive proof over every possible position.
- Exact score-by-score `MovePicker` stage behavior and downstream search decisions remain to be differentially verified; matching generated arrays does not certify search parity.
- Differentially audit every branch of Java `Searcher.java` against native `search()`/`qsearch()`, including null-move verification state, TT bounds/depth/PV use, singular extensions, LMR re-searches, history updates, fail-high/fail-low handling, node accounting and all search-stack entries.
- Verify the 129 tunables' resulting behavior with paired parameter perturbations and matched searches. The options and formula references are present, but this is not proof that every branch computes identical results to Java.
- Compare Lazy SMP worker lifecycle, stop propagation, root move/node aggregation and result selection against Java `ParallelSearcher`.

### UCI and support utilities

- Differentially validate `scoredata` against Java, including its 15-second future timeout, failure propagation, progress formatting, resume behavior and exact search-score output.
- Implement the full Java Pretty terminal output, not just its option/toggle.
- Port or explicitly account for the Java SAN/PGN and other standalone utilities.

### Network, platform and strength validation

- The uploaded archive does not contain official `calvin1024_8b.nnue`. The build rejects a missing or hash-mismatched network; no synthetic network is included in deliverables.
- Real Java-vs-C++ NNUE output parity and real-network incremental-evaluation parity cannot be rerun without the official network.
- Android NDK r27c/API 24 compilation, AArch64 ELF/disassembly checks, Android runtime/DroidFish testing and Samsung Galaxy A16 performance testing have not been performed.
- No playing-strength equivalence is claimed.

## 4. Stage 3 depth comparison — historical only

The supplied `DEPTH-COMPARISON.md` and `SYNTHETIC-DEPTH-COMPARISON.csv` record the Stage 3 synthetic zero-network diagnostic. Stage 4 changed the TT representation/replacement behavior and wired the tuning surface; Stage 5 added the training-data scorer, so those numbers are **not a Stage 4 comparison**. The original archive has no official NNUE; the Stage 3 measurements must not be used as evidence of Stage 4 strength or device performance.

A valid follow-up comparison requires the official network in both Java and C++, identical positions/options/hash/threads/limits, and repeated fixed-depth, fixed-node and fixed-time runs. Compare depth, nodes, NPS, time, score, PV and best move. Run on the A16 for device conclusions.

## 5. Stage 5 verification actually run

| Check | Result | Qualification |
|---|---|---|
| GCC C++17 host build, `-O1 -DNDEBUG -pthread -Wall -Wextra -Wpedantic` | Passed | Manually compiled with temporary zero-weight fixture; not the embedded-network CMake build |
| Start-position perft depth 4 | 197,281 — passed | Standard chess |
| Kiwipete perft depth 3 | 97,862 — passed | Standard chess |
| En-passant endgame perft depth 4 | 43,238 — passed | Standard chess |
| Promotion/castling perft depth 3 | 9,467 — passed | Standard chess |
| Perft-suite position 5 depth 3 | 62,379 — passed | Standard chess |
| Perft-suite position 6 depth 3 | 89,890 — passed | Standard chess |
| `go perft 2` start position root divide | 400 — passed | Sorted root divide |
| TT layout/mate/collision smoke test | Passed | `sizeof(TTEntry)==16`; positive/negative mate score round trips, four-way collision replacement, probe/store and clear |
| UCI options and SPSA | 134 UCI options / 129 SPSA rows | 5 built-in options plus 129 Java tunables |
| `verifyaccum` | Passed | Synthetic fixture; accumulator mechanics only |
| `verify960` | Passed | Four castling overlap/origin cases, FEN, undo and accumulator mechanics |
| Java 50-position Bench | Completed | Synthetic fixture; not comparable to official Bench performance |
| `data-debugger` | Passed | Five test rows; three filtered, two retained, including final partial batch |
| `scoredata` | Passed smoke test | One valid start-position row plus 9,999 prefiltered rows; 1 scored / 9,999 excluded; 20 workers, ~1.37 GB peak RSS |
| ASan + UBSan | Passed | Start-position perft, accumulator and Chess960 checks |
| Stage 4 ThreadSanitizer | **Not run** | Previous Stage 3 TSan result does not cover the Stage 4 TT changes |
| Real NNUE score parity | **Blocked** | Official network missing |
| Clean CMake embedded-network build | **Blocked as expected** | No verified network supplied |
| Android NDK build / runtime | Not run | Android toolchain/network unavailable here |
| Device depth/NPS and playing strength | Not run | Requires official network and A16 testing |

## 6. Completion decision

**Stage 5 is an expanded, host-tested native development baseline, not a finished full port.** The most important remaining tasks are Java-equivalent lazy move generation, branch-by-branch search and helper-thread differential validation, the remaining `scoredata` timeout/progress differences, Pretty/SAN/PGN utility coverage, then official-network evaluation parity and Android/device testing.


## Stage 6 update — version identity

- Native UCI identification is now `id name Calvin 6.1.1`.
- Native `--version` reports `Calvin 6.1.1 C++ Native Port`.
- The Java source tree and `pom.xml` are intentionally preserved unchanged; this reversion applies to the native engine's advertised release identity.
- The previously reported 200/200 ordered move-list comparisons across 50 Bench positions are move-generation evidence only. Search still has a known node-count mismatch after depth 1 on the start position with the synthetic zero network. The native move picker and search are therefore not certified equivalent to Java.

## Stage 8 — bitboard-based candidate generation

**Date:** 15 December 2026  
**Input:** Stage 7 complete-source archive uploaded in this conversation.  
**Engine identity:** Calvin 6.1.1; UCI identity unchanged.

### Implementation

- Native move candidate generation now builds side/type bitboards and generates king/knight destinations from leaper attack masks, and bishop/rook/queen destinations from occupancy-aware sliding attack masks.
- Pawn pushes, double pushes, captures, promotions and en-passant candidates are generated from the pawn source bitboard and board occupancy. The double-push flag is preserved so en-passant state is correctly established.
- Candidate filtering remains compatible with the Stage 7 ALL/NOISY/QUIET/CAPTURES_ONLY contract. King moves retain the Java in-check exception; castling is only considered for ALL/QUIET and not while in check.
- The resulting moves are ordered using the existing Java-inspired piece/stage order and stable source/destination suborder. Every candidate still passes the existing make/unmake king-safety test.

### Important scope limit

This is a bitboard-based candidate generator, **not yet an exact port of Java `MoveGenerator`**. The current native board is still mailbox-backed; the generator derives bitboards by scanning its 64 squares. Sliding attacks use directional occupancy rays rather than Calvin Java's magic lookup tables. It does not yet use Java's explicit checker masks, capture/push evasion masks, pin masks and per-piece pin-ray fast path to avoid make/unmake legality tests. Exact generated-order parity against the Java runtime is also not established. These are still Stage 9 work.

### Validation performed

- Warning-clean GCC C++17 host build.
- Six standard perft regressions passed:
  - Start position depth 4: 197,281.
  - Kiwipete depth 3: 97,862.
  - En-passant endgame depth 4: 43,238.
  - Promotion/castling position depth 3: 9,467.
  - Perft position 5 depth 3: 62,379.
  - Perft position 6 depth 3: 89,890.
- `verify-movepicker` passed on start position, Kiwipete, check evasion, promotion and discovered-check fixtures.
- `verifyaccum`, `verify960`, UCI identity, 134 UCI options, 129 SPSA rows, `go perft`, and DataDebugger checks passed.
- Stage 7-vs-Stage 8 executable comparison passed on 38 sampled legal positions (candidate/perft-divide output).
- ASan/UBSan smoke run passed start-position perft, Kiwipete perft, MovePicker and Chess960 checks.

### Fixture and limitations

The uploaded source has no official `calvin1024_8b.nnue`. Host checks used a temporary zero-weight network fixture of the expected minimum size, embedded only into the test executable; it is not included in the source package. The fixture makes the engine start for mechanics testing but cannot establish real evaluation parity. The stock `test-native.sh` Java-evaluation parity section was therefore not claimed as passed. No Android build, AArch64 disassembly, DroidFish launch, Galaxy A16 benchmark, Java-vs-native search differential or playing-strength equivalence is claimed.

**Stage 8 decision:** candidate generation is now bitboard-based and the listed host mechanics regressions pass. Calvin is still not a fully ported or strength-validated engine. Continue with Stage 9: Java-equivalent magic attack tables, checker/evasion masks, pin-ray handling and exact Java runtime move-generation differential.


## Stage 9 update — magic attacks, checker/evasion masks and pin-ray generation

Stage 9 replaces the Stage 8 directional-ray candidate path with Java-derived magic slider tables and the Java MoveGenerator's mask-driven legality process:

- Imported the exact 64-entry rook/bishop magic multipliers and shifts from `movegen/Attacks.java`. The native code recreates the edge-excluding occupancy masks and initializes per-square blocker-subset attack tables with the same multiplication/shift indexing.
- Added exhaustive table validation against a separate directional ray walker. `verify-movegen` checked 107,648 rook/bishop blocker subsets.
- Added the Java pin algorithm: empty-board slider rays locate possible pinners; enemy blockers invalidate a pinner; exactly one friendly blocker marks a pinned piece and stores the between-squares-plus-pinner ray.
- Added pawn/knight/slider checker masks and Java single-check capture/push evasion masks. Double check returns only king moves.
- Added destination masks for `ALL`, `NOISY`, `QUIET` and `CAPTURES_ONLY`, including Java's direct-check destination semantics for pawns, knights and sliders. Ordinary non-king moves use the check and pin masks without per-candidate make/unmake. En-passant keeps make/unmake king-safety testing; king moves and castling use attack/path checks.
- Preserved Java-shaped generation groups, LSB source/destination iteration and existing final stable ordering. Exact Java runtime move-array ordering has not yet been differentially certified.
- Fixed wraparound en-passant candidates by checking destination file adjacency and rank, and by verifying the captured pawn square.

### Stage 9 verification actually run

- Warning-clean GCC C++17 host build: `-std=c++17 -O1 -DNDEBUG -pthread -Wall -Wextra -Wpedantic`.
- `verify-movegen`: 107,648 exhaustive magic blocker-subset lookups matched the independent ray-attack implementation.
- Six standard perft totals passed: 197,281; 97,862; 43,238; 9,467; 62,379; and 89,890 at the documented depths.
- `verify-movepicker` passed on start position, Kiwipete, in-check evasions, promotions and discovered-check semantics.
- Stage 8 make/unmake generator vs Stage 9 mask generator: legal move sets matched in 800 randomized positions across 20 games (up to 40 plies per game). This cross-check is useful but is not Java runtime differential testing.
- 42 FENs extracted from the original Java `PinCalculatorTest`, `CheckTest` and `PseudoLegalTest` sources matched Stage 8/Stage 9 legal move sets. Explicit Stage 9 self-tests also cover six pin fixtures, single slider/knight check masks and double-check king-only generation.
- The full ASan/UBSan mechanics suite passed with leak detection and halt-on-error enabled; it covered six perft cases, UCI/options/SPSA, accumulator, Chess960, five MovePicker fixtures and magic/pin/check/evasion verification.
- Official NNUE is absent; a temporary all-zero sidecar was used only to start the native executable for mechanics tests and was removed from the deliverables. No evaluation or strength claims follow from that fixture.
- No Java runtime differential harness, Android NDK build, AArch64 disassembly, DroidFish runtime or Galaxy A16 performance test was run.

**Stage 9 decision:** the Java-derived magic, checker/evasion and pin-ray generation core is implemented and the listed host tests pass. Calvin remains incomplete: search/Lazy SMP parity, remaining utilities, official NNUE parity, Android/device verification and playing-strength comparison remain open.


## Stage 10 update — exact ordered move-generation differential

**Date:** 15 December 2026  
**Input:** Stage 9 complete-source archive.  
**Engine identity:** `Calvin 6.1.1` unchanged.

### Implementation

- Removed the native post-generation `stable_sort` and its ordering-key/suborder helpers. The native move-generation loops now preserve the original Java `MoveGenerator` traversal sequence directly: king first; pawn single/double pushes; left/right captures; push/left/right promotions with Q/R/B/N order; left/right en-passant; knights; the Java ALL or filtered slider group sequence; and kingside before queenside castling.
- Preserved the Java source's per-bitboard ascending-square iteration and its separate category passes. The exact ordering now comes from traversal, not a reconstructed comparator.
- Changed FEN en-passant parsing to match Java's file-only state model. The parser still validates that the external en-passant token is syntactically a square, but sets its internal target rank according to side-to-move exactly as Java's move generator does. This intentionally matches the source behavior rather than treating the FEN rank as authoritative.
- Removed obsolete post-generation filtering/sorting helper code that was no longer used by the mask-driven generator. The direct-check helper remains for MovePicker diagnostics.
- Added a deterministic reference corpus, a Java runtime oracle, a C++ test adapter and `test-java-movegen.sh`. All added harness files are flat inside `calvin/`.

### Java runtime differential

- Original Java production sources compiled with JDK 17 and `jdk.incubator.vector`; no production Java source was edited.
- The fixed corpus contains 978 positions: 800 randomized legal states, 167 FENs from original `PinCalculatorTest`, `CheckTest`, `PseudoLegalTest` and `perft_suite.epd`, plus 11 Chess960 fixtures from `Chess960Test`.
- For each position, both runtimes emitted the complete ordered result for `ALL`, `NOISY`, `QUIET` and `CAPTURES_ONLY`, including UCI notation and the move flag.
- **3,912/3,912 records matched exactly; all 54,405 emitted moves matched in order and flag.** No mismatch was observed.
- The same differential script passed under AddressSanitizer and UndefinedBehaviorSanitizer.

### Other checks and qualification

- The native mechanics script passed all six perft references, UCI identity, 134 UCI options, 129 SPSA entries, go-perft root divide, DataDebugger smoke test, accumulator mechanics, Chess960 checks, five MovePicker fixtures and the 107,648-subset magic-table check.
- The full Java differential script is independent of the NNUE and runs without an NNUE file. For native engine executable checks, a temporary zero-weight sidecar of the expected size was used only in the private test directory. It was deleted after testing and is not in the source tree or deliverables.
- The official `calvin1024_8b.nnue` remains absent. No real NNUE score parity, search/strength parity, Android build, AArch64 instruction verification, DroidFish launch or A16 performance test is claimed.
- The native board remains mailbox-backed, and side/type bitboards are rebuilt at each generation call. The corpus comparison establishes exact ordered outputs for its covered positions and filters, not exhaustive all-position proof or equivalent runtime cost.

**Stage 10 decision:** exact Java ordered move-generation parity is demonstrated for the checked-in 978-position corpus. Calvin remains incomplete because search/parallel-search parity, residual utilities, official-network validation, Android/device validation and playing-strength comparison remain open.

## Stage 11 update — Java Searcher differential and search-state alignment

**Date:** 15 December 2026  
**Input:** Stage 10 complete-source archive.  
**Engine identity:** `Calvin 6.1.1` unchanged.

### Implementation

- Matched the native search stack capacity and mate-score boundaries to Java (`MAX_DEPTH = 256`, `MATE = 32766`, inclusive `MATE_BOUND = MATE - MAX_DEPTH`) and corrected transposition-table mate-score normalization at the boundary.
- Matched the Java null-move verification lifecycle: nested verification guard, depth-based direct-return rule, verification search window/cut-node mode and reset of the verification ply.
- Aligned PVS/LMR call semantics, including the reduced null-window call, reduction reset before re-search, deeper/shallower re-search adjustment, cut-node inversion and PV full-window re-search condition.
- Corrected root `improving` handling. Java explicitly defines the root as not improving; the native fallback had incorrectly marked it improving when no historical static evaluation existed. This changed LMR on later root moves. The fix removed the observed start-position node-count discrepancy.
- Matched search-stack cleanup after make/unmake, two-ply-ahead fail-high counter initialization, fail-low best-move handling, and singular-search static-evaluation reuse.
- Aligned correction-history complexity calculation and dynamic correction handling with Java, including the path where a TT move is present.
- Corrected quiet/capture history classification at beta cutoffs to derive capture status from the actual board move rather than the MovePicker stage label (a TT move is not itself a quiet stage). Kept non-captures in the quiet-history penalty list, including non-capture promotions.
- Matched Java iterative-search timing ownership for this native multi-thread runner: all worker searchers share a common start time, hard limits are enforced by the main thread, helpers are stopped when its iterative search exits, and TT age advances after workers join. Result node totals aggregate all worker results.
- Added test-only `JavaSearchParityDriver.java` and `test-java-search.sh`. The test script builds the unchanged Java production tree, generates a temporary all-zero NNUE fixture outside the source tree, compiles a debug-instrumented native executable, and compares iterative-depth records, root-move node counts and best moves.

### Java runtime search differential

- Eight fixed FENs were tested: start position, Kiwipete, en-passant endgame, promotion/castling, middlegame, in-check, mate-tactic and open-rook castling.
- Both runtimes completed six iterative-deepening iterations (depths 1 through 6) for each position.
- **48/48 per-iteration score/node-count records matched.**
- **171/171 root-move node counts matched.**
- Final best moves matched on all eight positions.
- The zero-weight fixture produced zero centipawn evaluations; this test therefore checks search control flow, pruning/reduction behavior on these fixtures, node accounting and root selection under the test conditions. It does not establish real-network evaluation parity, all search branches, broad-position search equivalence or playing-strength equivalence.

### Other verification

- Warning-clean GCC C++17 native build.
- `test-native.sh` passed all six documented perft cases, UCI identity, 134 UCI options, 129 SPSA tunables, go-perft, DataDebugger, accumulator, Chess960, five MovePicker fixtures and exhaustive 107,648 magic blocker subsets.
- The Stage 10 Java move-generation differential still passed: 978 positions × four filters, 3,912 result records and 54,405 emitted moves with no ordering/flag mismatch.
- ASan/UBSan native mechanics run passed MovePicker verification, start-position perft depth 3 and Kiwipete depth 3.
- The Java production source tree and `pom.xml` were compared with the Stage 10 archive and remained byte-identical. All added test sources/scripts are in the flat `calvin/` directory.

### Remaining gaps and limits

- The differential uses one search thread. `ParallelSearcher`/Lazy SMP scheduling, helper stop propagation under concurrent timing, root result aggregation with more than one thread and deterministic multi-thread behavior are not established by this test.
- The zero-weight test fixture does not meaningfully exercise evaluation-dependent branches such as high-eval null-move pruning, fail-high/fail-low history updates across a realistic score distribution, correction-history learning or aspiration failures in a real search. It also cannot validate NNUE output or search strength.
- The 8-position search corpus is a focused parity fixture, not exhaustive coverage of every search branch or legal position. More Java-vs-C++ differential positions, depths, tunable perturbations and official-network paired searches remain required.
- `scoredata` timeout/error/progress parity, full Pretty output, remaining SAN/PGN utilities, official NNUE evaluation and incremental parity, Android NDK build/AArch64 disassembly, DroidFish runtime and Galaxy A16 testing remain open.

**Stage 11 decision:** selected single-thread Java/C++ search mechanics now match across the checked-in eight-position, six-iteration oracle, including the tested root move node counts and best moves. This is a meaningful search-parity milestone, not proof of complete `Searcher` equivalence, Lazy SMP parity, NNUE parity or a final full port. Calvin remains incomplete.


## Stage 12 update — Lazy SMP aggregation, lifecycle and non-zero evaluation diagnostics

**Date:** 15 December 2026  
**Input:** Stage 11 complete-source archive.  
**Engine identity:** `Calvin 6.1.1` unchanged.

### Implementation

- Added explicit equivalents of Java `Score.isDefined()` and `Score.isMate()`. The native code now treats Java's `Score.MIN` sentinel as undefined rather than as a mate score, uses the inclusive mate threshold consistently, and applies the same mate-score normalization rule when storing/probing transposition-table scores.
- Corrected the iterative-search completed-depth result when a mate score terminates the search: the result now reports the completed mating iteration, matching Java's return timing rather than the next depth.
- Added `select_parallel_result()` to mirror `ParallelSearcher.selectResult()`: choose the deepest completed worker result, choose the later worker when depths tie, and aggregate node counts from every worker.
- Aligned the native worker lifecycle with Java's normal main-worker completion behavior: a normal return from worker 0 requests helper termination; all workers are joined before the selected result is published and TT age advances. Added per-worker exception capture and a legal fallback result rather than allowing a native worker exception to terminate the process.
- Added `JavaParallelParityDriver.java`, `JavaEvalParityDriver.java`, `JavaEvalChildrenDriver.java` and `test-java-parallel.sh`. The new harness is in the flat `calvin/` directory and creates its synthetic test network only in a temporary directory.

### Parallel-search checks

- The Java and native result-reduction rules were tested independently at Threads=2 and Threads=4, on start position and Kiwipete. Each runtime selected the deepest worker, selected the later worker on equal depth, and reported the sum of all worker node counts in all four configurations.
- A forced-mate fixture matched between Java and C++ for score, best move, node count and completed depth.
- A native four-thread `go infinite` → `stop` → new search sequence returned a best move for both searches. The same multi-thread search/stop/restart smoke test passed with AddressSanitizer and UndefinedBehaviorSanitizer enabled.
- Worker search depths, scores and per-worker node counts are inherently schedule-sensitive with shared transposition-table state. The harness deliberately validates each runtime's aggregation invariant, not deterministic equality of worker results between Java and C++.

### Evaluation-dependent diagnostic — known failure

- Added a deterministic non-zero synthetic network. Java and C++ full-refresh evaluations matched on four test positions (start, Kiwipete, en-passant endgame and middlegame); native incremental updates also matched fresh evaluation across 48 Kiwipete child positions. Native `verifyaccum` passed with this fixture.
- Despite those evaluation checks, **single-thread Java/C++ search still diverges on all four diagnostic positions**. On the start position, the first three iterations match, but later scores and node counts diverge (for example depth 4 Java `-17`/394 nodes versus C++ `-14`/416 nodes). Kiwipete, en-passant endgame and middlegame also diverge by depth 3 or later. The exact output tuples are recorded in `test-java-parallel.sh` and the Stage 12 verification log.
- This failure remains unresolved. The non-zero test proves that zero-network Stage 11 parity was masking evaluation-dependent branch differences; it does **not** identify a single root cause. Do not describe the Searcher as fully equivalent.

### Remaining gaps and limits

- Evaluation-dependent `Searcher` parity remains open; the non-zero-network diagnostic is a reproducible mismatch, not a pass.
- The parallel harness tests selection/aggregation invariants and stop/restart behavior but does not establish identical Java/C++ worker scheduling, per-worker results, shared-TT interleavings or full Lazy SMP search equivalence.
- A deterministic synthetic network is not the official `calvin1024_8b.nnue`. Although the tested full-refresh and incremental outputs match, official-network format/loading/output parity and playing strength are not validated.
- The 129 tunables have not all been checked with paired perturbations. `scoredata` timeout/error/progress parity, full Pretty output, remaining SAN/PGN utilities, Android NDK build/AArch64 disassembly, DroidFish runtime, Galaxy A16 performance and tournament testing remain open.
- No Android build or device test was performed in Stage 12. The release archives do not contain the synthetic or zero-weight network fixtures or compiled binaries.

**Stage 12 decision:** parallel result selection/node aggregation, forced-mate result depth and stop/restart mechanics pass the listed focused checks. The non-zero evaluation-dependent search differential still fails on all four diagnostic positions. Calvin remains incomplete and is not ready to move to Booot.


## Stage 13 — search-history parity corrections and SEE differential

- Corrected the Java fail-low previous-move update: the native code now updates only quiet history (not continuation history or killers) and indexes it with the previous mover's colour and piece type from the search stack.
- Corrected continuation-history colour in the LMR full-depth re-search update to use the post-move side-to-move, matching the Java call made while the move is still applied.
- Added explicit `stackMoveQuiet` state. Dynamic-policy history now uses the MovePicker's `ScoredMove.isQuiet()` classification rather than inferring quietness from capture/promotion flags. This preserves Java's distinction for TT moves and quiet checks emitted from the noisy stage.
- Added `JavaSeeParityDriver.java`, a debug-only native `verify-see` command and `test-java-see.sh`. The oracle determines Java's exact SEE integer for every legal move by threshold search over a range wider than the engine's legal material-score domain, then compares it with native `see_ge`.
- SEE differential passed for **25,744 legal moves across 967 standard positions**, with exact integer values and no mismatches. The 11 Chess960 positions are excluded from this SEE subset because SEE's comparison corpus is restricted to standard chess.
- Re-ran evaluation-dependent search tests. The start-position depth-4 score/node result now matches Java exactly after the fail-low/history corrections, but search still diverges at later depths. Kiwipete, en-passant endgame and middlegame also retain differences. The harness reports these as `KNOWN SEARCH DIVERGENCE`, not passing parity.
- The existing 978-position ordered move-generation differential (3,912 filter records / 54,405 moves), eight-position zero-network search mechanics differential (48 depth results / 171 root-move node counts), static/incremental synthetic evaluation checks, parallel result-aggregation checks, forced-mate test and four-thread stop/restart test all passed on rerun.
- Added `test-java-see.sh` as a separate Java/C++ differential command; the longer parallel/evaluation diagnostics remain available with `test-java-parallel.sh`.
- Stage 13 adds no changes to the original Java production or test source. No official NNUE is present; the all-zero and non-zero synthetic test networks are created in temporary directories and removed automatically.

**Stage 13 decision:** the two search-history update paths and MovePicker quiet-state bookkeeping are now closer to Java, and SEE threshold behavior matches across the tested corpus. Evaluation-dependent search still differs on all four diagnostic positions, so full Searcher parity, official-network parity, strength equivalence and Android/device validation remain open.


## Stage 14 — Zobrist/correction-key parity and search-divergence diagnosis

**Date:** 15 December 2026  
**Input:** Stage 13 complete-source archive.  
**Engine identity:** `Calvin 6.1.1` unchanged.

### Corrections implemented

- Replaced the native SplitMix-style Zobrist initialization with the exact `java.util.Random(18061995)` sequence used by Java `Key.java`, including Java's signed-low-half `nextLong()` behavior and initialization order for piece-square, castling, en-passant and side-to-move keys.
- Matched Java's key composition: the side key is XORed for White to move; castling availability is remapped to Java's WK/WQ/BK/BQ flag positions; and the no-en-passant state uses Java's `EN_PASSANT_FILE[0]` key. Native Chess960 rook-origin state is not included in the hash because Java's source hashes castling availability flags only.
- Corrected the native non-pawn correction-history keys to include kings, matching `Key.generateNonPawnKeys()` (knights, bishops, rooks, queens and kings). The previous native implementation excluded kings, so correction-history indexing could differ even when the main position key matched.
- Corrected qsearch TT storage to retain the move that raised alpha and store that move with the final qsearch TT entry, matching Java's `bestMove` behavior.
- Added `JavaHashParityDriver.java`, a debug-only native `hashkeys` command and `test-java-hash.sh`. The debug command is compiled only when `CALVIN_SEARCH_DEBUG` is enabled. The new test harness is flat inside `calvin/` and creates its temporary network and binaries outside the source tree.

### Hash differential

`bash calvin/test-java-hash.sh` passed on six fixtures: start position, Kiwipete, en-passant endgame, middlegame, castling rights and an en-passant target. For each FEN, Java and C++ matched exactly for the full Zobrist position key, pawn key, White non-pawn key and Black non-pawn key (24 individual 64-bit key values; zero mismatches). The comparison uses the unchanged original Java runtime as the oracle.

### Regression and sanitizer results

- `bash calvin/test-native.sh <stage14-host-binary>` passed all six perft references, UCI identity/version, 134 options, 129 SPSA tunables, go-perft, data-debugger behavior, accumulator checks, Chess960, five MovePicker fixtures and 107,648 magic-table blocker subsets.
- The same run passed the 978-position ordered Java move-generation comparison (3,912 filter records / 54,405 moves) and eight-position zero-weight search mechanics comparison (48 iteration records and 171 root-move node counts).
- `bash calvin/test-java-parallel.sh` passed synthetic non-zero full-refresh evaluation on four FENs, incremental/full-refresh parity on 48 Kiwipete child positions, Lazy SMP result-reduction invariants at Threads=2 and Threads=4, forced-mate result parity, and four-thread stop/restart.
- **Known failure remains:** non-zero evaluation-dependent single-thread search still differs on all four diagnostic FENs. Current Java versus C++ depth 1–6 score/node records are recorded in `VERIFICATION.md`; some earlier iterations now match exactly, but later node counts and/or scores still diverge. The harness explicitly labels these cases as `KNOWN SEARCH DIVERGENCE`; they are not passes.
- A fresh ASan/UBSan build passed start-position perft depth 3 (8,902 nodes), Chess960 verification and accumulator-update verification, with leak detection enabled and no sanitizer diagnostics.
- Original Java production/test source, `pom.xml` and `LICENSE` were preserved byte-for-byte from the Stage 13 archive. Temporary network fixtures, trace instrumentation and compiled binaries are excluded from the source packages.

### Remaining gaps

- Evaluation-dependent `Searcher` parity remains unresolved; hash-key parity is necessary but insufficient to prove the correction-history tables and all search decisions evolve identically.
- Full shared-TT Lazy SMP equivalence, all 129 tunable perturbation comparisons, `scoredata` timeout/error/progress behavior, complete Pretty output, remaining SAN/PGN utilities, official NNUE evaluation/incremental parity, Android NDK r27c/API 24 build, AArch64 disassembly, DroidFish runtime and Galaxy A16 tests remain open.
- The official `calvin1024_8b.nnue` is absent from the uploaded source. Synthetic fixtures only validate the listed mechanics/evaluation tests, not the official network or playing strength.

**Stage 14 decision:** Java-compatible Zobrist generation and the identified non-pawn correction-key omission are corrected and verified against six Java runtime fixtures. Qsearch TT move storage was aligned with Java. Evaluation-dependent search still differs on all four non-zero diagnostic FENs, so Calvin is not a full port and is not ready to move to Booot.


## Stage 15 — null-move halfmove-clock parity and search trace correction

**Date:** 15 December 2026  
**Input:** Stage 14 complete-source archive.  
**Engine identity:** `Calvin 6.1.1` unchanged.

### Root cause isolated and corrected

- Instrumented the non-zero synthetic-network Java/C++ qsearch path and followed the first static-evaluation discrepancy to position key `ef6267257c716f4f`, at search ply 3 after the move-stack sequence `c2c3`, `b8a6`, then a null move.
- Java's unchanged `Board.makeNullMove()` creates the null state with half-move clock `0`, clears en-passant state and flips the side-to-move. Native `Board::do_null()` previously cleared en-passant and flipped the side but incorrectly retained the prior half-move clock.
- The half-move clock is not part of the Zobrist key, so the two runtimes had the same position key while applying different NNUE 50-move scaling. On this trace, Java evaluated the null-move state at **12 cp**, while pre-fix native C++ evaluated it at **11 cp**; correction history was `-6`, making the stand-pat values `6` versus `5`.
- Updated native `Board::do_null()` to set `halfmove=0` while retaining the previous value in `Undo` for exact restoration. Fullmove count remains unchanged during a null move, matching Java's behavior.
- After the correction, the same Java and C++ null-move path has half-move clock `0`; incremental and full-refresh evaluation both report **12 cp**, and stand-pat is **6 cp**. This corrects a concrete evaluation-path mismatch, not the complete search divergence.

### Added regression coverage

- Added `verify_null_move_semantics()` and the `verifynull` diagnostic command. The check verifies side-to-move flip, en-passant clearing, halfmove-clock reset, fullmove preservation and exact Undo restoration.
- Added flat-folder Java oracle `JavaNullMoveParityDriver.java` to exercise the unchanged Java `Board.makeNullMove()`/`unmakeNullMove()` behavior.
- Updated `test-native.sh` and `test-java-parallel.sh` to require Java/native null-move state parity before their remaining checks.
- The test-only driver, scripts and native source remain within the flat `calvin/` directory. Original Java production/test sources were not modified.

### Stage 15 verification

- `bash calvin/test-java-parallel.sh`: null-move oracle and native verifier passed; synthetic non-zero full-refresh evaluation passed on four positions; 48 Kiwipete child evaluations matched; native accumulator refresh/update verification passed; Java/native Lazy SMP reduction invariants passed at Threads=2 and Threads=4 on start position and Kiwipete; forced-mate result parity and native Threads=4 stop/restart passed.
- The four evaluation-dependent single-thread search diagnostics **still fail**. Start position: depths 1–5 score/node records match, while depth 6 has Java 3,306 nodes versus C++ 3,326 (same reported score `1`). Kiwipete, en-passant endgame and middlegame also retain depth/score/node differences; exact rows are kept in `test-java-parallel.sh` output and `VERIFICATION.md`.
- A normalized start-position qsearch trace had 1,406 consecutive qsearch evaluation records match after the null-clock correction; the following qsearch record was reached on a different position/window, so a parent search decision still diverges before that point. This is a trace boundary, not an explanation of the remaining divergence.
- `bash calvin/test-java-hash.sh` passed six Java runtime fixtures (24 64-bit key values). `bash calvin/test-java-movegen.sh` passed 978 positions × 4 filters (3,912 records, 54,405 moves). `bash calvin/test-java-see.sh` passed 25,744 legal moves over 967 positions.
- Native host checks passed: all six perft references; UCI identity; 134 options; 129 SPSA tunables; `go perft`; DataDebugger; accumulator verification; null-move verification; Chess960; five MovePicker fixtures; and 107,648 magic-table blocker subsets.
- ASan/UBSan build passed start-position perft depth 3 (8,902 nodes), `verifynull` and `verifyaccum`, with no sanitizer diagnostics.
- The separate `test-java-search.sh` invocation was stopped by the 300-second combined-run limit before completion; this Stage 15 rerun does not claim a fresh pass for that script. The Stage 11 zero-weight search report remains as historical verification only.
- Compared Stage 14 versus Stage 15: all 62 original Java production files, 26 Java test files, `pom.xml` and `LICENSE` (90 files total) remain byte-identical.

### Remaining gaps and limits

- Evaluation-dependent Java/C++ search equivalence remains incomplete. The null-move clock bug explains and fixes one traced leaf discrepancy, but does not explain the remaining four-position differential.
- Continue by tracing the first differing parent search decision after the 1,406-record matching qsearch prefix, including TT cutoffs, MovePicker ordering/scoring, pruning, reductions and history updates.
- Full Lazy SMP scheduling/shared-TT parity, 129 tunable perturbation checks, `scoredata` timeout/error/progress, full Pretty output, remaining SAN/PGN utilities, official NNUE evaluation/incremental parity, Android NDK r27c/API 24 compilation, AArch64 disassembly, DroidFish runtime and Galaxy A16 testing remain open.
- The official `calvin1024_8b.nnue` was not supplied. Synthetic networks are created only in temporary test directories; none is included in the Stage 15 packages. No official-network evaluation or playing-strength equivalence is claimed.

**Stage 15 decision:** a confirmed Java/native null-move state mismatch is corrected and regression-tested. The evaluation-dependent search differential still fails on four positions, so Calvin remains incomplete and is not ready to move to Booot.


## Stage 15 continuation — Java effective-draw semantics — 15 December 2026

- A node-level trace isolated an effective-repetition mismatch: Java `Score.isDoubleRepetition()` returns draw on the first prior same-side occurrence, but native `Board::drawn()` required two prior matches. The native check now returns on the first matching prior key, bounded by the reversible half-move window, matching Java.
- Added `verify_repetition_semantics()` / UCI `verifydraw` and `JavaRepetitionParityDriver.java`. The regression performs a four-ply reversible king cycle with a rook retained, verifies exactly one prior same-side occurrence, checks draw detection, then undoes all moves and checks that the original non-drawn state/history is restored.
- The trace at the en-passant endgame isolated the behavioral effect: a Java qsearch child was returned as draw (0), while native continued to static evaluation. The updated non-zero synthetic search now matches the final reported score at each completed depth on all four diagnostic FENs.
- Remaining exact-search differences are node accounting/path differences at the final tested depth: Kiwipete Java 14,013 vs native 14,619 nodes at final score +18 cp; en-passant endgame Java 3,322 vs native 3,550 at final score +19 cp. Start and middlegame match score and node records. The test harness normalizes repeated aspiration-depth info records to the final record for that depth, and reports node differences separately. This is not exact search parity.
- `bash calvin/test-java-parallel.sh` passed null-move semantics, the new repetition fixture, four-position synthetic static evaluation, 48 incremental child evaluations, non-zero accumulator checks, Java/native Threads=2/4 Lazy SMP reduction invariants, forced-mate parity and four-thread stop/restart.
- `bash calvin/test-java-hash.sh` passed six fixtures / 24 full, pawn and non-pawn key comparisons. `bash calvin/test-java-movegen.sh` passed 978 positions / 3,912 filter records / 54,405 ordered moves. `bash calvin/test-java-see.sh` passed 25,744 moves over 967 positions.
- `bash calvin/test-native.sh` with a temporary synthetic network passed all six perft references, UCI identity/options, 129 SPSA parameters, go-perft, DataDebugger, accumulator/null/repetition/Chess960 diagnostics, five MovePicker fixtures, 107,648 magic blocker subsets and the Java move-generation differential. The script then exceeded the 300-second execution limit while running the separate zero-network `test-java-search.sh`; that final subtest is not claimed as freshly completed.
- Fresh ASan/UBSan build passed start-position perft depth 3 (8,902 nodes), `verifynull`, `verifydraw`, `verifyaccum` and `verify960` with no sanitizer diagnostics.
- Compared with the uploaded Stage 15 source archive, all 62 original Java production files, 26 Java test files, `pom.xml` and `LICENSE` remain byte-identical. No source under `src/` was changed. No official NNUE, temporary synthetic network or compiled binary is included in the packages.

**Stage 15 continuation decision:** the Java effective-draw mismatch is corrected and directly tested. Kiwipete and en-passant exact node-count/search-path parity remain open; full Searcher/ParallelSearcher equivalence, remaining utilities, official NNUE, Android NDK/AArch64, DroidFish/A16 and playing-strength validation also remain outstanding. Calvin is not the final full port; Booot remains on hold.


## Stage 15 continuation — LMR-adjusted depth reuse and non-zero search parity — 15 December 2026

### Root cause and correction

- Extended the Java/C++ search trace to the first remaining Kiwipete depth mismatch. The two implementations entered the same position with the same Zobrist key, ply, alpha-beta window, TT information and static evaluation, but Java entered the full-window PVS search one ply shallower.
- Compared the Java move loop with native `search()`. Java mutates `newDepth` after the LMR deeper/shallower adjustment, uses that adjusted depth for the reduced full-depth null-window re-search, and then reuses the same adjusted `newDepth` for the subsequent full-window PV search. Native C++ had used the adjusted value for the null-window re-search but incorrectly reverted to the original `childDepth` for the full-window PV search.
- Added a per-move `adjustedChildDepth` and now propagate the LMR deeper/shallower adjustment into both re-searches, matching Java's mutable `newDepth` lifetime. This removed the observed off-by-one search call.
- Also aligned a Java `SearchStackEntry` edge case: when its fixed 16-entry capture array is full, the Java `else if` falls through and records the remaining capture in the quiet-history array if that array has capacity. Native move-history bookkeeping now reproduces that exact branch behavior.
- Added `test-java-nonzero-search.sh`. It builds the unchanged Java oracle and native executable, creates the same deterministic non-zero synthetic network as the existing parallel tests in a temporary directory, and compares final completed records at depths 1–6, each root move's node count and the selected best move on seven diagnostic FENs. Java's failed aspiration retry at Kiwipete depth 6 is normalized to the final completed record at that depth.

### Latest non-zero search differential

`bash calvin/test-java-nonzero-search.sh` passed all seven positions. Final completed-iteration score/node records and per-root-move node counts matched exactly:

| Position | Depth 1–6 final records (score cp / nodes) | Root-move nodes | Best move |
|---|---|---:|---|
| Start | `-23/20, 29/60, -16/121, -17/394, 6/957, 1/3306` | 20 matched | `a2a3` |
| Kiwipete | `-7/72, -6/171, 42/507, 29/769, 27/3424, 18/14013` | 48 matched | `e1g1` |
| En-passant endgame | `33/17, 36/72, 27/286, 35/754, 18/1466, 19/3322` | 14 matched | `a5a6` |
| Middlegame | `26/74, -19/331, -13/546, 19/1091, 10/2890, 4/8262` | 46 matched | `c3d5` |
| Promotion and castling | `25/56, -37/586, -31/989, -17/2403, -5/5172, -6/19060` | 6 matched | `b4c5` |
| In-check | `-33/69, 0/262, 0/350, 0/831, -22/1848, -28/3576` | 4 matched | `e8d8` |
| Open-rook castling | `47/43, 42/180, 37/608, 21/1317, 19/2458, 38/5917` | 26 matched | `h1h8` |

Kiwipete Java emits an additional failed aspiration attempt at depth 6 (`27 cp / 6,335 nodes`) before its completed depth-6 record (`18 cp / 14,013 nodes`). The regression compares the final completed record per depth; the extra retry is not treated as a separate completed iteration.

### Fresh regression results

- `bash calvin/test-java-nonzero-search.sh`: PASS; seven positions × six final depth records, all per-depth scores/nodes, all 164 root-move node records and best moves matched.
- `bash calvin/test-java-search.sh`: PASS; eight zero-network mechanics positions, 48 depth results and 171 root-move node totals matched. This verifies the existing zero-network scope only.
- `bash calvin/test-java-hash.sh`: PASS; six Java runtime fixtures / 24 64-bit position, pawn and non-pawn hash values matched.
- `bash calvin/test-java-movegen.sh`: PASS; 978 positions × four filters = 3,912 records / 54,405 emitted ordered moves matched.
- `bash calvin/test-java-see.sh`: PASS; 25,744 legal moves across 967 positions matched exact SEE integer values.
- `bash calvin/test-native.sh` with a temporary deterministic non-zero synthetic network: PASS; six perft references, Calvin 6.1.1 UCI identity/version, 134 options, 129 tunables, go-perft, DataDebugger, accumulator, null-move, repetition, Chess960, five MovePicker fixtures, 107,648 magic-table subsets, Java move-generation differential and zero-network search mechanics differential.
- Fresh ASan/UBSan host build: PASS; start-position perft depth 3 (8,902 nodes), null-move, repetition, Chess960 and NNUE accumulator diagnostics, no sanitizer findings.
- A full `test-java-parallel.sh` run after the change exceeded the 300-second execution limit and is not claimed as a complete pass. Its full parallel-worker/lifecycle suite therefore remains to be rerun independently after this search-depth correction.
- The official `calvin1024_8b.nnue` is absent. The non-zero network above is a deterministic test fixture, not the official model; these search results do not establish official evaluation parity or playing strength.

### Remaining gaps

- Search differential coverage is exact only for the seven tested synthetic-network positions at six completed depths; broaden to many more positions, TT states, search windows, aspiration retries, LMR cases, singular extensions and tunable perturbations.
- Re-run complete Java/C++ Lazy SMP shared-TT, scheduling, stop and result-selection differential against the post-fix binary.
- Complete all 129 tunable perturbation checks, `scoredata` timeout/error/progress parity, complete Pretty output, and remaining SAN/PGN/standalone utility parity.
- Obtain the unchanged official NNUE and verify real evaluation/incremental accumulators; perform Android NDK r27c/API 24 build, AArch64/NEON and any DotProd disassembly checks, DroidFish runtime and Galaxy A16 tests, then paired strength testing.
- The original Java production and test sources, `pom.xml` and `LICENSE` remain unchanged; native files remain flat in `calvin/`. No temporary networks, trace-only instrumentation or compiled binaries are included in the source packages.

**Stage 15 continuation decision:** the two previously observed Kiwipete and en-passant node-count discrepancies are corrected on the seven-position deterministic synthetic-network diagnostic corpus. All tested final depth records, root-move node counts and best moves match. This is bounded differential evidence, not universal search parity or full-port completion. Calvin remains in progress; Booot stays on hold.


## Stage 16 — Lazy SMP lifecycle and shared-TT reset parity — 15 December 2026

### Source-level discrepancy fixed

- The original Java `Engine.newGame()` calls `ParallelSearcher.clearHistory()`. `ParallelSearcher.clearHistory()` clears the shared `TranspositionTable` and each worker's private search/evaluation history before resetting the board to the start position. Native `ucinewgame` previously stopped the active search, reset the board and cleared per-worker histories, but did not clear the shared TT.
- Added a single `clear_parallel_history()` routine that clears the shared TT and all worker histories. The native `ucinewgame` path now calls `reset_new_game()`, which stops the active worker, clears pondering, restores the start position and invokes that shared reset routine.
- Java `Bench.run()` calls `search.clearHistory()` before every benchmark FEN. Native `run_bench_once()` previously cleared only the active Searcher's histories and advanced the TT generation before searching. It now clears the same shared TT and worker history state before every benchmark position, then advances the TT generation once after that position finishes, matching Java’s clear-before-search / birthday-after-search lifecycle.
- Added the UCI diagnostic `verify-newgame`. It inserts and probes a marker TT entry, invokes the exact reset routine used by `ucinewgame`, then verifies the marker is gone and the board is the standard starting position.

### Verification actually run

- `bash calvin/test-java-parallel.sh`: **PASS** after Stage 16 changes. It verified native new-game TT reset; Java/native null-move and effective-repetition semantics; four non-zero synthetic evaluation positions; 48 incremental child evaluations; accumulator refresh/update; Java and C++ Lazy SMP result selection/node aggregation at Threads=2 and 4 on start position and Kiwipete; forced-mate result handling; the four-position non-zero search diagnostic; and Threads=4 stop → bestmove → fresh search → bestmove. The script exits successfully.
- `bash calvin/test-java-nonzero-search.sh`: **PASS** on seven synthetic-network FENs through six completed depths, including exact final score/node records, 164 root-move node counts and best moves.
- `bash calvin/test-java-search.sh`: **PASS** on eight zero-network positions / 48 depth records and root-move node totals. Zero-network results validate covered mechanics only.
- `bash calvin/test-java-hash.sh`: **PASS**, six fixtures / 24 key comparisons.
- `bash calvin/test-java-movegen.sh`: **PASS**, 978 positions, 3,912 filter records and 54,405 ordered moves.
- `bash calvin/test-java-see.sh`: **PASS**, 25,744 legal move SEE values over 967 positions.
- Native checks against a temporary deterministic synthetic network: **PASS** for six perft totals, Calvin 6.1.1 identity, 134 UCI options, 129 tunables, `go perft`, DataDebugger, accumulator, `verify-newgame`, null-move, repetition, Chess960, five MovePicker fixtures and 107,648 magic-table blocker subsets. The full `test-native.sh` wrapper was interrupted by the 20-second command execution cap during its final Java search subtest; that search subtest was run separately and passed.
- Fresh ASan/UBSan build: **PASS** for `verify-newgame` followed by a four-thread depth-6 start-position search, with no AddressSanitizer or UndefinedBehaviorSanitizer diagnostics.
- Warning-clean C++17 host compilation: **PASS** with `-O1 -DNDEBUG -pthread -Wall -Wextra -Wpedantic`.

### Remaining limits

- The parallel tests verify each engine's deepest-worker/later-tie reduction and summed node count, and check native stop/restart. They do not claim deterministic equality of Java and C++ worker schedules, TT interleavings, worker-specific depth or selected move in general multi-thread searches.
- All 129 tunable perturbations, Java `scoredata` timeout/error/progress behavior, full Pretty rendering, and remaining SAN/PGN/standalone utilities remain incomplete or not fully differentially tested.
- The official `calvin1024_8b.nnue` is absent from the input archive. Synthetic network tests do not establish official evaluation or playing strength.
- Android NDK r27c/API 24 compilation, AArch64 instruction/disassembly checks, DroidFish runtime and Galaxy A16 testing remain unperformed.

**Stage 16 decision:** the shared-TT clearing mismatch in `ucinewgame` and `bench` is corrected and tested. The documented bounded parallel lifecycle/reduction checks pass. Calvin remains an incomplete full port; do not move to Booot yet.


## Stage 17 — Java-exposed tunable surface and setter parity — 16 December 2026

### Source inventory correction

- Re-audited the original Java `EngineConfig` declaration list against `EngineConfig.getTunables()` rather than counting field declarations alone. Java declares 129 `Tunable` fields, but `getTunables()` exposes only 128. `AspBetaWideningFactor` is declared with default 135 (range 110–200, step 10) and is used internally, but is absent from the Java-exposed set and therefore is not a UCI option or SPSA row.
- Earlier port stages incorrectly exposed this field as an editable native option and described the exposed tuning surface as 129. The native list now contains exactly the 128 Java-exposed tunables. The internal aspiration beta widening value remains 135, matching the Java default, but is not externally configurable through UCI.
- The resulting exact Java-compatible UCI option count is 133: five built-in options (`Hash`, `Threads`, `Ponder`, `UCI_Chess960`, `Pretty`) plus the 128 entries returned by Java `getTunables()`. The SPSA `params` command likewise reports 128 tunable rows. This supersedes the earlier Stage 16 count of 134 options / 129 exposed tunables; those historical counts were based on declarations rather than the Java API's exposed set.

### Setter behavior correction

- Native UCI tunable parsing now requires a complete integer value rather than accepting a numeric prefix.
- Java treats `-1` as its missing-value sentinel: it reports the missing-value condition and leaves the option unchanged. Native C++ now does the same.
- Java warns when an integer is outside the advertised minimum/maximum but still assigns the value. Native C++ now warns and assigns, rather than clamping or rejecting it.
- Native `verify-tunables` prints the tunable definitions, Java-compatible SPSA representations, SEE values and every valid LMR lookup cell for regression comparison.

### Regression runs

- `bash calvin/test-native.sh <host-binary>`: **PASS**; six perft references, Calvin 6.1.1 identity, 133 UCI options, 128 SPSA entries, `go perft`, DataDebugger, accumulator, new-game TT reset, null-move, effective repetition, Chess960, five MovePicker fixtures, 107,648 magic blocker subsets, 978-position Java move-generation differential, and eight-position zero-network search-mechanics differential.
- `bash calvin/test-java-parallel.sh`: **PASS**; non-zero synthetic static/incremental evaluation checks, Threads=2/4 Java and C++ result-selection/node aggregation on start position and Kiwipete, forced-mate parity, four-position evaluation-dependent search checks, and Threads=4 stop/restart. The test does not claim identical concurrent worker schedules or shared-TT interleavings.
- `bash calvin/test-java-nonzero-search.sh`: **PASS**; seven synthetic-network positions through six completed depths, including all per-depth score/node records, 164 root-move node counts and best moves.

### Test coverage added

- Added `JavaTunableParityDriver.java` and `test-java-tunables.sh`. The Java driver reads the original production `EngineConfig`/`Tunable` API and exposes definitions, SPSA formatting, derived SEE values and LMR table entries. No Java production source is changed.
- Exact metadata comparison passed for all 128 Java-exposed tunables: names, defaults, min/max/step, UCI option surface and SPSA rows.
- Both minimum and maximum were applied for every exposed tunable: 256 boundary updates matched between Java and native state.
- All 126,990 valid derived LMR lookup cells matched: both quiet/capture tables, depths 1–255 and move counts 1–249. Six derived SEE values also matched.
- Out-of-range `LmrBase` values 49 and 101 produced the same warning-and-assignment behavior in both runtimes. The `DynamicPolicyMin=-1` missing-value sentinel also matched and did not change the setting.
- Added `JavaTunableSearchDriver.java` and `test-java-tunable-search.sh`. All 128 Java-exposed tunables were independently perturbed to the boundary opposite their default and compared on Kiwipete at completed depth 6. Final completed depth, score, node count and best move matched for all 128 cases. The Java driver requests one extra internal depth and reports the last completed iteration, matching the Java `SearchLimits`/`ThreadData` depth-counter semantics.

### Remaining gaps

- The 128 definitions, min/max boundaries, full derived LMR table and one-at-a-time search perturbations are covered on the documented fixtures, but arbitrary combinations of all tunables, every intermediate step and all dynamic interactions are not exhaustively tested. The one-at-a-time search stress test uses one Kiwipete position and one opposite-default boundary per parameter.
- Continue broader multi-position search differential after tunable perturbations; finish `scoredata` timeout/error/progress parity, complete Pretty output, and remaining SAN/PGN/standalone utility parity.
- Obtain the unchanged official `calvin1024_8b.nnue` to validate real evaluation and incremental accumulators. The deterministic synthetic network used by tests is not a substitute for the official network.
- Android NDK r27c/API 24 compilation, AArch64/NEON and any DotProd disassembly, DroidFish runtime and Galaxy A16 testing, and paired playing-strength validation remain outstanding.

**Stage 17 decision:** the 128-entry Java-exposed tunable surface, setter semantics, full LMR table, SEE values, 256 min/max updates and 128 one-at-a-time Kiwipete depth-6 search perturbations match Java in the documented tests. The 129 declared-field versus 128 exposed-option distinction is corrected. This is not exhaustive tunable-interaction or multi-position search coverage, official-network validation, or full-port completion. Calvin remains in progress; Booot stays on hold.

## Stage 18 — Standard Algebraic Notation utility — 16 December 2026

### Implementation

- Ported `com.kelseyde.calvin.utils.notation.SAN.fromMove()` to native `move_to_san(Board&, Move)`.
- Preserved Java SAN behavior for piece/pawn notation, captures, en-passant, castling, promotions, source-compatible ambiguity disambiguation, check and checkmate suffixes.
- SAN check detection applies the move temporarily, generates opponent replies when the king is checked, then restores the board using the native undo record.
- Added UCI utility command `san <uci-move>` to convert one legal move, and bare `san` to list every legal move with its SAN string. Illegal requested moves return an informational error.
- Added `JavaSanParityDriver.java` and `test-java-san.sh`, comparing every legal move's SAN against the original Java runtime.

### Verification actually run

- Java/C++ SAN differential: **138 legal moves across seven FENs matched exactly**. Fixtures cover start position, Kiwipete, en-passant, promotion, ambiguous piece moves, castling and check/mate notation.
- `bash calvin/test-native.sh /mnt/data/stage18_work/calvin_stage18_test` with a temporary zero-weight NNUE sidecar: **PASS**. Six perft totals, Calvin 6.1.1 identity, 133 UCI options, 128 SPSA rows, go-perft, DataDebugger, accumulator, new-game TT reset, null move, repetition, Chess960, MovePicker, 107,648 magic blocker subsets, ordered Java move generation and eight-position zero-network search differential all passed. The sidecar was removed after testing.
- `bash calvin/test-java-tunables.sh`: **PASS**; all 128 exposed tunables, 256 boundary updates, 126,990 LMR cells, six SEE values, out-of-range behavior and -1 sentinel.
- `bash calvin/test-java-parallel.sh`: **PASS**; new-game reset, null/repetition semantics, static/incremental synthetic evaluation, Java/C++ worker result-selection and node aggregation at Threads 2/4, forced mate, four-position non-zero search and four-thread stop/restart.
- Warning-clean GCC C++17 build with `-Wall -Wextra -Wpedantic` passed. SAN tests use a temporary deterministic zero-weight network only to satisfy executable startup; no evaluation or playing-strength conclusion follows.

### Remaining gaps

- Full Java `PGN.toPGN(Board)` history export is not yet implemented natively.
- Full Java `Pretty` banner and formatted search-info output are not yet implemented; only the toggle exists.
- `scoredata` 15-second partition-future timeout/error/progress parity remains incomplete.
- Additional SAN coverage beyond the seven-position corpus is desirable; the Java source's disambiguation behavior is deliberately preserved, including its existing source-level behavior.
- Official `calvin1024_8b.nnue` remains absent. Official-network parity, Android NDK r27c/API24 build, AArch64 verification, DroidFish/Galaxy A16 runtime and playing-strength comparison remain outstanding.

**Stage 18 decision:** SAN conversion is implemented and exactly matched the Java runtime on the recorded 138-move corpus. PGN, Pretty, scorer lifecycle and device/network validation remain open. Calvin is not yet a full port; Booot remains on hold.


## Stage 19 — PGN serialization and reversible game-history tracking — 16 December 2026

### Source inspection and compatibility decision

- Inspected the original `src/main/java/com/kelseyde/calvin/utils/notation/PGN.java`, `Board.java`, `Move.java`, `SAN.java`, and `FEN.java`. `Board.makeMove()` writes the chronological move at `moves[ply++]`; `getMoves()` returns the entire capacity-sized array (initially 256 entries), while `getPly()` reports the played prefix.
- The original Java `PGN.toPGN()` applies `Collections.reverse(Arrays.asList(board.getMoves()))` and then iterates the entire array. This reverses the chronological history and places the unused null slots at the front. The serializer is therefore defective for ordinary histories; no Java production/test call site in the checked source invokes it.
- Native code implements the intended output rather than the broken array operation: actual played moves are serialized in their original order. The test oracle deliberately uses unchanged Java `Board`, `MoveGenerator` and `SAN` production code to independently construct the expected movetext. It does **not** assert that the broken Java `PGN.toPGN()` method passed.

### Native implementation

- Added `Board::move_history` and `Board::history_start_fen`. Start-position/FEN initialization clears the move stack and records the initial FEN.
- Every non-null `do_move()` pushes the move; matching `undo_move()` pops it. Search, perft and SAN use the same make/unmake path, so temporary branches unwind and do not remain in the exported game. Null moves do not enter the PGN history.
- Added `board_to_pgn(const Board&)` and UCI command `pgn`. It reconstructs the initial board, validates each recorded move against legal moves, generates SAN before applying each move, and prints the seven default tags from the Java source.
- Non-standard initial FENs are represented using `[SetUp "1"]` and `[FEN "..."]`; black-to-move FENs preserve the starting full-move number and use `N...` on the first black move. Standard startpos output keeps the original seven-tag format and trailing movetext space.
- Updated `help`, `README.md`, and `CHANGELOG.txt`. PGN parity is a standalone suite so the general wrapper does not incur another full Java compile.

### Verification actually run

- Warning-clean host compile: `g++ -std=c++17 -O1 -DNDEBUG -pthread -Wall -Wextra -Wpedantic calvin/calvin.cpp` — **PASS**.
- `bash calvin/test-java-pgn.sh` — **PASS**; byte-exact Java Board/SAN oracle match on six fixtures: eight-ply opening (after SAN, perft and search), white and black castling, en passant, promotion, an empty start position, and a black-to-move FEN at fullmove 42.
- `bash calvin/test-java-san.sh` — **PASS**; 138 legal moves over seven fixtures.
- `bash calvin/test-native.sh <host-binary>` with a temporary zero-weight NNUE sidecar — **PASS**; six perft totals, Calvin 6.1.1 identity, 133 UCI options, 128 SPSA rows, `go perft`, DataDebugger, accumulator, new-game reset, null/repetition, Chess960, MovePicker, 107,648 magic subsets, 978-position/3,912-filter ordered Java movegen differential and eight-position/48-depth zero-network search mechanics differential. The synthetic net is only a startup fixture; it is not official evaluation validation.
- `bash calvin/test-java-tunables.sh` — **PASS**; all 128 exposed tunables, 256 min/max updates, six SEE values, 126,990 LMR cells and setter semantics. `bash calvin/test-java-parallel.sh` — **PASS**; new-game reset, null/repetition, synthetic static/incremental evaluation, Java/C++ Threads=2/4 reduction checks, forced mate and four-thread stop/restart. A separate rerun of `test-java-tunable-search.sh` was stopped by its 240-second cap after 80/128 cases, so that rerun is **incomplete**; Stage 17's earlier completed standalone pass remains documented there.

### Remaining limitations

- The PGN test covers six deterministic sequences, not all possible game histories, Chess960 export variants, very long games, adjudicated result tags, comments or clock annotations. Result and player/event metadata remain the Java defaults (`*` / `?`).
- The native exporter validates that the recorded line can be replayed from its saved initial FEN. It does not make the original Java `PGN.toPGN()` implementation functional; that upstream Java defect remains untouched to preserve original sources.
- Full Pretty banner/search-info rendering, Java `scoredata` 15-second future timeout/error/progress/resume behavior, wider multi-position search parity, and arbitrary tunable interactions remain open.
- The official `calvin1024_8b.nnue` is absent. Android NDK r27c/API24, AArch64 NEON/disassembly, DroidFish runtime, Samsung Galaxy A16 performance and paired strength validation are still outstanding.

**Stage 19 decision:** native PGN export and move-history lifecycle are implemented and matched the Java Board/SAN notation oracle on the six documented fixtures. This closes the basic PGN serialization gap for the tested normal/FEN-started UCI game flows; it is not full PGN feature coverage or full-port completion. Calvin remains in progress and Booot remains on hold.


## Stage 20 — Java Pretty console output — 16 December 2026

### Implementation

- Ported the original `com.kelseyde.calvin.uci.Pretty.BANNER` and `printEngineInfo()` output, including its leading/trailing blank lines, colored engine metadata, source URL and highlighted `help` instruction.
- Ported `Pretty.writeSearchInfo()` exactly: depth and seldepth colors/widths; signed two-decimal centipawn output or mate-distance notation; time, abbreviated node count, abbreviated NPS, hash percentage; PV spacing and italic ANSI delimiters. Source-specific score padding (where the sign is outside the width calculation) is preserved.
- Native startup now detects whether stdin and stdout are terminals and enables Pretty mode for interactive console sessions. Like Java `handleUCI()`, the `uci` command disables Pretty mode after advertising the option. The setoption and `pretty` toggle paths update the shared output flag read by the searcher.
- Matched Java's integer NPS calculation order (`nodes / milliseconds`, then multiply by 1000) in both Pretty and regular UCI search-info formatting.
- Added native diagnostic `verify-pretty` and Java oracle `JavaPrettyParityDriver.java`; added `test-java-pretty.sh`. The Java source tree and original `Pretty.java` remain unchanged.

### Verification actually run

- Warning-clean host build: `g++ -std=c++17 -O1 -DNDEBUG -pthread -Wall -Wextra -Wpedantic calvin/calvin.cpp` — **PASS**.
- `bash calvin/test-java-pretty.sh` — **PASS**; exact match for the banner and complete engine-info block, plus five search-info fixtures covering positive/negative/zero scores, both mate signs, empty/non-empty PVs, and width/hashfull formatting.
- Real native UCI search with `Pretty` enabled: `go depth 4` emitted three completed ANSI rows (depths 1–3) plus `bestmove`, with no `info depth` rows. A separate sequence enabled Pretty then sent `uci`; the subsequent search returned ordinary `info depth` rows, confirming the Java-compatible reset.
- `bash calvin/test-native.sh /mnt/data/stage20_work/calvin_stage20_test` — **PASS** with a temporary zero-weight startup sidecar. Six perft values, identity/options, 128 SPSA parameters, DataDebugger, accumulator, new-game reset, null/repetition, Chess960, MovePicker, 107,648 magic blocker subsets, 978-position / 3,912-filter ordered movegen, and eight-position / 48-depth zero-network search-mechanics comparison passed. This synthetic sidecar validates mechanics only, not evaluation or strength.
- `bash calvin/test-java-pgn.sh` — **PASS**, six exact fixtures. `bash calvin/test-java-san.sh` — **PASS**, 138 legal moves across seven fixtures.
- ASan/UBSan native build and smoke test including SAN, PGN export/history, perft and Pretty diagnostics — **PASS**, no sanitizer diagnostics.
- An attempted parallel batch of additional regression reruns exceeded the execution limit. The interrupted reruns are not claimed as passes; Stage 20's documented successful native/Pretty/PGN/SAN runs were completed separately.

### Remaining limitations

- `TrainingDataScorer.logDatascoreInfo()` and `logProgress()` have separate Pretty-mode summaries; their colored formatting and progress/ETA calculations are not yet ported. The native `scoredata` workers also still join rather than implementing Java's 15-second per-future timeout and associated failure propagation.
- Native Pretty mode has been checked against the original Java formatter on deterministic fixtures, but automatic terminal detection/console rendering has not been exercised on Android.
- The official `calvin1024_8b.nnue` is absent. No official-network evaluation or incremental parity, Android NDK r27c/API24 build, AArch64 instruction verification, DroidFish runtime, Samsung Galaxy A16 performance or paired strength result is claimed. Wider Java search/SMP parity and arbitrary tunable interactions remain open.

**Stage 20 decision:** the Java startup banner, engine-information block and iterative search-info Pretty renderer are implemented and matched exactly on the documented fixtures. This closes that console-rendering slice, not the scorer's Pretty output or the full port. Calvin remains in progress; Booot stays on hold.


## Stage 21 — TrainingDataScorer timeout, error and Pretty progress — 17 December 2026

### Implementation

- Ported `TrainingDataScorer.logDatascoreInfo()` standard and Pretty summaries, including Java's ANSI colors, labels, option values and line structure.
- Ported `logProgress()` fields: total positions including resume offset, positions since resume, scored/excluded totals, elapsed Java-style `Duration`, rounded positions/second, remaining positions and estimated remaining `Duration`.
- Preserved Java's progress timing: progress is emitted only when the next input row is available after at least one successfully scored row and the previous full batch has been cleared.
- Replaced unbounded thread joins with one future per partition and sequential 15-second `wait_for` calls, matching Java's per-future timeout contract. Partition exceptions are carried through futures and wrapped with partition/batch context.
- On timeout or partition failure, set a shared cancellation flag, signal all search workers to stop, join every launched worker before restoring tunables/output state, and do not write a partial batch.
- Search-time exceptions are reported as `info error scoring fen ...` and excluded, matching Java's local search exception handling. Output stream write/flush failures now propagate as a scoredata error.
- Added `CALVIN_SCOREDATA_TIMEOUT_SECONDS`, defaulting to 15; the non-default value is only used by a separately compiled test binary to exercise the timeout branch deterministically. Production builds retain 15 seconds.
- Added `test-scoredata.sh` to create temporary test data/network fixtures, run a full 10,000-row batch, check Pretty summary/progress and output, check partition failure propagation, and exercise accelerated timeout cancellation. No synthetic network is packaged.

### Verification actually run

- Warning-clean C++17 production build with `-Wall -Wextra -Wpedantic` — **PASS**.
- `bash calvin/test-scoredata.sh` — **PASS**:
  - Pretty start summary and progress/ETA fields emitted; one valid quiet start-position row was scored and 9,999 prefiltered rows excluded.
  - Malformed partition row propagated through the future as a batch error; no partial-batch output was written.
  - Test-only immediate timeout branch cancelled and joined all workers; no partial-batch output was written. This validates the timeout/cancellation branch, not an actual 15-second wall-clock overrun.
- Peak RSS for the 20-worker/64-MB-per-worker scoredata run was approximately 1.38 GB; it remains an offline desktop utility, not an A16-friendly command.
- `bash calvin/test-native.sh <production-binary>` — **PASS** with a temporary zero-weight NNUE sidecar: six perft references, Calvin 6.1.1 identity, 133 UCI options, 128 SPSA parameters, DataDebugger, accumulator, new-game reset, null/repetition, Chess960, MovePicker, 107,648 magic subsets, 978-position/3,912-filter Java movegen differential and eight-position/48-depth zero-network search-mechanics differential.
- `bash calvin/test-java-pretty.sh` — **PASS**; Java/native Pretty output fixtures and live UCI rendering.
- `bash calvin/test-java-pgn.sh` — **PASS**, six exact fixtures.
- `bash calvin/test-java-san.sh` — **PASS**, 138 legal moves across seven fixtures.
- `bash calvin/test-java-parallel.sh` was attempted but exceeded the 300-second execution limit; it is **not** claimed as a Stage 21 pass. Earlier completed Stage 16/17 parallel results remain in their original stage records.
- The temporary zero-weight sidecar and test executables are excluded from the deliverables. The original Java source tree, Maven build files and license are unchanged.

### Remaining limitations

- The accelerated timeout test exercises the cancellation branch with a negative test-only timeout; a genuine 15-second overrun has not been forced end-to-end. The production timeout constant remains 15 seconds.
- Resume-offset and long-duration progress/ETA calculations are ported from the inspected Java source but do not yet have a full Java-vs-native runtime oracle over multiple real batches.
- Java's exception message embeds stack traces and causes; native reports the same partition/batch failure structure and root message, but not Java stack-trace text.
- Official `calvin1024_8b.nnue` is absent. No official-network evaluation, Android NDK r27c/API24 build, AArch64 disassembly, DroidFish/Galaxy A16 runtime, or playing-strength equivalence is claimed.

**Stage 21 decision:** the native scorer now implements the Java 15-second per-future timeout contract, cancellation/join behavior, partition/batch error propagation, standard/Pretty start summaries and progress/ETA output for the tested cases. This closes the previously listed basic scoredata timeout/error/Pretty-progress implementation gap, but broader resume/time-based differential coverage remains. Calvin is still in progress; Booot remains on hold.

## Stage 22 — Java Bench timing and aggregate NPS parity — 17 December 2026

### Source finding and correction

- Re-inspected `src/main/java/com/kelseyde/calvin/utils/Bench.java` and the native `run_bench_once()` path.
- The native implementation already carried the exact 50-FEN corpus, depth-10 target, one-thread setting, per-position `clearHistory()` equivalent, and three-pass startup policy. The corpus is now guarded by an automated exact-order comparison against the Java source.
- Found two measurable timing differences: native previously timed the entire loop (including FEN setup, history clearing and TT aging), while Java accumulates only the duration of each `Search.search()` call; native also multiplied before integer division, while Java calculates `(nodes / time) * 1000`.
- Native now accumulates the per-search millisecond durations only and preserves Java's integer division order for aggregate NPS. The UCI `bench` command remains a single pass; command-line `bench` retains two discarded warm-up passes and reports the third.

### Verification actually run

- `bash calvin/test-java-bench.sh` — **PASS**; exact 50-FEN corpus match and source-contract checks for depth 10, one thread, history clearing, three-pass startup, search-only timing and integer NPS order.
- Warning-clean C++17 host build with `-Wall -Wextra -Wpedantic` — **PASS**.
- A real 50-position depth-10 run was **not** performed. The source archive does not contain the official `calvin1024_8b.nnue`; a zero-weight fixture would produce meaningless benchmark NPS and is not used for a performance claim.
- Original Java source, Maven build files, license and engine identity were not changed.

**Stage 22 decision:** the identified Bench timing and aggregate-NPS semantic differences are corrected and guarded by a source-driven regression. Runtime performance remains unverified until the official network is supplied. This stage does not close the wider search-parity, official-network, Android or device-validation gaps.


## Stage 23 — Java DataDebugger parsing and batch semantics — 17 December 2026

### Source findings and corrections

- Re-inspected the unchanged `src/main/java/com/kelseyde/calvin/utils/train/DataDebugger.java`.
- Native parsing now follows Java `String.split("\\|")` behavior for trailing empty fields and consumes only fields 0, 1 and 2; additional pipe-separated fields do not become part of the result field.
- Score parsing now requires a complete, valid signed 32-bit integer, matching `Integer.parseInt()` rather than accepting a numeric prefix. Whitespace trimming and case-insensitive result checks are preserved.
- The `Math.abs(Integer.MIN_VALUE)` Java overflow edge case is reproduced without invoking C++ signed-overflow undefined behavior.
- Preserved append mode, the 10,000-accepted-row batch write, and the original Java behavior of **not flushing the final partial batch**. This is a source-compatibility behavior, not an endorsement of that data-loss risk in a new utility.
- Added `calvin/test-java-data-debugger.sh`, which checks the Java source contract and exercises 10,000-row flushing, append behavior, extra fields, trailing empty fields, strict integer parsing, both filters, `Integer.MIN_VALUE`, malformed input and final partial-batch behavior.

### Verification

- `bash calvin/test-java-data-debugger.sh` — **PASS**; warning-clean C++17 executable and all DataDebugger cases.
- `bash calvin/test-java-bench.sh` — **PASS**; includes the Stage 22 Bench source-contract checks and scoredata regression.
- `bash calvin/test-scoredata.sh` — **PASS**; Pretty summary/progress, partition error and accelerated timeout branch.
- `bash calvin/test-java-movegen.sh` — **PASS**; 978 positions × 4 filters, 3,912 identical records and 54,405 emitted moves.
- `bash calvin/test-java-see.sh` — **PASS**; 25,744 legal moves across 967 positions.
- `bash calvin/test-java-search.sh` — **PASS**; 8 positions, 48 depth results and root-move node counts with the documented zero-weight mechanics fixture.
- `bash calvin/test-java-san.sh` — **PASS**; 138 legal moves across 7 fixtures.
- `bash calvin/test-java-pgn.sh` — **PASS**; all 6 PGN fixtures.
- `bash calvin/test-java-pretty.sh` — **PASS**; Java/native banner, engine-info and search-info formatting plus live UCI behavior.
- `bash calvin/test-java-parallel.sh` — **not rerun**; the Stage 21 attempt exceeded the 300-second execution limit.
- Official NNUE performance/strength tests and Android/device tests remain unavailable; no synthetic-network performance claim is made.

**Stage 23 decision:** the DataDebugger differences identified against the Java source are corrected and covered by executable regression cases. Calvin remains incomplete; official NNUE, broader search/parallel parity, Android/AArch64 and DroidFish/Galaxy A16 validation remain open. Booot remains on hold.


## Stage 24 — Java FEN parser acceptance parity — 17 December 2026

### Source findings and corrections

- Re-inspected the unchanged `src/main/java/com/kelseyde/calvin/utils/notation/FEN.java` and its `FENTest.java` fixtures.
- Replaced permissive stream tokenization in native `Board::set_fen()` with Java-compatible literal-single-space field splitting, including Java's removal of trailing empty fields and preservation of interior empty fields.
- Added the source parser's 4–6 field count, eight-rank and eight-square validation, consecutive-digit rejection, allowed piece alphabet, exactly-one-white-and-black-king checks, turn validation, castling-token grammar, en-passant file/rank grammar and strict non-negative signed-32-bit counter parsing.
- Matched Java's optional halfmove/fullmove defaults of zero. In particular, a missing fullmove field no longer silently becomes one.
- Matched Java's castling parsing behavior: KQkq selects the outermost rook on the corresponding home rank; Shredder file letters are recorded as rook origins without adding a rook-presence validation that the Java parser does not perform. The Java castling regex's empty-string acceptance is also preserved.
- The parser continues to store only the en-passant file and derive its internal rank from side-to-move, as established in the earlier move-generation port.
- Added `JavaFenParityDriver.java`, `java-fen-differential.cpp`, `fen-reference-corpus.txt` and `test-java-fen.sh`. The test includes targeted valid/invalid cases and appends every FEN from the original `perft_suite.epd`.
- Added the FEN differential to `test-native.sh` when a JDK is available.

### Verification actually run

- `bash calvin/test-java-fen.sh` — **PASS**; 162 Java/C++ accept/reject results matched exactly: 135 accepted, 27 rejected, including all 126 perft-suite FENs.
- A separate expanded comparison of the same 162 fixtures also matched before the corpus was integrated into the script.
- Warning-clean production C++17 build with `-Wall -Wextra -Wpedantic` — **PASS**.
- ASan + UBSan FEN parser adapter over all 162 fixtures — **PASS**, no sanitizer diagnostics.
- `bash calvin/test-java-movegen.sh` — **PASS**; 978 positions × 4 filters, 3,912 identical records and 54,405 moves.
- `bash calvin/test-java-hash.sh` — **PASS**; all four 64-bit hash values matched on six root positions.
- `bash calvin/test-java-san.sh` — **PASS**; 138 legal moves across seven fixtures.
- `bash calvin/test-java-pgn.sh` — **PASS**; all six fixtures matched exactly. It was rerun separately after a combined test batch exceeded its execution limit.
- `test-native.sh` was syntax-checked but not run end-to-end in this stage; its production engine test requires a supplied NNUE sidecar.

### Limits and completion decision

This stage establishes FEN parser accept/reject parity for the documented 162-position corpus. It does not establish exhaustive FEN parser equivalence for every possible string, complete FEN object/serialization parity, or complete `FEN.fromBoard()` behavior. Search parity, official NNUE, Android/AArch64, DroidFish/Galaxy A16 and strength validation remain open. Calvin is still incomplete; Booot remains on hold.


## Stage 25 — Java FEN.fromBoard() UCI-output parity — 17 December 2026

### Source finding and correction

- Re-inspected the unchanged `FEN.fromBoard(Board)` implementation and `UCI.handleFen()`. The Java `fen` command serializes the current board through `FEN.fromBoard()`, which derives the full-move field from `Board.getPly()` (`1 + ply / 2`) rather than preserving the full-move number parsed from the root FEN.
- Java also derives the en-passant target rank from side-to-move in `toEnPassantSquare()`: rank 3 when White is to move and rank 6 when Black is to move. This is the source's observable conversion behavior, even where it differs from conventional FEN target-rank expectations.
- Added `Board::fen_for_uci()` and routed the native `fen` command through it. The existing `Board::fen()` remains unchanged for internal history-start-FEN and PGN preservation; the compatibility behavior is confined to the public UCI FEN output.
- Added `JavaFenRoundTripParityDriver.java`, `java-fen-roundtrip-differential.cpp`, `fen-roundtrip-reference-corpus.txt` and `test-java-fen-roundtrip.sh`. Integrated the new differential into `test-native.sh` when a JDK is available.

### Verification actually run

- `bash calvin/test-java-fen-roundtrip.sh` — **PASS**; 9 Java/native FEN.fromBoard output fixtures, including root FENs with non-default full-move numbers, one/two/four played plies, black-to-move roots, en-passant states and a middlegame. The initial run exposed en-passant rank mismatches; after the correction all 9 records matched byte-for-byte.
- `bash calvin/test-java-fen.sh` — **PASS**; 162 parser acceptance fixtures, 135 accepted and 27 rejected identically.
- `bash calvin/test-java-pgn.sh` — **PASS**; all 6 PGN fixtures matched exactly, confirming that internal history-start-FEN preservation was not changed by the UCI serialization adjustment.
- `bash calvin/test-java-movegen.sh` — **PASS**; 978 positions × 4 filters, 3,912 identical result records and 54,405 emitted moves.
- The round-trip adapter compiled with `-Wall -Wextra -Wpedantic`; no compiler warnings beyond the Java incubator-module notices.

### Limits and completion decision

This closes the identified Java `FEN.fromBoard()` behavior for the public UCI `fen` command on the 9 documented fixtures. It does not establish exhaustive serialization parity across every board state or all Chess960 edge cases. Search/parallel-search parity, official NNUE validation, Android/AArch64, DroidFish/Galaxy A16 and playing-strength validation remain open. Calvin remains incomplete; Booot remains on hold.


## Stage 26 — Java Perft utility output parity — 17 December 2026

### Source findings and corrections

- Re-inspected the unchanged `utils/Perft.java` and `Engine.go()` call path. Java `go perft` emits a root divide only when depth is greater than one; at depth one it emits only `Nodes searched: <legal-root-move-count>`.
- Java root divide rows are sorted lexicographically by `Move.toUCI()`. Native already sorted rows, but incorrectly emitted one row per root move at depth one.
- Removed the native hard cap at depth 10. Java's `GoCommand.isPerft()` accepts any positive parsed integer; the native UCI perft path now does not silently clamp larger positive depths. Non-positive depths are rejected by the native perft helper.
- Added `JavaPerftParityDriver.java` and `test-java-perft.sh`; integrated the differential into `test-native.sh`. The test uses a temporary zero-weight NNUE fixture solely because Java UCI output initialization constructs the searcher; perft itself does not invoke evaluation.

### Verification actually run

- `bash calvin/test-java-perft.sh` — **PASS**; exact Java/native output on 15 cases: five positions (start, Kiwipete, en-passant endgame, promotion/castling, Chess960 rook-origin castling) at depths 1, 2 and 3.
- Depth-one output was verified to contain only the total line; depths two and three matched every sorted root-move divide row and total byte-for-byte.
- Known totals include start position depth 3 = 8,902; Kiwipete depth 3 = 97,862; en-passant endgame depth 3 = 2,812; promotion/castling depth 3 = 9,467.
- C++17 build completed with `-Wall -Wextra -Wpedantic`; no C++ warnings. Java emitted only the expected incubator-module notices.

### Limits and completion decision

This closes the tested `go perft` output and root-divide behavior. The 15-case corpus is not exhaustive and does not establish all perft-depth performance characteristics. Search/parallel-search parity, official NNUE validation, Android/AArch64 build and device testing remain open. Calvin is not yet a complete port; Booot remains on hold.


## Stage 27 — UCI command and option parsing parity

The native command handler now lowercases only the command verb, matching `UCICommandType.parse()`; argument labels and tunable names remain exact/case-sensitive. Numeric parsing for go limits now requires a complete signed 32-bit integer rather than accepting a `std::stoi` numeric prefix. `perft`, `movetime`, `nodes` and `depth` activate only for positive values, consistent with the Java `GoCommand` predicates and `SearchLimits` checks.

`position` now follows the Java parser's token-label precedence: `startpos` wins if present, otherwise the FEN starts after the first `fen` label and ends before the first `moves` label; the move list starts after the first `moves` label. If neither position selector exists, native reports the Java-style invalid-position message and resets to start position.

Built-in option names are exact/case-sensitive. Boolean values match `Boolean.parseBoolean` (`true`, case-insensitive, is the only true value); numeric `1` is false. Tunable values require complete integer parsing, and parsed `-1` is treated as the Java missing-value sentinel. The native handler also now reports unknown commands, supports Java's `dont` barbeque easter egg, and prints the source Java help text.

Run `bash calvin/test-java-uci-command.sh` for Java `UCICommand` parser expectations and native end-to-end command checks. This is bounded behavior coverage, not complete UCI byte-for-byte equivalence: native errors do not reproduce Java stack traces. The temporary zero-weight network in this script is startup-only and does not validate NNUE output or playing strength.


## Stage 28 — Java UCI literal-space tokenization parity — 17 December 2026

The native command tokenizer now matches the original `UCICommand.parse()` sequence for the tested cases: Java `String.trim()` semantics (remove leading/trailing characters <= U+0020), followed by `String.split(" ")` on one literal space. Interior empty tokens are preserved, trailing empty tokens are discarded, and embedded tabs are not treated as separators. This also means a fully trimmed empty line yields Java's single empty token rather than an empty token vector.

`test-java-uci-command.sh` now checks repeated spaces, empty label values, embedded tabs, leading/trailing control characters and native command dispatch. It passed with a warning-enabled C++17 build. The temporary all-zero network only permits process startup; it does not test NNUE evaluation. Native exception/error output still does not reproduce Java stack traces. Search/parallel-search parity, official NNUE validation, Android/AArch64 and device/strength testing remain open; Calvin remains incomplete and Booot remains on hold.

## Stage 29 — UCI command-level exception isolation — 17 December 2026

Java's `UCICommandType.CommandConsumer.accept()` catches exceptions around each command execution, writes `info error error processing command` with the exception message and stack trace, and then allows the scanner loop to continue with the next input line. Native command dispatch previously had no equivalent outer command boundary, so an exception escaping a command could terminate the UCI process.

Native dispatch now wraps `command_impl()` in a per-command `try/catch`. `std::exception::what()` is reported after the same UCI error prefix; unknown exceptions receive a stable fallback. A test-only `CALVIN_TESTING` command deliberately throws, and the extended UCI regression confirms the error is emitted and the next `isready` is still handled. The test-only injection branch is excluded from ordinary builds.

This ports the command isolation/lifecycle behavior, not Java's stack trace text or exception class names. The regression uses a temporary zero-weight network only for startup. Official NNUE evaluation, full Searcher/Lazy SMP parity, Android/AArch64, DroidFish and Galaxy A16 testing remain open. Calvin is not complete; Booot remains on hold.

## Stage 30 — UCI stop and shutdown lifecycle parity

The original Java `UCI.handleStop()` does not wait for the search future. It clears `config.pondering` and sets `config.searchCancelled`, allowing the UCI scanner loop to process the next command while the search task unwinds. Java `handleQuit()` calls `Engine.gameOver()` (which cancels active thinking) and then exits.

Native `stop` previously called `finish_search()`, synchronously joining the search thread before returning to the command loop. It now mirrors Java's non-blocking stop signal by clearing the pondering flag and setting the shared stop atomic. Search-thread joining remains synchronous before commands that mutate shared board/searcher state and before `quit`, so native worker resources are reclaimed and no command races the active search's board state.

`test-java-uci-command.sh` now adds a `go infinite` → `stop` → `isready` → `quit` smoke test. It requires `readyok` and a final `bestmove`, with a 30-second process timeout. This is a lifecycle/control-flow test using a temporary zero-weight startup network, not an NNUE or strength test. It does not prove exact Java executor scheduling or interrupt semantics.

## Stage 31 — UCI stop/ponder/restart lifecycle regression — 17 December 2026

Extended the native UCI lifecycle regression beyond the Stage 30 `go infinite` → `stop` → `isready` → `quit` case. The test now covers repeated `stop` signals, `go ponder infinite` → `ponderhit` → `isready` → `stop` → `quit`, and a stopped infinite search followed by a replacement depth-1 search. The checks require the command loop to remain responsive, each active search to publish its `bestmove`, and the replacement search to run with a fresh stop flag after the previous worker is joined.

`bash calvin/test-java-uci-command.sh` passed all parser/dispatch checks, exception-isolation checks, and the three lifecycle scenarios. This is native lifecycle/control-flow coverage using the script's temporary zero-weight NNUE startup fixture; it does not establish Java/C++ executor scheduling equivalence, official-network evaluation, exact search parity, or playing strength. Hash/Threads changes during an active search remain serialized by joining the native worker before mutating shared searcher state; this is an intentional safety boundary, not a claim that concurrent Java setter behavior is identical.


## Stage 32 — Java SCReLU arithmetic parity — 17 December 2026

The Java `Screlu.forward()` uses `ShortVector.mul()` to multiply clipped 0..255 activations by signed-short output weights. That intermediate is a signed 16-bit value and therefore wraps before it is widened and multiplied by the activation again. The native evaluator previously evaluated the algebraic expression at wider precision, which did not reproduce Java overflow behavior. Native evaluation also applied a final ±20,000 clamp that Java's `Screlu.forward()` does not perform.

The scalar and ARM NEON implementations now reproduce the signed-short intermediate. The reduction and subsequent scaling use Java-compatible 32-bit wraparound and truncating integer division, and the final score is no longer clamped. `test-java-screlu.sh` builds two deterministic adversarial networks: one forces a signed-short overflow and yields -244 cp on the tested Java runtime; the other produces +34,962 cp, proving the no-clamp behavior. Java and native matched both outputs on start position and Kiwipete.

`test-java-parallel.sh` also passed after the evaluator change: synthetic full-refresh evaluation on four positions, 48 incremental child evaluations, native accumulator refresh/update verification, Java and native Lazy SMP result-reduction invariants at Threads=2/4, forced-mate parity, and all four non-zero synthetic evaluation-dependent search diagnostics. These tests use synthetic data only. The official `calvin1024_8b.nnue` is not present, and no official-network parity, Android/AArch64 execution, or strength result is claimed.


## Stage 33 — multi-ply NNUE accumulator stack verification

The Stage 32 SCReLU arithmetic correction is now complemented by a deterministic multi-ply accumulator test. Native `verifyaccum-sequences` runs legal move sequences from seven fixtures, carries each incremental accumulator forward, compares both perspectives against a full rebuild at every ply, compares the corresponding forward evaluation, and then reverses the complete move stack while checking that board state and accumulator state return to the root.

`test-java-accum-sequences.sh` creates a deterministic non-zero synthetic network (weights in a bounded signed range), compiles with `-Wall -Wextra -Wpedantic`, and runs the diagnostic. The recorded run passed 480 legal plies and 480 reverse-unmake steps across standard, tactical, en-passant, promotion/castling and Chess960 fixture positions. This is a native incremental-versus-refresh consistency test; it is not a direct Java runtime accumulator-vector comparison. The Stage 32 Java/native SCReLU overflow/no-clamp differential was rerun and passed (-244 cp and +34,962 cp).

The official network remains absent. No official NNUE parity, Android NDK/AArch64 execution, DroidFish runtime or device-strength result is claimed.


## Stage 34 — exhaustive NNUE feature-index mapping

Java `Feature.index()` was compared directly with the native production `feature_index()` function. A Java oracle enumerates every piece type (6), square (64), piece colour (2), perspective (2), and mirror state (2), producing 3,072 records. The debug-only native `featuremap` command emits the corresponding production mapping. `test-java-feature-index.sh` compared the complete output byte-for-byte and passed all 3,072 combinations. Both native and Java compilation succeeded; native C++ compilation used `-Wall -Wextra -Wpedantic`.

This closes the tested arithmetic feature-index mapping. It does not yet prove Java/native parity for NNUE king-bucket selection, mirror/bucket transition detection, bucket-cache reuse, full refresh ordering, official network loading, or actual network evaluation.


## Stage 35 — NNUE king-bucket and mirror transition parity

The native NNUE now centralizes king-state interpretation in `nnue_king_mirror()`, `nnue_king_bucket()`, and `nnue_king_refresh_required()`. Both `rebuild_perspective()` and `update_accumulator()` use these production helpers, so the full-refresh decision and bucket selection exercised by diagnostics are the same helpers used during evaluation. Debug-only `kingstate` and `kingtransitions` commands expose the mapping.

`JavaKingStateParityDriver.java` derives its oracle from the original `NNUE.shouldMirror()` and `NNUE.kingBucket()` rules, including rank-flipping the black perspective before indexing the eight-bucket table. `test-java-king-state.sh` compiled the unchanged Java production sources and the native engine with `-Wall -Wextra -Wpedantic`, then compared output byte-for-byte: 128 king states (64 squares × 2 perspectives) and 8,192 transitions (64 origins × 64 destinations × 2 perspectives) matched. This proves the king bucket/mirror mapping and refresh predicate for every square pair. It does not test Finny/input-bucket cache reuse, complete Java `NNUE.makeMove()` update fusion against native accumulator vectors, or the official network. Chess960 overlap behavior still requires end-to-end accumulator transition fixtures.

## Stage 36 — NNUE input-bucket cache (Finny table) parity

The original Java `InputBucketCache` maintains one cached accumulator and board signature for each side-to-move perspective, horizontal-mirror state, and king bucket. During a full refresh it starts from the cached feature vector (or input biases on a cold entry), computes piece-type/colour bitboard additions and removals, applies the corresponding bucket weights, then stores the new board signature and accumulator.

Native `rebuild_perspective()` now uses an equivalent thread-local 2 × 2 × 8 cache. Thread-local ownership is deliberate: Java's cache belongs to each NNUE/search-worker instance, while the native search uses Lazy-SMP worker threads. Cache entries retain six piece-type bitboards, white/black occupancy bitboards, and the 1024-element accumulator. A refresh diffs each piece-type bitboard intersected with its colour occupancy against the cached signature and applies additions/removals using the production feature-index and modular 16-bit accumulator arithmetic. The uncached rebuild remains available as an independent verification oracle.

`verifybucketcache` resets the thread-local cache, revisits six fixtures in forward and reverse order to exercise cold fills and reuse across perspective/mirror/bucket entries, and compares each cached result with an uncached full rebuild. `test-native-input-bucket-cache.sh` uses a deterministic non-zero synthetic network, compiles with `-Wall -Wextra -Wpedantic`, and runs the cache and multi-ply accumulator checks. The focused run passed 24 cached-versus-uncached comparisons and the existing 480-ply/480-undo regression. This validates native cache mechanics against a full-refresh oracle; it is not yet a direct Java-vs-native accumulator-vector comparison, and no official-network performance claim is made.


## Stage 37 — fused NNUE accumulator update forms

Java `Accumulator.apply()` dispatches four fused update shapes: `ADD`, `ADD_SUB`, `ADD_SUB_SUB`, and `ADD_ADD_SUB_SUB`. The native move-update path previously applied each feature delta in a separate hidden-layer pass. It now groups the move's feature additions and removals and applies them in Java's operation order in one pass per perspective. Quiet moves and promotions map to `ADD_SUB`; captures and en-passant map to `ADD_SUB_SUB`; castling maps to `ADD_ADD_SUB_SUB`. The production ARM NEON implementation uses signed 16-bit vector add/sub instructions, while the scalar implementation explicitly preserves modulo-16-bit behavior.

`verifyfused` and `test-native-fused-accumulator.sh` compare the production fused kernel with a sequential reference using deterministic non-zero synthetic feature weights. The 192 comparisons cover all four update shapes, both perspectives and both mirror states. Existing feature-index, king-state, Finny-cache, and 480-ply make/unmake tests also passed after the change. This validates arithmetic and native integration for the tested move/update shapes; it is not yet a direct Java runtime comparison of every accumulator vector. The official network, Android NDK/AArch64 execution and performance remain unvalidated.


## Stage 38 — direct Java/native fused accumulator differential

Stage 37's native-vs-sequential check was extended into a direct runtime comparison against the original Java `Accumulator.apply()` methods. `JavaFusedAccumulatorParityDriver` creates deterministic synthetic feature-weight arrays and accumulator values, constructs the Java `AccumulatorUpdate` data structures, and calls `curr.apply(prev, update, weights, weights)`. The native `verifyfused` diagnostic runs the same xorshift-generated test vectors through the production fused kernel. The test compares a 64-bit digest after processing every one of the 1024 lanes for 192 cases across all four update forms, both perspectives and both mirror states.

`bash calvin/test-java-fused-accumulator.sh` passed with matching digest `f976eb79e19c81f2`. The Java class loader receives a valid-sized zero-valued NNUE resource solely to initialize the static `NNUE.NETWORK`; the accumulator update test itself uses separate deterministic, non-zero synthetic weights. This verifies the tested Java/native fused arithmetic directly, including signed-16-bit wraparound. It does not test the official network, full evaluation/search equivalence, Android NDK/AArch64 execution, or playing strength. The Stage 37 statement that a direct Java runtime comparison was still outstanding is superseded by this Stage 38 result.


## Stage 39 — move-generated NNUE update shapes

Added a deterministic production-path regression for seven explicit move fixtures: quiet move, ordinary capture, en-passant, promotion, orthodox castling, Chess960 castling with a king move, and Chess960 king/rook overlap. Each fixture checks legal move classification, incremental accumulator equality against a full refresh, evaluation equality, and restoration after undo. `verifyaccum-moves` exposes the diagnostic and `test-native-move-generated-accumulator.sh` builds and runs it with deterministic non-zero synthetic weights. This specifically exercises the native move-to-feature-change mapping and Chess960 special cases. It is a native incremental-vs-refresh oracle, not a direct Java Board/NNUE move-execution differential; official network and Android/AArch64 behavior remain unvalidated.

## Stage 40 — real king-move NNUE bucket/mirror refresh

Added `verifykingrefresh` to exercise actual legal king moves through the production `update_accumulator()` path. Six fixtures cover white and black king moves that cross an input-bucket boundary, cross the horizontal mirror axis, or remain in the same bucket and mirror state. The test checks that the transition predicate classifies each case as expected, compares all incremental accumulator lanes with an independent full refresh, and verifies the parent position's accumulator after undo. This complements Stage 35's exhaustive 8,192-square-pair mapping test with real board moves. It remains a native production-update versus full-refresh test, not a direct Java `Board`/`NNUE.makeMove()` differential; no official NNUE or Android/device result is claimed.


## Stage 41 — Java NNUE move-execution lifecycle regression

- Added `JavaMoveExecutionParityDriver.java` and `test-java-move-execution-parity.sh`.
- The driver invokes the original Java `NNUE.makeMove()` before `Board.makeMove()`, then compares both perspective accumulators against a newly constructed `NNUE(board)` full refresh. It repeats the comparison after `NNUE.unmakeMove()` and `Board.unmakeMove()`.
- Eight fixtures cover quiet move, capture, en passant, quiet promotion, capture-promotion, standard castling, Chess960 castling, and a king transition crossing bucket/mirror state.
- The test uses deterministic non-zero synthetic network weights. This validates Java incremental make/unmake lifecycle against Java full refresh; it is not a direct Java-vs-native accumulator-vector comparison and does not establish official-network parity.
- Integrated the Java lifecycle test into `test-native.sh` when a JDK is available.


## Stage 42 — incrementally maintained board bitboards

Stage 42 adds a maintained bitboard representation alongside the existing 64-square mailbox:

- Added six piece-type bitboards per colour, one occupancy bitboard per colour, and a combined occupancy bitboard.
- Added `Board::set_piece()` as the single mutation path for ordinary board changes; it updates the mailbox and all derived bitboards together.
- Added `rebuild_bitboards()` for FEN/start-position construction and `bitboards_consistent()` for regression checking.
- Updated ordinary moves, captures, en-passant, promotions, castling, undo, SEE temporary moves and king-move legality probes to use the synchronized setter.
- Updated king-square lookup, piece counts, non-pawn-material checks and move-generator state initialization to consume the maintained bitboards rather than rebuilding those sets from 64 mailbox squares.
- Preserved the mailbox for existing notation, FEN, NNUE feature iteration and source-compatibility paths. This is an incremental hybrid representation; it does not yet replace all mailbox-based attack queries or hash refresh scans. Those are separate optimization stages.
- Added the UCI diagnostic `verifyboard`, which checks mailbox/bitboard equality across the start position, ordinary move/undo, castling/undo, en-passant/undo, promotion/undo, null move/undo and board copying.

### Stage 42 verification actually run

- GCC C++17 host build passed with `-Wall -Wextra -Wpedantic`.
- `verifyboard` passed.
- Existing exhaustive magic-slider/move-generator verification passed (107,648 blocker subsets plus pin/check/evasion fixtures).
- Existing move-picker verification passed.
- Start-position perft depth 4 passed at 197,281 nodes.
- A temporary zero-filled network file of the expected byte length was used only to start the host binary for board/move-generation tests; it is not the production network and was removed after testing. No NNUE score or playing-strength claim is made from these checks.
- Android NDK cross-compilation and physical Android runtime testing have not yet been performed for Stage 42.


## Stage 43 — incremental Zobrist, pawn and non-pawn keys

Stage 43 removes the full 64-square hash rebuild from ordinary and null moves. `Board::xor_piece_key()` applies the same Zobrist contribution to the main key and the appropriate pawn or colour-specific non-pawn key. `Board::xor_state_key()` handles side-to-move, Java-compatible castling flags and the en-passant file. `do_move()` now applies piece deltas for quiet moves, captures, en-passant, promotions and castling; `do_null()` updates only the state contribution. `undo_move()` continues restoring the exact saved key snapshots, avoiding reverse-delta drift.

`refresh_key()` remains the full-scan initialization/debug oracle. The new `verifyhashincremental` command copies the live board, recomputes all three key forms from scratch, and compares them after orthodox castling, en-passant, promotion, capture, a Chess960 king-stays castling case, null move, and a deterministic legal playout of up to 320 plies plus complete undo. The Android workflow now runs this check after the ARM64 build.

### Stage 43 verification actually run

- GCC C++17 host build passed with `-Wall -Wextra -Wpedantic`.
- `verifyhashincremental` passed across the special-move fixtures, null move, deterministic legal playout and full undo.
- `verifyboard` passed after the hash changes.
- `test-java-hash.sh` passed: all six Java/C++ root-position fixtures matched for main, pawn and non-pawn keys.
- The host executable used a temporary zero-filled network of the expected byte length only to satisfy embedded-network startup for non-NNUE diagnostics. It is not the official network and no NNUE score or playing-strength claim is made.
- Android NDK cross-compilation and physical Android runtime testing have not yet been performed for Stage 43.


## Stage 44 — bitboard attack detection

`Board::attacked()` now uses the maintained bitboards and the same attack primitives already used by native move generation. Pawn origins are obtained with the reverse-colour pawn attack mask; knight and king attacks use symmetric leaper masks; bishop/queen and rook/queen attacks use the existing magic lookup tables with `Board::occupied`. This removes the former per-query mailbox loops and directional ray walks from the production attack test. The mailbox remains in place for notation, FEN and compatibility, and is deliberately retained as an independent oracle in the diagnostic.

`verifyattacks` compares the new implementation with a preserved mailbox/ray reference for both attacking colours and all 64 target squares over five FEN fixtures, a deterministic legal playout of up to 256 plies, and the full undo sequence. It passed 66,176 comparisons. The warning-enabled host build passed, as did `verifyboard`, `verifyhashincremental`, exhaustive magic-slider/pin/check/evasion verification (107,648 blocker subsets), MovePicker verification, and start-position perft depth 4 (197,281 nodes). The same regression batch passed under AddressSanitizer and UndefinedBehaviorSanitizer. A temporary zero-filled network file of the required size was used only to allow non-NNUE host diagnostics to start; it does not validate NNUE loading or evaluation. No Android NDK build or physical-device test has yet been run for this stage.

## Stage 45 — reduce search move-list allocations

The search MovePicker no longer creates five independent `std::vector<PickedMove>` buckets per node. It stores scored moves in one fixed-capacity 256-entry array and stores category membership/order in compact byte-index arrays. The picker still generates noisy and quiet stages lazily, uses the same scoring and partition rules, and performs the same selection sort within each category. Appending beyond the explicit capacity throws rather than silently truncating. The legal-move bound for orthodox chess is below this capacity; the guard also makes any future unsupported expansion visible during testing.

The per-node quiet/capture tried-move vectors used for history maluses were replaced with 16-entry fixed arrays. Their counters, 16-entry limits and existing Java-compatible capture-overflow fall-through behavior are unchanged. This removes the small history-vector allocations and the five scored-bucket allocations, but `generate_legal_filtered()` still returns vectors; those remaining generator allocations are not claimed to be removed in this stage.

Validation: warning-enabled host C++17 compilation passed. `verify-movepicker`, `verifyboard`, `verifyhashincremental`, `verifyattacks`, exhaustive move-generator verification (107,648 blocker subsets plus pin/check/evasion fixtures), and start-position perft depth 4 (197,281 nodes) passed. A temporary zero-filled network file of the required byte length was used only to start the host binary for non-NNUE diagnostics. Android NDK compilation and physical Android runtime testing have not yet been performed for Stage 45.


## Stage 46 — reusable fixed-buffer move generation

The production SearchMovePicker now reuses a caller-owned `FixedMoveBuffer` for noisy, quiet and quiescence move generation. `generate_legal_filtered_into()` writes directly into this buffer rather than constructing and returning a fresh `std::vector<Move>` for each picker stage. The existing vector-returning API remains as a wrapper for compatibility and for non-hot callers. Each picker owns its own buffer, so a recursive child search cannot overwrite its parent's pending scored moves. The 256-entry capacity is guarded with an exception rather than silent truncation.

`verify-movebuffer` compares the fixed-output path against the vector reference for exact count and exact order under ALL, NOISY, QUIET and CAPTURES_ONLY filters across special-position FEN fixtures and a deterministic legal playout. Host warning-enabled compilation and the fixed-buffer, MovePicker, board, incremental-hash, bitboard-attack, exhaustive move-generator and start-position perft regressions passed. ASAN/UBSAN checks passed. This stage removes the temporary move-vector allocations from SearchMovePicker's three generation stages, but other vector-returning call sites remain. Android NDK and physical-device testing have not yet been performed.

## Stage 47 — allocation-reduced principal-variation extraction

PV reconstruction now allocates its returned `std::vector<Move>` once with a bounded reserve and reuses one stack-owned `FixedMoveBuffer` for legal-move validation at every PV ply. Previously, each PV ply called the vector-returning `generate_legal()` and created another temporary move vector. The same TT move is still checked against the complete legal move list before it is applied, so an invalid/stale TT move still terminates the displayed PV exactly as before. PV length remains capped by the caller's limit and `MAX_PLY`.

The transposition-table probe still takes its existing exclusive lock because it refreshes the entry's generation/age. Changing that to a shared lock without redesigning age storage would introduce a data race or alter replacement behavior; Stage 47 therefore makes no synchronization-semantic change. The PV result remains a vector for safe ownership by `SearchInfo` and `NativeSearchResult`.

Stage 47 removes the repeated temporary legal-move vector allocations during PV reconstruction, but does not claim that all search/reporting allocations or TT lock contention have been eliminated. Host warning-enabled compilation and the existing move-buffer, MovePicker, bitboard, hash, attack, exhaustive move-generation and perft regressions are the validation targets. Android NDK and physical-device testing remain outstanding.

## Stage 48 — striped transposition-table synchronization

The transposition table previously serialized every probe and store behind one global `std::shared_mutex`. It now has a shared lifecycle lock and 256 bucket-lock stripes. Normal probes and stores first hold the lifecycle lock in shared mode, then lock only the stripe associated with their four-entry bucket. This allows operations on unrelated stripes to proceed concurrently while preserving exclusive access to a bucket. Probe remains exclusive within its stripe because the Java-compatible probe refreshes the entry age; this stage does not remove or weaken that mutation.

`resize`, `clear` and generation advancement take the lifecycle lock exclusively. This prevents table storage replacement, clearing or generation mutation while normal access is active. All paths acquire locks in the same order (lifecycle, then stripe), avoiding lock-order inversion. The TT entry remains exactly 16 bytes, bucket size remains four, and the replacement/age/depth/mate-score logic is unchanged. Stripe collisions can still serialize otherwise distinct buckets, but no global exclusive TT lock is needed for ordinary bucket operations.

Added `verify-tt-stripes`: it creates a separate 1 MiB TT, selects eight keys mapped to eight distinct lock stripes, and runs 3,000 store/probe cycles per thread (24,000 total). Every returned score, depth and move is checked. Host warning-enabled C++17 compilation passed, as did the concurrency diagnostic, fixed-buffer and MovePicker checks, bitboard/hash/attack checks, exhaustive move-generation verification (107,648 blocker subsets plus pin/check/evasion fixtures), and start-position perft depth 4 (197,281 nodes). A temporary zero-filled network file of the required byte length was used only to start the host executable for non-NNUE diagnostics; it is not the official network. Android NDK cross-compilation and physical Android runtime testing remain outstanding.

### Stage 49 — per-worker history cache-line isolation

The quiet, capture, continuation and correction-history tables are already owned by each Searcher instance in the Lazy-SMP design; they are not shared mutable history tables. Stage 49 therefore does not add locks or atomics and does not change history semantics. It aligns the complete Searcher object to 64 bytes and uses compile-time assertions to ensure its size is a multiple of 64, preventing independently allocated worker Searcher objects from sharing a cache line at an object boundary. `verify-history-isolation` checks alignment and non-overlap for two worker allocations and is run in Android CI. This is a layout-level false-sharing mitigation only; no performance gain is claimed without device benchmarks.


## Stage 50 — remove mailbox scans from NNUE cache signatures

The NNUE Finny/input-bucket cache previously rebuilt its eight-bitboard board signature by scanning all 64 mailbox squares on every refresh. Stage 50 now constructs that signature directly from `Board::piece_bb` and `Board::colour_bb`, which are maintained incrementally by the board mutation path. Piece-type signatures are the OR of the two colour-specific bitboards; the final two signature entries reuse the maintained colour occupancies. This avoids redundant mailbox traversal in the cache-refresh path without changing cache layout, cache keys, feature indexing, feature-delta order, or accumulator arithmetic.

The previous mailbox scan is retained as `nnue_board_bitboards_mailbox_reference()` for differential verification. `verifybucketcache` now checks the bitboard signature against this oracle on each fixture, then compares cached accumulator rebuilds with the uncached feature rebuild. The existing `verifyaccum-sequences` check continues to validate incremental accumulator updates and undo. No speedup is claimed without Android-device benchmarks; Android NDK/device testing remains outstanding.


### Stage 50 verification actually run

- GCC C++17 host build passed with `-O2 -pthread -Wall -Wextra -Wpedantic`, loading the included 12,589,058-byte network.
- `verifybucketcache` passed 24 cached-versus-uncached accumulator comparisons and the bitboard-signature/mailbox-reference comparisons.
- `verifyaccum-sequences` passed 480 deterministic legal plies and 480 reverse unmake steps across seven fixtures.
- `verifyaccum-moves` passed quiet, capture, en-passant, promotion, standard castling, Chess960 castling and king/rook-overlap fixtures. `verifyfused` passed 192 fused-versus-sequential arithmetic comparisons; `verifykingrefresh` passed six bucket/mirror fixtures.
- Stage 42–49 diagnostics passed: history isolation, 24,000 TT concurrency cycles, fixed move buffer, MovePicker, board bitboards, incremental hashes, bitboard attacks and exhaustive move generation. Start-position perft depth 4 returned 197,281 nodes.
- Android workflow YAML parsed successfully. An ASAN/UBSAN build completed, but its test run timed out before producing output; sanitizer validation is therefore not claimed. Android NDK cross-compilation and physical Android testing remain outstanding.

## Stage 51 — NNUE accumulator memory layout

The two perspective vectors in `Accumulator` are now explicitly 64-byte
aligned. Since `HIDDEN * sizeof(int16_t)` is a multiple of 64, the second
perspective remains aligned and both vectors remain contiguous. Finny/input-
bucket cache feature vectors are also 64-byte aligned. This preserves the
existing NNUE arithmetic, feature order, and NEON code paths while making the
working vectors' alignment explicit. `verifyaccum-layout` checks the runtime
addresses and layout, and Android CI runs that check. This is not a measured
performance claim; benchmark on target Android hardware before attributing an
NPS gain. Android NDK and physical-device verification are still required.


## Stage 52 — aligned NNUE parameter storage

The input-weight array now uses a C++17 aligned allocator that returns 64-byte-aligned storage. The input bias and output-weight arrays are also explicitly 64-byte aligned. The input bucket stride (`INPUTS * HIDDEN * sizeof(int16_t)`) is compile-time checked to be a multiple of 64, so all eight bucket starts preserve the base alignment. Both sidecar and embedded loading paths still decode the same little-endian int16 parameters in the same order; the on-disk/embedded byte format is unchanged. The implementation uses aligned C++17 `operator new`/`operator delete`, with no platform-specific allocator dependency. `verifyweight-layout` checks the loaded base pointer, each bucket start, and both dense parameter arrays. This is an alignment/layout change only; no speedup is claimed without Android-device benchmarks.

### Stage 52 verification actually run

- GCC C++17 host build passed with `-O2 -DNDEBUG -pthread -Wall -Wextra -Wpedantic`, loading the included NNUE network.
- `verifyweight-layout` confirmed 64-byte alignment for the input-weight base, all eight bucket starts, input bias and output weights.
- `verifyaccum-layout`, `verifybucketcache`, `verifyaccum-sequences` (480 plies and 480 undos), `verifyaccum-moves` (seven special-move fixtures), `verifyfused` (192 comparisons), and `verifykingrefresh` (six fixtures) passed.
- Stage 42–49 board/hash/attack/move-buffer/MovePicker/TT/history checks passed; TT test covered 24,000 concurrent cycles; exhaustive move generation covered 107,648 blocker subsets. Start-position perft depth 4 returned 197,281 nodes.
- Workflow YAML parsing and ZIP integrity checks passed. Android NDK cross-compilation and physical Android runtime testing remain outstanding.


## Stage 53 — direct-to-final NNUE sidecar loading

The non-embedded sidecar loader no longer reads the complete network into a temporary `std::vector<unsigned char>` and then copies/decodes it into aligned parameter arrays. It now reads each serialized little-endian parameter block directly into the final aligned storage. This removes the temporary network-sized allocation and second full-memory pass on the sidecar path. On little-endian hosts, bytes already have the required representation; big-endian hosts perform an explicit post-read 16-bit byte swap. The embedded-network decoding path and serialized format are unchanged. File-size and stream-size checks remain in place.

### Stage 53 verification actually run

- GCC C++17 host build passed with `-O2 -DNDEBUG -pthread -Wall -Wextra -Wpedantic`.
- Runtime regression commands passed: `verifyweight-layout`, `verifyaccum-layout`, `verifybucketcache`, `verifyaccum-sequences`, `verifyaccum-moves`, `verifyfused`, `verifykingrefresh`, `verifyboard`, `verifyhashincremental`, `verifyattacks`, `verify-movebuffer`, and `verify-movepicker`.
- For these loader/layout and non-strength diagnostics, the test executable was started with a zero-filled sidecar of the expected byte length. This does not validate official-network values, evaluation parity, playing strength, or NNUE quality.
- Android NDK cross-compilation, embedded-network build verification, and physical Android runtime testing were not performed in this stage.

## Stage 54 — NEON NNUE forward-kernel reduction

The ARM NEON SCReLU output layer retains the Java-compatible signed-16-bit wrapping product (`vmulq_s16`) and now uses widening signed multiply plus pairwise widening accumulation (`vmull_s16` + `vpadalq_s32`) for the subsequent activation-times-wrapped-product sum. This avoids separately widening activation and wrapped-product vectors, multiplying them as 32-bit lanes, then extending and adding each lane into four 64-bit accumulators. Two 64-bit pairwise accumulators now collect the us/them contributions. The final scalar sum and all Java-compatible 32-bit wrap/division boundaries remain unchanged.

`verify-nnue-forward` compares the production forward kernel against an independent scalar reference over 256 deterministic full-range accumulator fixtures for both sides to move (512 comparisons). Android Actions runs this command on the ARM64 NEON executable, making it an on-target SIMD differential check. The local host's non-NEON path cannot independently validate generated NEON instructions; the workflow disassembly check remains responsible for checking emitted ARM instructions. No measured speedup or playing-strength improvement is claimed. Android NDK/device execution remains pending until the workflow is run and the artifact is tested on the phone.


## Stage 55 — specialized NEON fused feature updates

The fused NNUE input-update kernel now dispatches once on the four legal Java update shapes (ADD, ADD_SUB, ADD_SUB_SUB, ADD_ADD_SUB_SUB), outside the hidden-lane loop. Each NEON loop combines the feature deltas first and then applies one net delta to the accumulator. This removes repeated pointer-presence tests from each vector iteration and shortens the dependency chain feeding the accumulator update. Since every operation is a signed-16-bit vector add/sub, the transformation is exact modulo 2^16 and preserves Java `ShortVector` wraparound semantics. The non-NEON scalar path, feature indexing, update shapes, and caller fallback behavior are unchanged.

`verifyfused` compares all four fused update shapes with sequential per-feature updates using deterministic full-range synthetic weights and accumulator lanes across both perspectives and mirror orientations (192 comparisons). Android CI now executes this differential test on the ARM64 NEON binary. No NPS gain is claimed without measurements on the target phone.


## Stage 56 — batched Finny-cache feature refresh

The NNUE Finny/input-bucket cache refresh previously called `apply_feature()` separately for every added or removed piece. Each call traversed the full hidden vector and independently loaded/stored the accumulator. Stage 56 first collects the changed feature indices and signs into a bounded local delta list, then applies the ordered list in one hidden-vector traversal. The NEON path keeps the accumulator in vector registers while it loads and adds/subtracts each changed feature vector; the scalar path follows the same operation order. All arithmetic remains modulo 2^16, and feature ordering and cache signature logic are unchanged. The 128-entry capacity exceeds the maximum possible number of added plus removed piece features between two legal board positions.

`verify-feature-batch` compares batched updates against the original sequential `apply_feature()` reference over 192 deterministic fixtures, with 0–64 deltas and full-range synthetic int16 weights/accumulator values. Android CI runs this test on the ARM64 executable. The host test checks the scalar path; it does not establish NEON runtime correctness or performance. No NPS claim is made without phone benchmarks.


## Stage 57 — parallel NEON Finny delta accumulation

The Stage 56 batched Finny refresh still applied each feature vector to one running accumulator vector, creating a serial dependency across all changed features for each eight-lane block. Stage 57 separates the NEON work into positive-feature and negative-feature vector sums. It then subtracts the negative sum from the positive sum and adds that net delta to the original accumulator once. This changes only the grouping of signed-16-bit modular additions/subtractions: arithmetic in Z/(2^16) is associative, so every resulting lane is bit-identical to the prior sequential order and Java `ShortVector` semantics. The scalar path remains the independent sequential reference. The existing `verify-feature-batch` full-range differential test exercises the production batch path on ARM64 CI. This is an instruction-dependency optimization, not a measured performance claim; target-device benchmarks are still required.


## Stage 58 — pre-resolved NNUE Finny feature rows

The Stage 57 Finny-cache batch kernel still calculated each feature row's address and tested its sign for every hidden-vector block. Stage 58 builds two compact arrays of row pointers (positive and negative deltas) once per refresh, before entering the 1024-lane traversal. The NEON hot loop now walks those pointers and performs contiguous eight-lane loads into independent positive and negative sums. This removes repeated index-to-byte-offset calculations and sign branches from the inner loop without changing which feature rows are read or their modulo-2^16 contribution. The non-NEON scalar path, cache signature, feature-index mapping, and overflow handling are unchanged.

The existing `verify-feature-batch` full-range differential check compares the batched kernel against sequential feature application across 192 deterministic fixtures with 0–64 deltas. Android CI runs it on the ARM64 executable. Host verification exercises the scalar branch; the ARM NEON branch still requires the Android Actions run for runtime differential validation. No NPS improvement is claimed without measurements on the target phone.

## Stage 59 — two-vector NEON Finny delta tiles

- The ARM NEON `apply_feature_batch` kernel now processes 16 hidden values per loop iteration as two independent eight-lane vectors. Added and removed feature rows are loaded into separate reduction chains for each half, then each half is combined with its corresponding cached accumulator lanes.
- This exposes two independent vector reductions to the compiler/core and halves the loop-iteration count without changing feature row selection or the modulo-2^16 arithmetic result.
- The scalar fallback is unchanged. A compile-time assertion protects the two-vector tile assumption.
- Existing `verify-feature-batch` and `verifyfused` diagnostics provide differential checks against sequential updates. Host tests validate scalar behavior; ARM NEON runtime validation requires the Android ARM64 workflow/device.
- No NPS or latency improvement is asserted without target-device measurement.


## Stage 60 — four-vector NEON Finny delta tiles

- Increased the ARM NEON `apply_feature_batch` tile from 16 to 32 hidden values per iteration, using four independent eight-lane vector groups.
- Each group has independent addition and subtraction reductions. The final per-group delta is applied to the corresponding accumulator lanes; all operations remain modulo 2^16.
- Feature row pointer preparation, feature ordering, scalar fallback, and overflow handling are unchanged. A compile-time assertion requires `HIDDEN` to be divisible by 32.
- The existing `verify-feature-batch` and `verifyfused` diagnostics are the differential correctness checks. Host execution validates the scalar branch; ARM NEON runtime validation requires an Android ARM64 build and run.
- This is a wider unroll intended to expose more independent operations. No speedup is claimed without target-device benchmarks, and the wider tile should be benchmarked against Stage 59 on the target phone before treating it as a performance win.


## Stage 61 — guarded NNUE feature-row prefetch

The four-vector Finny delta loop now issues `__builtin_prefetch` read hints for each resolved positive/negative feature row at `i + 64` hidden elements (two 32-element tiles ahead). The current tile still reads the same four contiguous NEON vectors from each row and performs the same additions/subtractions in the same grouping. The prefetch target is guarded by `i + 64 < HIDDEN`, so it remains within the row. The hint uses low temporal locality because feature rows are streamed through the refresh kernel. This does not change evaluation arithmetic or cache signatures.

The prefetch hint is advisory: a CPU may ignore it, and extra requests can increase memory traffic or compete with hardware prefetch. No speedup is claimed. Compare Stage 60 and Stage 61 on the same Android ARM64 phone, network, compiler settings, and repeatable benchmark positions before deciding whether to keep it. Host differential tests cannot validate NEON runtime behavior.

### Stage 62 — benchmark-gated NNUE feature-row prefetch

The Stage 61 fixed two-tile prefetch was made optional because no target-device benchmark is available to justify unconditional memory hints. `CALVIN_NNUE_PREFETCH_DISTANCE` defaults to 0 (no prefetch). ARM64 experiments may set it to 32 (one 32-hidden-value tile ahead) or 64 (two tiles ahead). A compile-time assertion rejects other values, and each enabled hint is guarded against crossing the feature row. The scalar path and NNUE arithmetic are unchanged. The existing batched-versus-sequential full-range differential test is used to verify arithmetic. Host tests cannot establish which prefetch distance is fastest on an Android ARM64 core; benchmark all three settings on the same device, network, position set, and thread count before enabling one in production.

## Stage 63 — NNUE feature-row alignment verification

The NNUE weight-layout diagnostic now checks every feature row in every input bucket. Each row contains `HIDDEN` signed 16-bit weights; with the current 1024-wide hidden layer, each row is 2 KiB. Compile-time assertions require both the row stride and full bucket stride to be multiples of 64 bytes. The runtime verifier checks each row's actual address, in addition to the aligned input-weight allocation, bucket starts, input bias and output weights.

The UCI command `verifyfeature-row-layout` is an alias for the expanded `verifyweight-layout` diagnostic. This stage verifies the existing row-major memory layout and alignment assumptions used by the batched NEON kernel. It does not reorder network weights or alter the serialized network format, and no performance improvement is claimed without an Android-device benchmark.


## Stage 64 — NNUE Finny feature-row locality

The NEON Finny batch path now sorts its compact positive and negative feature-row pointer lists by address before traversing the hidden dimension. The original discovery order is based on piece, colour, and set-bit order and is not guaranteed to match feature-row address order. Sorting makes the sequence of row loads monotonically increasing within each sign group. The signed-16 accumulation remains modulo 2^16, so reordering additions within the positive and negative groups does not change the result. The scalar fallback, feature mapping, cache signature, and serialized network format are unchanged.

This is an access-order optimization hypothesis, not a measured speedup. Host tests execute the scalar branch; actual NEON performance and any benefit from sorting must be measured on the target Android device.


## Stage 65 — thresholded NNUE feature-row sorting

The NEON Finny batch now sorts positive and negative feature-row pointer lists only when the corresponding list contains at least `CALVIN_NNUE_ROW_SORT_THRESHOLD` entries. The default is 4; builds may override the macro with a value from 1 through 128. Smaller lists retain their original discovery order and avoid sorting setup. This is a benchmarkable heuristic, not a claimed performance win. The row data, feature mapping, modulo-2^16 accumulator result, and scalar fallback are unchanged.


## Stage 66 — hybrid NNUE feature-row sorting

After the Stage 65 row-count threshold is met, lists of up to 16 feature-row pointers are ordered with a compact insertion sort; lists larger than 16 continue to use `std::sort`. The threshold remains independently configurable through `CALVIN_NNUE_ROW_SORT_THRESHOLD` (default 4, valid range 1–128). This avoids invoking the general-purpose sorting implementation for the common small-list case while retaining its scalability for larger lists. Sorting is performed separately for positive and negative rows, and it does not change the set of rows or the modulo-2^16 result. This is an optimization hypothesis only: benchmark threshold and algorithm crossover on the target Android ARM64 CPU before claiming a gain.


## Stage 67 — already-ordered NNUE feature-row fast path

The threshold-qualified positive and negative feature-row pointer lists are now checked with `std::is_sorted` before invoking the Stage 66 sorting algorithm. Lists already in ascending address order bypass insertion sort or `std::sort`; unsorted lists retain the existing hybrid algorithm (insertion sort through 16 rows, standard sort above 16). The row pointers all refer into the same NNUE weight allocation. This does not change feature selection, feature-row contents, modulo-2^16 accumulator arithmetic, network serialization, or the scalar fallback. The extra linear check may or may not pay off depending on how frequently the original discovery order is already sorted; target-device benchmarking is required.


## Stage 68 — whole-engine optimization and Android CPU-tuning audit

This pass reviewed the current native implementation and Android build path as a
whole instead of adding another isolated NNUE micro-optimization. The existing
source already contains the major implemented optimization groups documented
in Stages 42–67: maintained bitboards and incremental hashes, bitboard attack
queries, reduced search allocations, striped transposition-table locking,
worker-private histories, aligned NNUE storage, NEON forward evaluation, and
batched Finny-cache feature updates. Those mechanisms were retained rather
than rewritten without new differential or strength evidence.

The Android build no longer hard-codes Cortex-A76 scheduling. Both the direct
NDK build script and CMake default to `-mtune=generic`, while preserving the
`-march=armv8-a+simd` instruction baseline. The direct build accepts
`CALVIN_CPU_TUNE` and CMake accepts `CALVIN_ANDROID_CPU_TUNE` for an explicitly
benchmarked device-specific scheduling target. Changing `-mtune` does not
raise the required ISA, so the default remains suitable for a wider range of
ARM64 Android CPUs.

This is a portability and tuning-policy improvement, not a claimed NPS gain.
A device-specific tune should only be selected after comparing identical
Android builds on the target phone. The official NNUE file is still required
for the embedded Android build; no network was included in the source archive.


## Stage 70 — updated 16-bucket NNUE integration

The Java configuration in the newly supplied repository changed from the prior 8-bucket map to 16 buckets and changed the SCReLU output scale from 400 to 153. Native C++ now uses the exact 64-square Java bucket table, the new 16-bucket weight layout, and the updated network resource filename. Existing horizontal mirroring and king-transition full-refresh handling are retained. The updated Java `NNUE.java` is included verbatim from the user's latest archive.

The updated repository's binary resource is shown by GitHub as 24 MB, but it was not included in the uploaded source ZIP and the raw binary endpoint could not be downloaded by the current environment. The native code accepts the serialized 16-bucket payload length (25,171,970 bytes) or its 64-byte padded form (25,172,032 bytes). Its SHA-256 and real-network Java/native parity are not claimed.
