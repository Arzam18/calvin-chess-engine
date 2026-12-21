# Calvin 16-bucket Hobbes-data NNUE port

This port follows the updated Java configuration in `src/main/java/com/kelseyde/calvin/evaluation/NNUE.java` from the uploaded repository.

## Architecture copied into native C++

- Network resource: `calvin1024_16b_hobbes_data.nnue`
- Feature inputs: 768 (2 colours × 6 piece types × 64 squares)
- Hidden layer: 1024 signed 16-bit accumulators per perspective
- Input buckets: 16
- Horizontal mirroring: enabled; mirror feature squares when the perspective king is on files e-h
- Activation: SCReLU
- Quantisations: QA=255 and QB=64
- Output scale: 153

The 64-entry king-bucket map in `calvin.cpp` is copied square-for-square from the Java `inputBuckets` array. The black perspective is rank-flipped before bucket lookup. The same mirror decision and bucket-transition refresh rule apply to both perspectives.

## Serialized network layout

The Java loader reads little-endian signed 16-bit values in this order:

1. `16 × 768 × 1024` input weights, bucket-major
2. `1024` input biases
3. `2048` output weights (us perspective then them perspective)
4. `1` output bias

Payload length: **25,171,970 bytes**. The GitHub resource page displays the model as 24 MB. The native loader accepts either the exact Java payload length or the corresponding 64-byte padded length (**25,172,032 bytes**); Java's loader ignores trailing padding after the output bias.

The C++ SCReLU path preserves Java's signed-16-bit intermediate multiplication, 32-bit wrapping, integer division order, and final output scale.

## Network download and outstanding validation

The user-provided source ZIP does not contain the binary weights. The Android workflow downloads `calvin1024_16b_hobbes_data.nnue` directly from the requested Arzam18 repository at build time, checks the expected length, and prints the SHA-256. The repository variable `CALVIN_EXPECTED_NET_SHA256` can be set after the first trusted download to enforce a hash pin on subsequent builds.

The actual binary could not be downloaded into this environment, so no official SHA-256 or real-weight Java/native evaluation result is claimed. Synthetic 16-bucket weights were used only for arithmetic, accumulator, host-build and UCI tests. Do not use a synthetic network for playing-strength or tournament testing.
