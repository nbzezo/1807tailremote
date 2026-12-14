# TailRTC fuzz targets

libFuzzer harnesses for the parsers that read untrusted network input:

| Target | Input |
| :--- | :--- |
| `fuzz_sdp` | SDP offer text posted by the browser |
| `fuzz_stun` | UDP datagram: packet demux + STUN binding request/response |
| `fuzz_rtcp` | Compound RTCP + TWCC feedback into the bandwidth estimator |
| `fuzz_sctp` | SCTP-over-DTLS packets (length-prefixed sequence, CRC32c patched in) |

They are built only with `-DTAILRTC_BUILD_FUZZERS=ON` and Clang, so release builds are unchanged.

```sh
./tailrtc/scripts/build_mbedtls_min.sh
CC=clang cmake -S tailrtc -B build-fuzz -DTAILRTC_BUILD_TESTS=OFF -DTAILRTC_BUILD_FUZZERS=ON
cmake --build build-fuzz --parallel
./build-fuzz/fuzz_sdp -max_total_time=300 corpus-sdp/
```

On Ubuntu the libFuzzer runtime comes from `libclang-rt-18-dev`. CI (`ci-checks.yml`) runs every
target for 60 seconds per change.
