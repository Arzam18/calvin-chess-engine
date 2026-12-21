# Calvin 6.1.1 — Native C++ Port (Stage 70)

The native implementation remains in the intentionally **flat** `calvin/` directory. The native UCI identity and `--version` output both report `Calvin 6.1.1`. The Java production and test source trees remain at their original paths. The updated `src/main/java/com/kelseyde/calvin/evaluation/NNUE.java` is included from the latest repository upload; the new native C++ implementation is in `calvin/calvin.cpp`.

## Stage 10 result: ordered Java move-generation differential

Stage 10 removes the post-generation stable sort and preserves Calvin Java's move-generation traversal order directly. The generator emits the same groups and destination/source bit iteration order as the original `MoveGenerator.java`: king moves; pawn single pushes; pawn double pushes; left/right captures; push, left-capture and right-capture promotions (Q/R/B/N); left/right en-passant; knights; the ALL or filtered slider groups; and kingside then queenside castling.

Stage 10 also ports the Java FEN en-passant representation used by the move generator. Java stores only the en-passant file and derives the target rank from side-to-move; the native FEN parser now normalizes the input square to the corresponding internal rank instead of retaining a contradictory FEN rank. This matches Java's actual source behavior, including its handling of FEN strings whose en-passant rank does not match the side to move.

### Differential coverage

The checked-in `movegen-reference-corpus.txt` contains **978 positions**:

- 800 deterministic randomized legal positions generated from the original Java board and move generator.
- 167 positions extracted from the original Java `PinCalculatorTest`, `CheckTest`, `PseudoLegalTest`, and `perft_suite.epd`.
- 11 Chess960 fixtures from the original Java `Chess960Test`.

`test-java-movegen.sh` compiles the unchanged production Java source and a small Java oracle, compiles a test-only C++ adapter against `calvin.cpp`, and compares every generated move, order and 16-bit move flag for all four filters (`ALL`, `NOISY`, `QUIET`, `CAPTURES_ONLY`). The recorded run compared **3,912 result records and 54,405 emitted moves with zero differences**. The test does not need or load an NNUE file.

This is a direct differential against the Java runtime for the checked-in corpus, not a proof over every possible legal position. The native board remains mailbox-backed and rebuilds its side/type bitboards for each generation call. Matching generated moves does not establish matching search ordering scores, node counts, evaluation or playing strength.

## Current completion status

The Stage 10 ordered move-generation corpus, Stage 11 zero-network search-mechanics corpus, Stage 12/16 parallel-result and lifecycle checks, Stage 13 SEE corpus, Stage 14 Java Zobrist-key differential and Stage 15 search-state corrections are complete for their documented scopes. Stage 16 corrected native `ucinewgame` and Bench shared-TT clearing to match Java, and the complete documented parallel test script passes its Threads=2/4 selection, node-aggregation and stop/restart checks. Stage 15's final completed records also match Java on seven deterministic non-zero synthetic-network positions through depth 6, including per-root-move node counts. These are bounded regression results, not proof of universal concurrent scheduling or search parity. Calvin is **not yet a complete feature-for-feature, algorithm-for-algorithm or strength-validated port**. Broader Java `Searcher`/`ParallelSearcher` parity beyond the checked corpora and one-at-a-time tunable tests, arbitrary tunable interactions, broader multi-batch scoredata resume/ETA differential coverage, official NNUE validation, and Android/DroidFish/device testing remain open. The Java Pretty startup banner and search-info renderer, SAN conversion and PGN serialization now have dedicated Java-source-driven parity tests. See [`PORT-AUDIT.md`](PORT-AUDIT.md) and [`VERIFICATION.md`](VERIFICATION.md).

## Required network

The updated Java source now selects `calvin1024_16b_hobbes_data.nnue`, a 16-bucket 768x1024 SCReLU model with horizontal mirroring, QA=255, QB=64 and output scale 153. The native C++ path in `calvin.cpp` has been ported to this layout. The uploaded source ZIP did not contain the 24 MB binary itself. The GitHub Actions workflow now downloads the exact file from the requested Arzam18 repository before the Android build, checks the expected payload/padded size and prints its SHA-256. For a local build, place the unmodified file at `src/main/resources/calvin1024_16b_hobbes_data.nnue` or directly inside `calvin/`, or set `CALVIN_NET_FILE`. The Java payload is 25,171,970 bytes; the native loader also accepts the 64-byte padded form, 25,172,032 bytes. After the first trusted download, pin its official hash using the repository variable `CALVIN_EXPECTED_NET_SHA256`. No synthetic network is shipped.

