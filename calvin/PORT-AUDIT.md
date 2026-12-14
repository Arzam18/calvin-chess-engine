# Calvin 6.2.0-SNAPSHOT — Native Port Audit

**Audit date:** 14 December 2026  
**Input:** `calvin-chess-engine-main (1).zip`  
**Purpose:** Establish the actual native-port coverage before continuing the Java-to-C++ conversion.

## 1. What is in the archive

| Component | Observed contents |
|---|---:|
| Java production source | 62 `.java` files; 10,320 lines; 396,575 bytes |
| Java unit-test source | 26 `.java` files |
| Native implementation | One `calvin/calvin.cpp`; 736 lines; 43,054 bytes |
| Native build/support | CMake, Android build script, assembly embed template, shell test, README, verification notes |
| Native NNUE binary | **Absent** |

The original Java source tree is present and was not changed by this audit. The native C++ conversion is a compact, separately implemented first stage; it is not a mechanical or feature-complete translation of the Java project.

## 2. Native functionality present in the first-stage implementation

Source inspection confirms implementations for:

- Standard-chess board representation and make/unmake operations.
- Standard legal move generation, standard castling, en passant, promotion, and FEN parsing/output.
- Zobrist hashing, repetition/fifty-move/insufficient-material draw checks, and perft.
- Calvin's described 768-input, 1024-hidden, eight-king-bucket SCReLU NNUE layout, plus scalar/AArch64 NEON accumulation code.
- A compact transposition table, iterative deepening, PVS-style alpha-beta, quiescence, null-move pruning, LMR, basic quiet history, and two killer slots.
- A limited UCI loop with `Hash`, `Threads` (fixed to one), position/go/stop, perft, board/FEN display, eval, and accumulator self-check commands.

These findings describe code presence, not a fresh correctness or strength certification.

## 3. Confirmed parity gaps

### Search and move ordering

The Java `Searcher`, `SearchHistory`, `SearchStack`, `ThreadData`, and `ParallelSearcher` are substantially richer than the native search implementation. The native code currently has no full translation of:

- Lazy SMP and independent search workers.
- The configurable aspiration-window strategy and fail-high depth behavior.
- Correction-history evaluation (hash, pawn/non-pawn and counter/piece-to correction terms) and complexity tracking.
- The source search's full reverse-futility, razoring, verified null-move, futility, history, late-move, and SEE-based pruning/reduction decisions.
- The source's detailed LMR policy, PV/cut-node handling, history-score scaling, fail-high counts, and hindsight reductions/extensions.
- Singular/double/negative extensions and the source's TT-PV/depth/bound interactions.
- Capture history, continuation history, counter moves, and the full staged move-picker ordering.
- Calvin's search-stack state and history lifecycle across moves/searches.

The current native `move_score()` is a simple TT/capture/promotion/killer/quiet-history score and its LMR is a small logarithmic formula. That is not the same algorithm as the Java search.

### Board and chess variants

- The native board stores only the four standard castling-right bits.
- No dynamic rook-origin castling rights or Chess960 castling move semantics are implemented.
- No DFRC position setup/support is implemented.
- Therefore Chess960/DFRC functionality present in the Java engine is absent from this native implementation.

### Engine management and UCI

- Native `Threads` is fixed at one; Java has `ThreadConfig` and `ParallelSearcher`.
- Native clock allocation is a simplified `remaining_time / moves_to_go + 0.8 * increment` budget. It does not translate `SearchLimits` and the Java `EngineConfig` time-management/stability logic.
- Native UCI advertises only `Hash` and `Threads`; the Java implementation includes a much larger set of tunable parameters and variant/ponder/pretty-print options.
- Native implementation does not provide full pondering/ponderhit behavior or the complete Java command/configuration surface.

### Utilities and supporting source classes

The native source does not provide equivalents for all Java production classes, including the full Java `Bench`, SAN/PGN notation utilities, pretty-print subsystem, training-data debugger/scorer, or the Java-specific diagnostics and configuration layer. These need an explicit keep/port decision and must not be silently omitted from a claimed 100% port.

## 4. NNUE input defect in this archive

The native `CMakeLists.txt` and Android script require `calvin1024_8b.nnue`. The uploaded archive has no such file in either `calvin/` or `src/main/resources/`. Running CMake against the uploaded archive fails during configuration with:

```text
Missing Calvin NNUE file: .../calvin/calvin1024_8b.nnue
```

The prior `VERIFICATION.md` records the expected original network as 12,589,120 bytes with SHA-256:

`85959e702a2147cceaf6829a6933211865e2c271d434f394ac46063b90f7a6b3`

The updated build configuration accepts the original network in either `calvin/` or `src/main/resources/`, or via `CALVIN_NET_FILE` / `-DCALVIN_NET_FILE=...`, and rejects a mismatching file. No fabricated or zero-filled network is included.

## 5. Validation status

| Check | Status for this uploaded archive |
|---|---|
| Original Java source retained | Confirmed |
| Java production/test inventory | Counted |
| Native scope/known omissions | Audited |
| C++17 host syntax check | Passed after fixing the sidecar-loader offset redeclaration |
| Clean CMake configure | **Blocked as expected: real NNUE absent**; diagnostic now explains both supported network locations |
| Host sidecar-path compile | Passed using a temporary zero-weight fixture (not a usable network) |
| Start position perft depth 4 | Passed: 197,281 nodes |
| Kiwipete perft depth 3 | Passed: 97,862 nodes |
| Accumulator update self-check | Passed with the zero-weight fixture; this checks update mechanics only |
| Exact NNUE evaluation parity rerun | Blocked: real NNUE absent |
| Android NDK r27c build / ELF verification | Not run |
| Galaxy A16 / DroidFish runtime test | Not run |
| Playing-strength parity | Not established |

The old verification notes in this source archive are retained for traceability, but they must not be read as proof that this re-uploaded ZIP is independently buildable.

## 6. Required completion order

1. Restore and verify the exact original NNUE network, without replacing or regenerating it.
2. Finish board/rules parity, especially Chess960 and DFRC castling/FEN/UCI behavior.
3. Port the evaluation lifecycle and feature-cache behavior and rerun exact Java-vs-C++ score/accumulator comparisons.
4. Translate the complete search stack, TT semantics, staged move picker, histories/correction tables, pruning/reductions/extensions, aspiration, Lazy SMP, and time management.
5. Port the complete UCI/configuration surface and decide every remaining Java production utility explicitly.
6. Translate the Java unit-test coverage into native tests; add perft, SEE, move-picker, TT, variant, and randomized make/unmake tests.
7. Run host sanitizers and differential tests against the original Java implementation, then Android NDK r27c build/ELF checks, DroidFish runtime tests, and paired-game strength testing.

**Conclusion:** the uploaded native folder is a useful working first stage, but it does not yet satisfy full Calvin feature/algorithm parity. The original Java sources provide the reference needed to complete the port; the missing NNUE binary currently prevents a reproducible native build and evaluation verification.
