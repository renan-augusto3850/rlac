# RLAC Comparative Benchmarks

All benchmarks were executed with `tests/benchmark_codecs.py` (median of 2 runs, kernel `os.wait4` `rusage` telemetry for CPU and Peak RSS memory, and 100% bit-exact PCM verification against the source WAV).

---

## Summary Highlights

| Track | Format | RLAC (`slow`) | FLAC (`-8`) | FLAC (`-12`) | WavPack (`-hh -x3`, MT) | RLAC Enc / Dec Speed |
|---|---|---:|---:|---:|---:|---|
| **Real Hi-Res (`be_moved`)** | 24-bit / 96 kHz / 2 ch | **15.04 MB** (65.47%) | 15.28 MB (66.54%) | 15.02 MB (65.39%) | 15.20 MB (66.16%) | 47.7x / 277.9x RT |
| **Synthetic CD Music** | 16-bit / 44.1 kHz / 2 ch | **1.21 MB** (45.86%) | 1.26 MB (47.63%) | 1.25 MB (47.11%) | 1.20 MB (45.51%) | 153.0x / 438.2x RT |
| **Voice + Silence Bursts** | 16-bit / 48 kHz / 2 ch | **491.6 KB** (17.07%) | 623.3 KB (21.64%) | 607.4 KB (21.09%) | 495.9 KB (17.22%) | 248.3x / 521.1x RT |
| **5.1 Surround** | 24-bit / 48 kHz / 6 ch | **3.83 MB** (55.46%) | 3.87 MB (55.92%) | 3.84 MB (55.51%) | 3.85 MB (55.74%) | 43.8x / 132.6x RT |

---

## Detailed Results

### 1. Real Hi-Res Audio (`be_moved`)
`96000 Hz`, `24-bit PCM`, `2 ch`, `39.88s` — Original: `22,968,620 B` (21.90 MB)

| Codec | Size (B) | Ratio (%) | Saved (%) | bps | Enc (s) | Enc (xRT) | Dec (s) | Dec (xRT) | Dec RAM (MB) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| **FLAC lv.12 (max)** | `15,019,581` | 65.39% | 34.61% | 15.69 | 2.616s | 15.2x | 0.174s | 229.8x | 73.6 |
| **RLAC (slow)** | `15,037,125` | 65.47% | 34.53% | 15.71 | 0.836s | 47.7x | 0.143s | 277.9x | 28.9 |
| **RLAC (normal)** | `15,162,273` | 66.01% | 33.99% | 15.84 | 0.721s | 55.3x | 0.131s | 305.2x | 28.5 |
| **WavPack (-hh -x3, MT)** | `15,197,010` | 66.16% | 33.84% | 15.88 | 1.753s | 22.7x | 0.217s | 184.0x | 7.4 |
| **FLAC lv.8 (high)** | `15,284,092` | 66.54% | 33.46% | 15.97 | 0.426s | 93.7x | 0.158s | 253.1x | 73.8 |
| **WavPack (-h, MT)** | `15,355,444` | 66.85% | 33.15% | 16.04 | 0.333s | 119.8x | 0.159s | 250.1x | 7.5 |
| **TTA (True Audio)** | `15,376,509` | 66.95% | 33.05% | 16.07 | 0.330s | 121.0x | 0.243s | 163.8x | 90.1 |
| **ALAC (Apple Lossless)** | `15,864,289` | 69.07% | 30.93% | 16.58 | 0.527s | 75.7x | 0.239s | 166.9x | 73.3 |

### 2. Synthetic CD Music (`16-bit / 44.1 kHz / Stereo`)
`44100 Hz`, `16-bit PCM`, `2 ch`, `15.00s` — Original: `2,646,044 B` (2.52 MB)

| Codec | Size (B) | Ratio (%) | Saved (%) | bps | Enc (s) | Enc (xRT) | Dec (s) | Dec (xRT) | Dec RAM (MB) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| **WavPack (-hh -x3, MT)** | `1,204,266` | 45.51% | 54.49% | 7.28 | 0.260s | 57.6x | 0.032s | 469.7x | 6.2 |
| **RLAC (slow)** | `1,213,589` | 45.86% | 54.14% | 7.34 | 0.098s | 153.0x | 0.034s | 438.2x | 16.6 |
| **RLAC (normal)** | `1,216,751` | 45.98% | 54.02% | 7.36 | 0.093s | 161.0x | 0.034s | 443.9x | 16.4 |
| **TTA (True Audio)** | `1,227,029` | 46.37% | 53.63% | 7.42 | 0.181s | 83.0x | 0.132s | 113.3x | 77.4 |
| **FLAC lv.12 (max)** | `1,246,578` | 47.11% | 52.89% | 7.54 | 0.477s | 31.5x | 0.124s | 121.4x | 72.2 |
| **FLAC lv.8 (high)** | `1,260,244` | 47.63% | 52.37% | 7.62 | 0.237s | 63.3x | 0.154s | 97.5x | 72.6 |
| **ALAC (Apple Lossless)** | `1,260,434` | 47.63% | 52.37% | 7.62 | 0.217s | 69.2x | 0.140s | 107.1x | 72.8 |