## Host build

```sh
cmake -S calvin -B build-calvin -DCMAKE_BUILD_TYPE=Release
cmake --build build-calvin -j2
ctest --test-dir build-calvin --output-on-failure
```

With the verified official network available, run:

```sh
./calvin/test-native.sh ./build-calvin/calvin
```

`test-native.sh` runs native perft/UCI/utility/MovePicker/magic-table checks and invokes Java move-generation and search-mechanics differentials when JDK 17 is available. Run the standalone `test-java-pgn.sh` for PGN export parity and `test-java-pretty.sh` for ANSI console-rendering parity. It does not contain hard-coded NNUE output claims. The native executable itself still needs its verified embedded or sidecar network in order to start normally.

The move-generation, SEE, SAN, PGN and Pretty differentials can be run without the official network; notation and Pretty scripts create temporary test fixtures and remove them automatically:

```sh
./calvin/test-java-movegen.sh
./calvin/test-java-see.sh
./calvin/test-java-san.sh
./calvin/test-java-pgn.sh
./calvin/test-java-pretty.sh
```

They require JDK 17 (`javac`/`java` with `jdk.incubator.vector`) and a C++17 compiler (`g++`). The parallel/evaluation diagnostics can be run separately with `./calvin/test-java-parallel.sh`.

## Native commands

- UCI options: `Hash`, `Threads`, `Ponder`, `UCI_Chess960`, `Pretty`, plus the 128 tunables exposed by the original Java `EngineConfig.getTunables()` API (129 `Tunable` fields are declared; `AspBetaWideningFactor` is not exposed).
- UCI commands: `uci`, `isready`, `ucinewgame`, `position`, `go`, `stop`, `ponderhit`, `setoption`, `scoredata`, `pgn`, `san`, `quit`.
- Search: `depth`, `movetime`, `nodes`, `wtime`/`btime`, `winc`/`binc`, `infinite`, `ponder`, `searchmoves`, and `go perft <depth>`.
- Diagnostics/utilities: `perft`, `fen`, `pgn`, `san`, `display`/`d`, `eval`, `hashfull`, `threats`, `params`, `pretty`, `bench`, `verify-newgame`, `verifyaccum`, `verifyaccum-sequences`, `verifynull`, `verifydraw`, `verify960`, `verify-movepicker`, `verify-movegen`, `verify-tunables`, `verify-pretty`. The debug-only `verify-see` diagnostic is compiled only by `test-java-see.sh`.
- Offline data filter: `calvin data-debugger <input-file> <output-file>`. Stage 23 aligns parsing, filters, append behavior and 10,000-row batch semantics with Java `DataDebugger`; as in the original Java utility, the final incomplete batch is not written. Run `./calvin/test-java-data-debugger.sh` to verify it.

`scoredata input <file> output <file> [soft <nodes>] [hard <nodes>] [resume <offset>]` runs the native training-data scorer. It allocates 20 workers with 64 MB hash tables each (about 1.28 GB for TT storage), so it is a desktop/offline utility, not an A16-friendly command. It processes full 10,000-row batches like Java, waits up to 15 seconds for each partition future, propagates partition/batch errors, and cancels/joins workers before abandoning a failed batch. Standard and Pretty-mode start/progress summaries include elapsed time, throughput and estimated remaining time. `./calvin/test-scoredata.sh` covers a full batch, Pretty progress, partition errors and a deterministic test-only timeout branch; the test-only timeout override is not enabled in production builds.

## Android build

The project retains its Android NDK build script/workflow for ARM64 Bionic, API 24 and NDK r27c (`27.2.12479018`), using ARMv8-A NEON. The Stage 13 Android build was **not** run in this environment; the verified official network is also required. Do not treat host builds or sanitizer checks as Android verification.

## Search comparison

`compare-depth.py` remains available for matched Java/native searches. The included Stage 3 synthetic depth comparison is historical and predates the Stage 4 TT/tunable changes. Rerun the harness with the same official network, options, positions and limits before drawing conclusions. Zero-weight fixtures test only plumbing and mechanics; they do not measure real evaluation, playing strength or A16 performance.

## Stage 11 — search mechanics differential

