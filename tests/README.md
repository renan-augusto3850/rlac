# RLAC Validation, Security & Benchmark Suite

This directory contains the automated Python validation infrastructure for the **RLAC** lossless audio codec (`librlac++` and the `encode`/`decode` CLI binaries). It covers **bit-exact edge cases**, **failure and corruption resilience**, **security auditing with sanitizers and structural fuzzing**, and **comparative benchmarking** against modern lossless codecs.

---

## File Structure

| File | Responsibility |
|---|---|
| `run_all.py` | Unified test runner that executes all suites and generates `reports/consolidated_summary.md`. |
| `test_edge_cases.py` | Functional bit-exact validation (8/16/24/32-bit integer PCM, IEEE Float32 with `-0.0f` / `>0 dBFS` / subnormals, 1–255 channels, custom 16/32-bit sample rates, block/frame boundaries `0..600k` samples, `k=31` silence partitions, `k=30` verbatim partitions, RLE, wasted bits, `fast`/`normal`/`slow` presets, `WAVEFORMATEXTENSIBLE`, odd-sized chunks). |
| `cpp_api_harness.cpp` | C++ test driver compiled on demand in `tests/.build/` to validate internal `librlac++` APIs: `RLAC_StreamDecoder::seek_to_sample`, `RLAC_Metadata` TLV (`LYRICS`, `TIMED_COMMENT`, binary `COVER_ART`, `PROVENANCE_ID`), and `rlac::decoder::decode`. |
| `test_failures.py` | Resilience against malformed/truncated WAV inputs, invalid signatures, unsupported format versions, `FRAME_SYNC_CODE` / `CRC-8` / `CRC-16` / PCM `MD5` corruption, progressive stream truncation, and I/O failures (verifying zero residual output files). |
| `test_security.py` | Defensive security audit: crafts malicious frames with **recalculated valid CRC-8 and CRC-16** to test for Out-of-Bounds (OOB) reads/writes, arithmetic/shift Undefined Behavior, infinite loops (RLE/Rice), allocation bombs (OOM guarded via `RLIMIT_AS`), and mutational fuzzing under **ASan / UBSan**. |
| `benchmark_codecs.py` | Comparative benchmark measuring **compressed size (`%` and `bps`)**, **encode/decode wall time (`s` and `Nx` realtime)**, **CPU usage (`%` and `CPU-s`)**, and **Peak RSS memory (MB via kernel `rusage`)** against **FLAC**, **WavPack**, **ALAC**, **TTA**, and other installed codecs. |
| `common.py` | Shared utilities: `os.wait4` (`rusage`) telemetry, bit-exact WAV reader/writer, synthetic signal generators (`numpy`), and RLAC binary frame/header builders (`CRC-8 0x07` / `CRC-16 0x8005`). |

---

## Prerequisites

- **Python 3.10+** with `numpy` (no `pytest` or other third-party packages required).
- **C++17 compiler** (`g++` with `-pthread` and `-fsanitize=address,undefined` support).
- **Optional external codecs automatically detected for benchmarking:**
  - `wavpack` / `wvunpack` (native single-thread and multithread `--threads`)
  - `ffmpeg` (FLAC levels `0, 5, 8, 12`, Apple Lossless `ALAC`, True Audio `TTA`)
  - Native `flac` CLI and `mac` (Monkey's Audio), if available in `PATH`.

---

## Usage

Run from the repository root:

### 1. Full Suite (Validation + Security + Benchmark)
```bash
python3 tests/run_all.py
```

Useful options:
```bash
# Quick execution (faster benchmark settings and reduced fuzzing iterations)
python3 tests/run_all.py --quick

# Functional, failure, and security suites only (skip comparative benchmark)
python3 tests/run_all.py --skip-benchmark

# Enable sanitizers across all suites
python3 tests/run_all.py --sanitizers-everywhere --skip-benchmark
```

### 2. Individual Suites

**Edge Cases & C++ API:**
```bash
python3 tests/test_edge_cases.py
python3 tests/test_edge_cases.py --sanitizers
```

**Failures, Corruption & I/O:**
```bash
python3 tests/test_failures.py
python3 tests/test_failures.py --sanitizers
```

**Security Audit & Structural Fuzzing (sanitizers enabled by default):**
```bash
python3 tests/test_security.py
python3 tests/test_security.py --fuzz-iterations 200
```

**Comparative Codec Benchmark:**
```bash
# Run on real audio found in the workspace plus synthetic corpus
python3 tests/benchmark_codecs.py --runs 3

# Benchmark exclusively on custom WAV files or directories
python3 tests/benchmark_codecs.py --input /path/to/wav_corpus --no-synthetic --runs 3
```

---

## Generated Reports

Structured reports are written to `tests/reports/`:
- `consolidated_summary.md` — Unified executive summary of pass/fail status and findings.
- `benchmark_report.md` — Per-track Markdown benchmark tables sorted by compression efficiency.
- `benchmark_results.csv` / `benchmark_results.json` — Raw telemetry data (time, CPU%, RAM MB, bps).
- `edge_cases_results.json`, `failures_results.json`, `security_results.json` — Detailed diagnostics per test case.
