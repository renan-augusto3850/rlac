# RLAC — Renan Lossless Audio Codec

**DISCLAIMER**: The format and API specification are not finished and are subject to change, please use only for testing until a stable release.

**RLAC** (*Renan Lossless Audio Codec*) is a modern, standalone, multithreaded **lossless audio codec** written in C++17 with zero external dependencies. Built for high-efficiency lossless music streaming and large-scale local archiving, RLAC combines competitive compression ratios, fast streaming playback and encoding, and strict end-to-end bit-exact verification.

---

## Key Features

- **100% Bit-Exact Lossless Audio:** Supports 8, 16, 24, and 32-bit integer PCM as well as bit-exact 32-bit IEEE floating-point audio, from mono up to 255 channels and arbitrary sample rates.
- **High Compression Efficiency:** Combines adaptive block segmentation, high-order linear prediction, multi-mode stereo decorrelation, and partitioned entropy coding with automatic silence and verbatim handling to avoid expansion on noise.
- **Fast & Streaming-Ready:** Frame-level multithreading for both encoding and decoding, low-memory streaming I/O, and fast sample-accurate seeking.
- **End-to-End Integrity & Security:** Dual-layer frame checksums (header and payload) paired with a full-stream MD5 audio checksum, backed by a security-hardened decoder validated against malformed files and fuzzing.
- **Rich Extensible Metadata:** Native structured metadata supporting standard music tags, provenance fields, Vorbis comments, synchronized/plain lyrics, and timed comments.
- **Zero Dependencies:** Pure C++17 library (`librlac++`) and CLI tools that compile cleanly with `g++` and `make`.

---

## Building

Requires a C++17 compiler (`g++` with `-pthread`) and `make`:

```bash
make -j
```

This produces `src/bin/encode` and `src/bin/decode`. To clean build artifacts:

```bash
make clean
```

---

## Quick CLI Usage

**Encode WAV to RLAC:**
```bash
./src/bin/encode input.wav output.rlac [fast|normal|slow]
```

**Decode RLAC to WAV:**
```bash
./src/bin/decode input.rlac output.wav
```

---

## Documentation & Guides

- **[Benchmarks](guides/BENCHMARKS.md)** — Comparative size, speed, CPU, and RAM benchmarks against FLAC, WavPack, ALAC, and TTA (100% bit-exact verified).
- **[C++ API Guide](guides/API.md)** — Streaming encode/decode, sample-accurate seeking, and metadata usage examples for `librlac++`.
- **[Future Roadmap](guides/ROADMAP.md)** — Planned features not yet included in this release (improved Float32 compression, object-based spatial audio, `xslow`/`2xslow` presets, Hi-Res optimizations, and formal LaTeX specification).
- **[Validation & Security Suite](tests/README.md)** — Automated edge-case (`68/68`), corruption/I/O (`55/55`), and sanitizer/fuzzing (`17/17`) test suites.

---

## License

RLAC is licensed under the [Apache License 2.0](LICENSE).

### Third-Party Notice

`src/librlac++/md5.h` and `src/librlac++/md5.cpp` are based on a public-domain (Unlicense) RFC 1321 MD5 implementation.