The single-thread `Searcher` has now had a focused Java runtime comparison. The test-only oracle and script are `JavaSearchParityDriver.java` and `test-java-search.sh`. The script creates a temporary zero-weight network fixture (not included in the source archive), compiles the unchanged Java production sources and a native debug binary, then compares six iterative-deepening depths on eight positions. The recorded result was 48/48 identical per-depth score/node records, 171/171 identical root-move node counts and 8/8 identical final best moves.

Run it independently with:

```sh
./calvin/test-java-search.sh
```

`test-native.sh` runs the Java move-generation and zero-network search differential scripts when a JDK and C++ compiler are available. The separate `test-java-parallel.sh` checks the documented Lazy SMP result-reduction/lifecycle invariants and records non-zero evaluation-dependent search mismatches. The separate `test-java-see.sh` compares Java and C++ SEE integer values. The zero-weight fixture validates only the covered search mechanics and node accounting; the synthetic non-zero fixture validates only the tested static/incremental evaluation outputs. Neither validates complete search equivalence or playing strength. The official network is still required for meaningful evaluation and strength comparisons.


## Stage 13 — Searcher history and SEE differential

Stage 13 corrected three search bookkeeping details found by comparing native code with Java `Searcher.java`: fail-low previous-move updates now modify quiet history only with the previous mover's side/piece; the LMR continuation update uses the post-move side-to-move; and dynamic-policy eligibility uses the MovePicker's stored quiet classification (`ScoredMove.isQuiet`) rather than a capture/promotion inference.

`test-java-see.sh` compares the Java and native static exchange evaluation integer values on **25,744 legal moves across 967 standard positions**, with zero differences. The test uses a temporary zero-weight network fixture only to initialize the engine and removes it automatically.

**Search is still not at parity.** With the deterministic non-zero synthetic network, Java and C++ search results still differ on start position, Kiwipete, en-passant endgame and middlegame. The start-position depth-4 result now matches after the Stage 13 history corrections, but later iterations diverge. See `VERIFICATION.md` for the recorded per-depth values. These are explicit known failures, not passing tests. The Stage 13 changes do not establish official-NNUE evaluation parity, complete Lazy SMP equivalence, playing strength or Android/device readiness.

## Stage 15 continuation — effective repetition-draw parity

A parent-node search trace exposed a rule mismatch after the previously corrected null-move state: Java `Score.isDoubleRepetition()` treats one prior same-side occurrence as an effective draw, whereas the native board was waiting for two prior matches. That made a repeated qsearch leaf return its static evaluation in C++ instead of Java's draw score. Native `Board::drawn()` now returns on the first prior same-side matching key, within the reversible half-move window.

`verifydraw` and `JavaRepetitionParityDriver.java` exercise a reversible king cycle with a rook retained on the board, so the fixture cannot pass through insufficient-material detection. Both implementations report the returned position as drawn and restore a non-drawn state after undo.

The non-zero synthetic search now matches the final reported score at each tested depth for all four diagnostic positions. Exact node counts still differ at the final depth on Kiwipete (Java 14,013 vs native 14,619) and the en-passant endgame (Java 3,322 vs native 3,550). Aspiration retry reporting differs: Java emits the failed depth-6 Kiwipete attempt separately; native emits the completed depth only. These remaining differences are explicitly not a full search-parity pass. See `VERIFICATION.md`.


## Stage 15 continuation — LMR/PVS depth parity on the synthetic corpus

A direct Java/native trace found that native C++ used the original child depth for the full-window PVS re-search after an LMR deeper/shallower adjustment, while Java reused its mutated `newDepth`. Native search now keeps and reuses the adjusted depth in both re-searches. This fixes the one-ply discrepancy and the previously recorded Kiwipete and en-passant depth-6 node-count differences on the checked non-zero synthetic-network corpus.

Run `./calvin/test-java-nonzero-search.sh` to compare final completed depth 1–6 score/node records, per-root-move node totals and best move for start position, Kiwipete, en-passant endgame and middlegame. The test uses a deterministic temporary synthetic network, not the absent official NNUE. Four-position parity is not universal proof; full Lazy SMP, broader search/tunable differential, official-network, Android and device tests remain open.


## Stage 17 — Java tunable configuration parity

