# Calvin 6.1.1 — 16-bucket Hobbes-data NNUE port

## What this source package changes

This is a real C++ source update, not a Python-only packaging pass. The native implementation in `calvin/calvin.cpp` now matches the uploaded Java NNUE configuration:

- Network resource: `calvin1024_16b_hobbes_data.nnue`
- Feature inputs: 768
- Hidden layer: 1024
- Input buckets: 16, using the exact 64-entry Java bucket map
- Horizontal mirroring: enabled
- Activation: SCReLU
- Quantisation: QA=255, QB=64
- Output scale: 153

The corresponding `src/main/java/com/kelseyde/calvin/evaluation/NNUE.java` is copied from the user's uploaded repository.

## Network retrieval and validation

The uploaded source ZIP did not include the binary network. The requested GitHub file page identifies the network as 24 MB. The Android GitHub Actions workflow now downloads the exact named file from the specified Arzam18 repository into `src/main/resources/` before building, validates its length, and prints its SHA-256.

Expected Java payload length from the model dimensions: **25,171,970 bytes**. The native loader also accepts the 64-byte padded length **25,172,032 bytes**. These are derived from the Java serialization layout; they do not claim a verified hash for the official network.

The workflow supports an optional repository variable named `CALVIN_EXPECTED_NET_SHA256`. After the first successful download, record the printed SHA-256 as that variable to pin future builds. The binary was not available to this environment, so its actual hash and real-weight Java/native parity are not claimed here.

For a local build, place the unmodified network at `src/main/resources/calvin1024_16b_hobbes_data.nnue` or `calvin/calvin1024_16b_hobbes_data.nnue` before running `calvin/build-android.sh`.

## Validation completed with synthetic test weights

The following source-level and fixture checks passed:

- Java/native feature-index parity across all 3,072 feature-index combinations.
- Java/native SCReLU arithmetic fixtures, including signed wrapping and output scaling.
- 16-bucket cache / mirror refresh tests and accumulator sequence make/unmake tests.
- Fused-versus-sequential accumulator tests, including the four Java update forms.
- Move-generated accumulator tests covering quiet moves, captures, en-passant, promotions, standard castling and Chess960 castling.
- Host Clang C++17 build and UCI smoke/search checks using synthetic weights.
- CMake configuration with a synthetic network of the expected payload length.
- Shell syntax and workflow YAML parsing.

`test-java-parallel.sh` did not finish within the available run window and remains incomplete, not passed.

## Before tournament use

1. Run the Android GitHub Actions workflow. It downloads and validates the official network before compiling.
2. Confirm the action prints the expected model size and SHA-256 and the Android ARM64 build succeeds.
3. Check the artifact is AArch64, uses the intended NEON baseline, has 16 KiB page alignment and no `libc++_shared.so` dependency.
4. On the phone, run `uci`, `isready`, `position startpos`, and `go depth 10`; confirm a legal `bestmove` and no crash.
5. Run real-network Java/native evaluation parity and a short paired match against the previous Calvin build before entering a full tournament.

A host build with synthetic weights or a successful Android compile alone is not a tournament release. Real-network parity and physical-device stability remain mandatory.