### 3. Voice + Silence Bursts (`16-bit / 48 kHz / Stereo`)
`48000 Hz`, `16-bit PCM`, `2 ch`, `15.00s` — Original: `2,880,044 B` (2.75 MB)

| Codec | Size (B) | Ratio (%) | Saved (%) | bps | Enc (s) | Enc (xRT) | Dec (s) | Dec (xRT) | Dec RAM (MB) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| **RLAC (slow)** | `491,578` | 17.07% | 82.93% | 2.73 | 0.060s | 248.3x | 0.029s | 521.1x | 16.1 |
| **RLAC (normal)** | `492,819` | 17.11% | 82.89% | 2.74 | 0.060s | 248.2x | 0.028s | 543.2x | 16.2 |
| **WavPack (-hh -x3, MT)** | `495,904` | 17.22% | 82.78% | 2.76 | 0.262s | 57.3x | 0.029s | 512.5x | 6.1 |
| **FLAC lv.12 (max)** | `607,445` | 21.09% | 78.91% | 3.37 | 0.366s | 41.0x | 0.122s | 122.5x | 72.6 |
| **ALAC (Apple Lossless)** | `613,206` | 21.29% | 78.71% | 3.41 | 0.188s | 79.6x | 0.134s | 111.8x | 72.3 |

### 4. Multichannel 5.1 Surround (`24-bit / 48 kHz / 6 ch`)
`48000 Hz`, `24-bit PCM`, `6 ch`, `8.00s` — Original: `6,912,044 B` (6.59 MB)

| Codec | Size (B) | Ratio (%) | Saved (%) | bps | Enc (s) | Enc (xRT) | Dec (s) | Dec (xRT) | Dec RAM (MB) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| **RLAC (slow)** | `3,833,329` | 55.46% | 44.54% | 13.31 | 0.183s | 43.8x | 0.060s | 132.6x | 25.7 |
| **RLAC (normal)** | `3,833,928` | 55.47% | 44.53% | 13.31 | 0.167s | 48.0x | 0.055s | 145.8x | 27.8 |
| **FLAC lv.12 (max)** | `3,837,059` | 55.51% | 44.49% | 13.32 | 0.684s | 11.7x | 0.129s | 61.9x | 74.5 |
| **WavPack (-hh -x3, MT)** | `3,852,956` | 55.74% | 44.26% | 13.38 | 0.631s | 12.7x | 0.069s | 116.4x | 4.8 |
| **ALAC (Apple Lossless)** | `4,167,828` | 60.30% | 39.70% | 14.47 | 0.234s | 34.2x | 0.150s | 53.3x | 73.3 |

### 5. IEEE Float 32-bit (`48 kHz / Stereo`)
`48000 Hz`, `Float32`, `2 ch`, `10.00s` — Original: `3,840,044 B` (3.66 MB)

| Codec | Size (B) | Ratio (%) | Saved (%) | bps | Enc (s) | Enc (xRT) | Dec (s) | Dec (xRT) | Dec RAM (MB) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| **WavPack (-hh -x3, MT)** | `2,235,520` | 58.22% | 41.78% | 18.63 | 0.213s | 47.0x | 0.031s | 322.2x | 7.9 |
| **RLAC (normal)** | `3,196,149` | 83.23% | 16.77% | 26.63 | 0.077s | 129.8x | 0.024s | 412.0x | 15.2 |
| **RLAC (slow)** | `3,197,213` | 83.26% | 16.74% | 26.64 | 0.082s | 121.7x | 0.024s | 419.2x | 16.2 |

*Note: FLAC, ALAC, and TTA do not support IEEE Float 32-bit. Dedicated float exponent/mantissa compression is planned in the [Future Roadmap](ROADMAP.md).*

---

## Reproducing Benchmarks

```bash
python3 tests/benchmark_codecs.py --runs 3
python3 tests/benchmark_codecs.py --input /path/to/your_wavs --no-synthetic --runs 3
```