The original Java `EngineConfig` declares 129 `Tunable` fields, but its `getTunables()` API exposes 128. `AspBetaWideningFactor` is a declared internal setting with default 135, but is not exposed as a UCI/SPSA option in Java; native UCI therefore exposes 128 tunables plus five built-in options (133 total). Earlier 134-option/129-exposed-tunable counts are superseded by this source-level audit.

Run `./calvin/test-java-tunables.sh` to compare all 128 exposed definitions, SPSA rows, setter semantics, both boundaries for every tunable (256 updates), six derived SEE values and all 126,990 valid LMR table cells against the Java runtime. `./calvin/test-java-tunable-search.sh` compares 128 one-at-a-time opposite-default perturbations on Kiwipete at completed depth 6; all tested final score/node/best-move records matched Java. Both scripts use temporary synthetic network fixtures, which are not shipped. This is bounded validation, not official-network or playing-strength parity.

### SAN utility (Stage 18)

- `san <uci-move>` prints the Standard Algebraic Notation for one legal move in the current position.
- `san` lists every legal move and its SAN notation.
- `bash calvin/test-java-san.sh` compares native SAN output against the original Java `SAN.fromMove()` runtime on the checked-in test fixtures.


## Stage 19 — PGN move-history export

The native board now records a move-history stack alongside the position-key history. A legal `do_move()` pushes one move and the matching `undo_move()` removes it; null moves are excluded. This means temporary SAN calculations, perft, and search branches unwind without contaminating the committed UCI game line. `position startpos ... moves` and `position fen ... moves` build the history used by the `pgn` UCI command.

`pgn` replays the recorded line from its original FEN and writes Java-compatible default tags and SAN movetext in chronological order. Non-standard initial positions additionally receive PGN `SetUp` and `FEN` tags. Move numbers use the starting FEN's full-move number and side to move.

**Important source defect:** the original `PGN.toPGN(Board)` reverses `Arrays.asList(board.getMoves())`, even though `Board.getMoves()` is a chronological, capacity-sized array whose unused slots are null. The resulting implementation does not correctly serialize an ordinary game. The native exporter implements the intended format using `Board.getPly()`-equivalent actual history length and chronological SAN. The Java parity driver therefore uses the unchanged Java `Board`, `MoveGenerator`, and `SAN` classes as the notation oracle; it does not claim the defective `PGN.toPGN()` method itself passed.

`test-java-pgn.sh` passed six fixtures: an eight-ply opening exported after SAN, perft and a depth-3 search, standard white/black castling, en passant, promotion, an empty start position, and a custom FEN starting with Black to move at move 42. All native PGN output matched the Java Board/SAN oracle byte-for-byte, including tags, move numbering, whitespace and SAN. See `PORT-AUDIT.md` for the exact scope and limitations.


## Stage 20 — Java Pretty console output

The native port now renders the Java Pretty startup banner, engine-information block, and iterative search-info rows. It preserves the Java ANSI colors, italic PV, field widths, score/mate formatting, node/NPS/hashfull formatting and spacing. Interactive terminal detection enables Pretty mode at startup; receiving `uci` disables it, and `setoption name Pretty` / `pretty` controls it thereafter. Ordinary UCI output and `bestmove` remain unchanged when Pretty is disabled.

Run `./calvin/test-java-pretty.sh` to compare the startup block and five representative formatted search rows against the unchanged Java `Pretty` class. The suite uses a temporary synthetic NNUE only to initialize Java/native engine classes; it does not test evaluation parity. Pretty-formatted `scoredata` progress output and the scorer's 15-second future timeout/error behavior remain open.


## Stage 21 — TrainingDataScorer timeout and progress

The native scorer now ports Java's per-partition 15-second future wait, batch/partition exception propagation, worker cancellation/join on failure, and standard/Pretty start and progress summaries. Progress preserves Java's batch-boundary timing and reports total/since-resume/scored/excluded counts, elapsed time, rounded positions per second and ETA. Run `./calvin/test-scoredata.sh` for the full-batch, Pretty-output, failure and accelerated timeout checks. The accelerated timeout uses a test-only compile definition; production remains fixed at 15 seconds. A genuine 15-second overrun and long-run Java/native resume/ETA differential are not claimed.

Stage 22 corrected the native benchmark's measurement window and aggregate NPS integer order to match the original Java `Bench`: only search-call time is accumulated, and NPS uses integer division before multiplication. `test-java-bench.sh` verifies the exact 50-position FEN order and source-level depth/thread/history/warm-up/timing contract. A real depth-10 run remains pending the official NNUE; no performance result is claimed.


