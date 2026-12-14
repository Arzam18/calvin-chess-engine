# Current archive audit — 14 December 2026

The uploaded archive contains the 62-file Java production source tree and an earlier, explicitly first-stage C++ conversion. It does **not** contain `src/main/resources/calvin1024_8b.nnue` or `calvin/calvin1024_8b.nnue`. A clean CMake configure of this exact archive therefore stops at the required-network check; no build or runtime result can be reproduced from this ZIP alone. The earlier host-verification results recorded below are historical notes from the prior conversion session, not a fresh verification of this uploaded archive.

The native conversion is not feature-complete. Its own `README.md` lists major missing components; the source-to-source audit is summarized in `PORT-AUDIT.md`. The engine must not be described as a full Calvin 6.2.0 port or strength-equivalent to the Java source at this stage.

Calvin C++ port — verification record (initial stage)

Source examined
- Uploaded archive: calvin-chess-engine-main.zip
- Maven version: 6.2.0-SNAPSHOT
- Original Java sources: 62 files
- Original network: src/main/resources/calvin1024_8b.nnue (12,589,120 bytes)
- Original and native-folder network SHA-256: 85959e702a2147cceaf6829a6933211865e2c271d434f394ac46063b90f7a6b3
- License: MIT

Native implementation
- Flat source directory: calvin/
- Network model parameters match Java NNUE.java: input 768, hidden 1024, 8 king buckets, horizontal mirror, SCReLU, quantisations 255/64, scale 400.
- Network byte layout follows Java Network.java: little-endian input weights, input biases, two output-weight vectors, output bias. Extra trailing bytes are ignored, matching Java's sequential reads.
- ARM64 kernel uses NEON 16-bit accumulator arithmetic. No SDOT/UDOT claim is made because source layer weights/activations are int16.

Remaining verification / porting work
- Android NDK build and ELF/disassembly verification in GitHub Actions.
- ARM64 runtime and Samsung Galaxy A16 DroidFish test, including NPS comparison.
- Java-vs-C++ move-selection and strength testing; exact search parity is not claimed.
- Port the remaining Calvin search-history/correction features, Lazy SMP, and Chess960/DFRC.

Host verification results (12 December 2026)
- CMake Release build: passed with host GCC 14.2.
- UCI handshake and `isready`: passed.
- Standard perft suite:
  - Start position depth 4: 197,281.
  - Kiwipete position depth 3: 97,862.
  - En-passant endgame position depth 4: 43,238.
  - Promotion/castling position depth 3: 9,467.
  - Perft position 5 depth 3: 62,379.
  - Perft position 6 depth 3: 89,890.
- `test-native.sh`: passed all built-in checks.
- CTest UCI smoke test: passed (1/1).
- AddressSanitizer + UndefinedBehaviorSanitizer build: all native checks passed.
- The AArch64 embedded-network assembly source assembled to an ELF64 AArch64 object with Clang; this is not a full Android C++ link.
- Incremental NNUE accumulator updates were checked for every legal child move across starting, castling-rich, en-passant, promotion, and rook/king test positions; all matched a full accumulator rebuild byte-for-byte.
- NNUE output matched Java engine results exactly on six tested positions: +29, -103, +42, +70, -18, and -164 cp.
- Native UCI depth-8 search completed and emitted iterative info plus bestmove.

Not performed in this environment
- Android NDK build/ELF verification; NDK r27c is not installed in this runtime. The manual workflow is included for the user's GitHub Actions run.
- ARM64 runtime or Samsung Galaxy A16 performance testing.
- Java-vs-C++ move-selection parity; the simplified native search is not claimed to be feature-for-feature or strength equivalent.