## Stage 24 — Java FEN parser compatibility

Native FEN parsing now follows the original Java parser's validation behavior for field splitting/count, rank structure, king counts, turn, castling rights, en-passant syntax and numeric counters. It preserves Java's accepted empty castling field and its Shredder-FEN rook-origin handling. Run `./calvin/test-java-fen.sh` to compare the native parser with the unchanged Java runtime on targeted valid/invalid inputs plus every FEN in `src/test/resources/perft_suite.epd` (162 fixtures in the current corpus). This is a checked-corpus accept/reject differential, not exhaustive proof of all FEN serialization behavior.


## Stage 25 — Java FEN round-trip output

The native UCI `fen` command now matches the unchanged Java `FEN.fromBoard()` conversion for the tested cases. In particular, its full-move field follows the number of moves made since the current Board was created, and its en-passant target rank is derived from side-to-move exactly as Java does. Internal `Board::fen()` remains unchanged so the starting FEN retained for PGN history is preserved. Run `./calvin/test-java-fen-roundtrip.sh` for the 9-case Java/native differential; the existing parser-acceptance suite remains `./calvin/test-java-fen.sh`. This is bounded output parity, not exhaustive FEN serialization proof.


### Stage 26 Perft compatibility

The native `go perft` output now follows Java's `Perft` utility on the checked-in differential corpus: depth one emits only the total, deeper runs emit UCI-sorted root divide rows, and positive depths are not silently capped at ten. Run `bash calvin/test-java-perft.sh` for the Java/native check.


## Stage 27 — UCI command handling

Native UCI dispatch is case-insensitive for command verbs, while option labels and tunable names remain case-sensitive. Go numeric arguments require complete signed 32-bit values; positive-only limits activate as they do in Java. `position` follows Java's `startpos` precedence and FEN/moves label handling. Built-in booleans follow `Boolean.parseBoolean` (`1` is false), and tunable `-1` remains the missing-value sentinel. Unknown commands, the Java `dont` easter egg, and the `help` reference are handled.

Run `bash calvin/test-java-uci-command.sh` for the parser/command regression. This does not claim byte-for-byte UCI equivalence: native whitespace tokenization and exception stack traces differ from Java's implementation.


### Stage 28 — UCI tokenization compatibility

Native UCI tokenization now follows Java `String.trim()` and `String.split(" ")`: only literal spaces separate tokens, interior empty tokens are retained, trailing empty tokens are dropped, and leading/trailing characters <= U+0020 are trimmed. Embedded tabs are not internal separators. Run `bash calvin/test-java-uci-command.sh` for the Java/native parser regression. Java exception stack traces are not reproduced byte-for-byte.

## Stage 29 — UCI command exception recovery

Each native UCI input line is now executed behind a command-level exception boundary. A command that throws reports `info error error processing command ...` and does not prevent later commands from being processed, matching the Java command consumer's recovery boundary. Java stack-trace formatting is not reproduced. `test-java-uci-command.sh` includes a test-only exception injection (`CALVIN_TESTING`) to verify recovery; the injection command is not present in normal builds.

### Stage 30 — UCI stop lifecycle

The native UCI `stop` command now signals cancellation without synchronously joining the search worker, matching Java's `handleStop()` control flow. Commands that mutate the board or searcher state, and `quit`, still join the worker before proceeding. The focused UCI regression covers stop followed by `isready` and shutdown.

### Stage 31 — stop, ponderhit and search-restart regression

The UCI lifecycle test now exercises repeated `stop`, `go ponder infinite` followed by `ponderhit` and `stop`, and replacement of a cancelled infinite search with a depth-1 search. Run `bash calvin/test-java-uci-command.sh`. These are control-flow tests with a temporary zero-weight startup network, not NNUE or strength validation.


### Stage 32 — NNUE SCReLU arithmetic parity

The native SCReLU output layer now matches Java's signed 16-bit intermediate multiplication, 32-bit integer wrap/scaling, and lack of a final score clamp. Run `bash calvin/test-java-screlu.sh` for adversarial Java/native arithmetic checks (signed-short overflow and an output above +20,000 cp). Run `bash calvin/test-java-parallel.sh` for synthetic evaluation, incremental accumulator, Lazy SMP invariants and bounded search diagnostics. Both use deterministic synthetic networks; the official `calvin1024_16b_hobbes_data.nnue` remains absent, so official-network evaluation and strength are not validated.


## Stage 33 — multi-ply NNUE accumulator validation

Run `./calvin/test-java-accum-sequences.sh` to generate a temporary deterministic non-zero synthetic network and verify incremental accumulator updates across multi-ply legal move sequences, full-refresh comparisons, evaluation consistency, and reverse-unmake restoration. The script removes its network and test executable automatically. This validates accumulator mechanics only; the official network is still required for official evaluation parity and playing-strength tests.


### NNUE port verification (Stage 34)

The native port includes a Java/native feature-index differential test: `bash calvin/test-java-feature-index.sh` compares all 3,072 piece/square/colour/perspective/mirror combinations. This is a mapping-level test and does not replace validation with Calvin's official NNUE network.


## Stage 35 NNUE king-state parity

The production accumulator paths now share explicit king-mirror, perspective bucket, and refresh-decision helpers. Run `bash calvin/test-java-king-state.sh` to compare all 128 king-state records and all 8,192 old/new king-square transitions against a Java oracle based on the original NNUE source. The test is host-side and uses a temporary zero network only for native startup; it does not require or validate the official network.

### NNUE input-bucket cache verification

The native port includes a thread-local Finny-style input-bucket cache matching Calvin Java's perspective/mirror/king-bucket separation. Run `bash calvin/test-native-input-bucket-cache.sh` to compare cached refreshes against uncached rebuilds with deterministic synthetic weights and rerun the multi-ply accumulator regression.


### Stage 37 — fused NNUE accumulator updates

The move-update path now uses the same four fused update forms as Java `Accumulator.apply()`: ADD, ADD_SUB, ADD_SUB_SUB, and ADD_ADD_SUB_SUB. Run `bash calvin/test-native-fused-accumulator.sh` to compare the fused production kernel against the sequential signed-16-bit reference across all four forms. This test uses deterministic synthetic weights and does not replace official-network or Android/AArch64 validation.


### Stage 38 — direct Java/native fused-accumulator differential

`bash calvin/test-java-fused-accumulator.sh` compiles the preserved Java production sources and invokes the actual Java `Accumulator.apply()` methods for all four update forms. It compares a deterministic digest of all 1024 accumulator lanes against the native production fused kernel for 192 cases spanning both perspectives, mirrored/unmirrored indexing, and all four update shapes. The test uses deterministic synthetic feature weights; a valid-sized zero network resource is present only to initialize the Java class, not as an evaluation network. This closes the direct Java-runtime arithmetic comparison for these update forms, but does not validate official NNUE loading, complete search parity, or Android/AArch64 execution.


### Stage 39 — move-generated NNUE update regression

Run `bash calvin/test-native-move-generated-accumulator.sh` to exercise explicit quiet, capture, en-passant, promotion, standard castling, and Chess960 castling moves. The test compares the native incremental accumulator with a full rebuild, checks the resulting evaluation, and verifies undo restoration. It uses deterministic synthetic weights and is not an official-network evaluation or direct Java board-move runtime differential.

Stage 40 adds `verifykingrefresh`, a focused regression for real white/black king moves that cross NNUE input buckets, cross the horizontal mirror axis, or stay within the same bucket/mirror state. Run `bash calvin/test-native-king-refresh.sh`. It checks the production refresh predicate, incremental-versus-full accumulator vectors, and undo restoration with deterministic synthetic weights.


## Stage 41 — Java NNUE move-execution lifecycle regression

- Added `JavaMoveExecutionParityDriver.java` and `test-java-move-execution-parity.sh`.
- The driver invokes the original Java `NNUE.makeMove()` before `Board.makeMove()`, then compares both perspective accumulators against a newly constructed `NNUE(board)` full refresh. It repeats the comparison after `NNUE.unmakeMove()` and `Board.unmakeMove()`.
- Eight fixtures cover quiet move, capture, en passant, quiet promotion, capture-promotion, standard castling, Chess960 castling, and a king transition crossing bucket/mirror state.
- The test uses deterministic non-zero synthetic network weights. This validates Java incremental make/unmake lifecycle against Java full refresh; it is not a direct Java-vs-native accumulator-vector comparison and does not establish official-network parity.
- Integrated the Java lifecycle test into `test-native.sh` when a JDK is available.
