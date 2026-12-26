#!/usr/bin/env python3
# Copyright 2026 Renan Augusto
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#     http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.

"""
RLAC Edge-Case and Bit-Exact Roundtrip Validation Suite.

Systematically validates:
1. Bit depths: 8-bit unsigned, 16-bit, 24-bit, 32-bit integer, and 32-bit IEEE Float.
2. Special Float32 values: -0.0f vs +0.0f, headroom > 0 dBFS (±12.5f), and subnormals (1e-40f).
3. Sample rates: standard table (44.1k, 48k, 96k, 192k), custom 16-bit (8k, 22.05k, 65535), and custom 32-bit (88.2k, 176.4k, 384k).
4. Multichannel topologies: 1 (mono), 2 (stereo), 3 (odd), 6 (5.1), 8 (7.1), 12 (7.1.4), 32, and 255 channels (maximum Atmos/object limit).
5. Stereo correlation modes: L=R, L=-R, active L + silent R, silent L + active R, and independent L/R.
6. Exact sample/block/frame/LPC boundaries: 0, 1, 2, 15, 31, 32, 33, 511, 512, 513, 4096, 32767, 32768, 32769, and multi-batch streaming (> 550k samples).
7. Pathological signals: 100% silence (k=31), bursts, constant DC (RLE), ramp/parabola/Nyquist (fixed predictors), wasted bits (4/8/12 zero LSBs), full-scale white noise, and INT_MIN/INT_MAX extremes.
8. Speed presets: fast, normal, and slow.
9. WAV container variations: WAVEFORMATEXTENSIBLE (0xFFFE), JUNK/LIST chunks, and odd-sized chunks with a padding byte.
10. C++ API (seek_to_sample, RLAC_Metadata TLV, UTF-8 LYRICS, TIMED_COMMENT, in-memory decoding).
"""

from __future__ import annotations

import argparse
import json
import shutil
import struct
import sys
import time
from dataclasses import asdict, dataclass
from pathlib import Path
from typing import Callable, List, Optional

import numpy as np

from common import (
    REPORTS_DIR,
    TMP_DIR,
    compare_wav_bit_exact,
    ensure_api_harness,
    ensure_dirs,
    ensure_release_binaries,
    ensure_sanitized_binaries,
    run_measured,
    synth_music_mix,
    synth_speech_bursts,
    write_wav,
)


@dataclass
class EdgeTestResult:
    name: str
    category: str
    passed: bool
    detail: str
    encode_time_s: float = 0.0
    decode_time_s: float = 0.0
    wav_bytes: int = 0
    rlac_bytes: int = 0


class EdgeCaseRunner:
    def __init__(self, sanitized: bool = False, keep_tmp: bool = False, verbose: bool = False):
        ensure_dirs()
        self.sanitized = sanitized
        self.keep_tmp = keep_tmp
        self.verbose = verbose
        if sanitized:
            self.enc_bin, self.dec_bin = ensure_sanitized_binaries()
        else:
            self.enc_bin, self.dec_bin = ensure_release_binaries()
        self.work_dir = TMP_DIR / "edge_cases"
        if self.work_dir.exists():
            shutil.rmtree(self.work_dir)
        self.work_dir.mkdir(parents=True, exist_ok=True)
        self.results: List[EdgeTestResult] = []

    def _roundtrip(
        self,
        name: str,
        category: str,
        wav_path: Path,
        speed: str = "normal",
        expect_zero_samples_reject: bool = False,
        timeout_s: float = 30.0,
    ) -> EdgeTestResult:
        rlac_path = self.work_dir / f"{name}.rlac"
        dec_path = self.work_dir / f"{name}_dec.wav"

        enc_res = run_measured(
            [str(self.enc_bin), str(wav_path), str(rlac_path), speed],
            timeout_s=timeout_s,
            max_vmem_mb=3072 if not self.sanitized else None,
        )

        if expect_zero_samples_reject:
            # For a 0-sample WAV: either the encoder rejects it with a clean error (no crash),
            # or it encodes 0 frames and the decoder rejects/reconstructs it without crashing.
            if enc_res.timed_out or enc_res.crashed:
                res = EdgeTestResult(
                    name=name,
                    category=category,
                    passed=False,
                    detail=f"Encoder hung or crashed on empty WAV (rc={enc_res.returncode}, sig={enc_res.signal_name})",
                    encode_time_s=enc_res.wall_time_s,
                )
                self.results.append(res)
                return res
            if enc_res.returncode != 0:
                res = EdgeTestResult(
                    name=name,
                    category=category,
                    passed=True,
                    detail="Encoder gracefully rejected 0-sample WAV",
                    encode_time_s=enc_res.wall_time_s,
                )
                self.results.append(res)
                return res
            dec_res = run_measured(
                [str(self.dec_bin), str(rlac_path), str(dec_path)],
                timeout_s=timeout_s,
                max_vmem_mb=3072 if not self.sanitized else None,
            )
            if dec_res.timed_out or dec_res.crashed:
                res = EdgeTestResult(
                    name=name,
                    category=category,
                    passed=False,
                    detail=f"Decoder crashed on 0-sample RLAC (rc={dec_res.returncode}, sig={dec_res.signal_name})",
                )
            else:
                res = EdgeTestResult(
                    name=name,
                    category=category,
                    passed=True,
                    detail=f"0-sample input handled without crash (dec rc={dec_res.returncode})",
                )
            self.results.append(res)
            return res

        if enc_res.timed_out or enc_res.crashed or enc_res.returncode != 0:
            err = enc_res.stderr.strip().splitlines()[-1] if enc_res.stderr.strip() else "no stderr"
            detail = (
                f"Encode failed: rc={enc_res.returncode}, timeout={enc_res.timed_out}, "
                f"sig={enc_res.signal_name}, san={enc_res.has_sanitizer_error} ({err})"
            )
            res = EdgeTestResult(name, category, False, detail, enc_res.wall_time_s)
            self.results.append(res)
            return res

        dec_res = run_measured(
            [str(self.dec_bin), str(rlac_path), str(dec_path)],
            timeout_s=timeout_s,
            max_vmem_mb=3072 if not self.sanitized else None,
        )
        if dec_res.timed_out or dec_res.crashed or dec_res.returncode != 0:
            err = dec_res.stderr.strip().splitlines()[-1] if dec_res.stderr.strip() else "no stderr"
            detail = (
                f"Decode failed: rc={dec_res.returncode}, timeout={dec_res.timed_out}, "
                f"sig={dec_res.signal_name}, san={dec_res.has_sanitizer_error} ({err})"
            )
            res = EdgeTestResult(
                name, category, False, detail, enc_res.wall_time_s, dec_res.wall_time_s
            )
            self.results.append(res)
            return res

        exact, cmp_msg = compare_wav_bit_exact(wav_path, dec_path)
        w_sz = wav_path.stat().st_size if wav_path.exists() else 0
        r_sz = rlac_path.stat().st_size if rlac_path.exists() else 0

        if not self.keep_tmp:
            for p in (wav_path, rlac_path, dec_path):
                p.unlink(missing_ok=True)

        res = EdgeTestResult(
            name=name,
            category=category,
            passed=exact,
            detail=cmp_msg,
            encode_time_s=enc_res.wall_time_s,
            decode_time_s=dec_res.wall_time_s,
            wav_bytes=w_sz,
            rlac_bytes=r_sz,
        )
        self.results.append(res)
        return res

    def run_all(self) -> List[EdgeTestResult]:
        self._test_bit_depths_and_float()
        self._test_sample_rates()
        self._test_channel_topologies_and_stereo()
        self._test_frame_and_block_boundaries()
        self._test_signal_pathologies()
        self._test_compression_speeds()
        self._test_wav_container_quirks()
        self._test_cpp_api_harness()
        return self.results

    # 1. Bit Depths & Special Float32 Values
    def _test_bit_depths_and_float(self) -> None:
        cat = "Bit Depths & Float32"
        for bps in (8, 16, 24, 32):
            sig = synth_music_mix(12000, sample_rate=44100, num_channels=2, bits_per_sample=bps)
            wp = write_wav(
                self.work_dir / f"depth_{bps}bit.wav",
                sig,
                num_channels=2,
                sample_rate=44100,
                bits_per_sample=bps,
            )
            self._roundtrip(f"pcm_{bps}bit_music", cat, wp)

        # Standard musical Float32 signal
        f_sig = synth_music_mix(
            12000, sample_rate=48000, num_channels=2, bits_per_sample=32, is_float=True
        )
        wp = write_wav(
            self.work_dir / "float32_music.wav",
            f_sig,
            num_channels=2,
            sample_rate=48000,
            bits_per_sample=32,
            is_float=True,
        )
        self._roundtrip("ieee_float32_music", cat, wp)

        # Special Float32 values: -0.0f vs +0.0f, > 1.0f (+20 dBFS), subnormals
        n_frames = 4096
        special_u32 = np.zeros(n_frames * 2, dtype=np.uint32)
        for i in range(n_frames):
            if i % 8 == 0:
                val_l, val_r = 0x80000000, 0x00000000  # -0.0f and +0.0f
            elif i % 8 == 1:
                val_l = struct.unpack("<I", struct.pack("<f", 12.75))[0]   # > 0 dBFS
                val_r = struct.unpack("<I", struct.pack("<f", -9.375))[0]  # < 0 dBFS
            elif i % 8 == 2:
                val_l = 0x00000001  # smallest positive subnormal (~1.4e-45)
                val_r = 0x80000001  # smallest negative subnormal
            else:
                v = 0.5 * np.sin(2.0 * np.pi * 440.0 * i / 48000.0)
                val_l = struct.unpack("<I", struct.pack("<f", float(v)))[0]
                val_r = struct.unpack("<I", struct.pack("<f", float(-v)))[0]
            special_u32[i * 2] = val_l
            special_u32[i * 2 + 1] = val_r

        wp = write_wav(
            self.work_dir / "float32_special.wav",
            special_u32,
            num_channels=2,
            sample_rate=48000,
            bits_per_sample=32,
            is_float=True,
        )
        self._roundtrip("ieee_float32_neg_zero_headroom_subnormals", cat, wp)

    # 2. Sample Rates (Table 0..3 + Custom 16-bit code 4 + Custom 32-bit code 5)
    def _test_sample_rates(self) -> None:
        cat = "Sample Rates"
        rates = [
            (44100, "std_44100_code0"),
            (48000, "std_48000_code1"),
            (96000, "std_96000_code2_factor2"),
            (192000, "std_192000_code3_factor4"),
            (8000, "custom16_8000_code4"),
            (22050, "custom16_22050_code4"),
            (65535, "custom16_max_65535_code4"),
            (88200, "custom32_88200_code5"),
            (176400, "custom32_176400_code5"),
            (384000, "custom32_384000_code5"),
        ]
        for sr, label in rates:
            n_frames = 9000 if sr < 96000 else 18000
            sig = synth_music_mix(n_frames, sample_rate=sr, num_channels=2, bits_per_sample=16)
            wp = write_wav(
                self.work_dir / f"sr_{label}.wav",
                sig,
                num_channels=2,
                sample_rate=sr,
                bits_per_sample=16,
            )
            self._roundtrip(f"samplerate_{label}", cat, wp)

    # 3. Multichannel Topologies (1..255) and Stereo Modes
    def _test_channel_topologies_and_stereo(self) -> None:
        cat = "Multichannel & Stereo Modes"
        for nch in (1, 2, 3, 6, 8, 12, 32, 255):
            n_frames = 2048 if nch >= 32 else 8192
            sig = synth_music_mix(
                n_frames, sample_rate=48000, num_channels=nch, bits_per_sample=16
            )
            wp = write_wav(
                self.work_dir / f"ch_{nch}.wav",
                sig,
                num_channels=nch,
                sample_rate=48000,
                bits_per_sample=16,
            )
            self._roundtrip(f"channels_{nch}ch", cat, wp, timeout_s=60.0)

        # Targeted stereo correlations to exercise Mid/Side, Left/Side, Right/Side, and Independent modes
        t = np.arange(8192, dtype=np.float64) / 44100.0
        tone_a = np.round(22000.0 * np.sin(2.0 * np.pi * 440.0 * t)).astype(np.int16)
        rng = np.random.default_rng(77)
        noise_b = rng.integers(-20000, 20001, size=8192, dtype=np.int16)
        zeros = np.zeros(8192, dtype=np.int16)

        stereo_cases = [
            ("stereo_identical_L_eq_R", np.column_stack([tone_a, tone_a]).reshape(-1)),
            ("stereo_antiphase_L_eq_negR", np.column_stack([tone_a, -tone_a]).reshape(-1)),
            ("stereo_left_only_R_silent", np.column_stack([tone_a, zeros]).reshape(-1)),
            ("stereo_right_only_L_silent", np.column_stack([zeros, tone_a]).reshape(-1)),
            ("stereo_uncorrelated_tone_noise", np.column_stack([tone_a, noise_b]).reshape(-1)),
        ]
        for label, data in stereo_cases:
            wp = write_wav(
                self.work_dir / f"{label}.wav",
                data,
                num_channels=2,
                sample_rate=44100,
                bits_per_sample=16,
            )
            self._roundtrip(label, cat, wp)

    # 4. Exact Sample, Block, Rice Partition, and Frame Boundaries
    def _test_frame_and_block_boundaries(self) -> None:
        cat = "Block & Frame Boundaries"
        # 0-sample WAV
        wp0 = write_wav(
            self.work_dir / "len_0.wav",
            np.zeros(0, dtype=np.int16),
            num_channels=2,
            sample_rate=44100,
            bits_per_sample=16,
        )
        self._roundtrip("samples_0_empty", cat, wp0, expect_zero_samples_reject=True)

        boundary_counts = [
            1,       # single sample (< minimum order of fixed/LPC predictors)
            2,       # 2 samples
            3,       # 3 samples
            15,      # < MAX_ORDER
            31,      # MAX_ORDER - 1
            32,      # == MAX_ORDER
            33,      # MAX_ORDER + 1
            511,     # MIN_SAMPLES_PER_BLOCK - 1
            512,     # == MIN_SAMPLES_PER_BLOCK / RICE_PARTITION_SIZE
            513,     # 2 Rice partitions (512 + 1)
            4095,    # MAX_SAMPLES_PER_BLOCK - 1
            4096,    # == MAX_SAMPLES_PER_BLOCK
            4097,    # MAX_SAMPLES_PER_BLOCK + 1
            32767,   # MAX_SAMPLES_PER_FRAME - 1
            32768,   # == MAX_SAMPLES_PER_FRAME (1 exact full frame)
            32769,   # 1 full frame + final frame with a single sample
            32800,   # 1 full frame + final frame with 32 samples
            65536,   # 2 exact full frames
            600000,  # Multi-batch parallel processing in RLAC_StreamEncoder
        ]
        for count in boundary_counts:
            sig = synth_music_mix(count, sample_rate=44100, num_channels=2, bits_per_sample=16)
            wp = write_wav(
                self.work_dir / f"len_{count}.wav",
                sig,
                num_channels=2,
                sample_rate=44100,
                bits_per_sample=16,
            )
            self._roundtrip(f"samples_{count}", cat, wp)

    # 5. Signal Pathologies (Silence, RLE/DC, Fixed Predictors, Wasted Bits, Noise, Extremes)
    def _test_signal_pathologies(self) -> None:
        cat = "Pathological Signals & Subsystems"
        n = 16384

        # Pure digital silence (k=31 partitions)
        wp = write_wav(
            self.work_dir / "sig_silence.wav",
            np.zeros(n * 2, dtype=np.int16),
            num_channels=2,
            sample_rate=44100,
            bits_per_sample=16,
        )
        self._roundtrip("signal_pure_silence_k31", cat, wp)

        # Speech bursts + 60% silence
        wp = write_wav(
            self.work_dir / "sig_bursts.wav",
            synth_speech_bursts(40000, sample_rate=44100, num_channels=2, bits_per_sample=16),
            num_channels=2,
            sample_rate=44100,
            bits_per_sample=16,
        )
        self._roundtrip("signal_speech_silence_bursts", cat, wp)

        # Non-zero constant DC offset (exercises DELTA + RLE/k=31)
        dc = np.full(n * 2, 12345, dtype=np.int16)
        wp = write_wav(
            self.work_dir / "sig_dc.wav",
            dc,
            num_channels=2,
            sample_rate=44100,
            bits_per_sample=16,
        )
        self._roundtrip("signal_constant_dc_offset", cat, wp)

        # Linear ramp (exact COEFF_2 predictor) and Nyquist alternation (COEFF_NEGATIVE_1)
        ramp = ((np.arange(n, dtype=np.int64) * 3) % 30000 - 15000).astype(np.int16)
        nyq = np.where(np.arange(n) % 2 == 0, 20000, -20000).astype(np.int16)
        wp = write_wav(
            self.work_dir / "sig_fixed_preds.wav",
            np.column_stack([ramp, nyq]).reshape(-1),
            num_channels=2,
            sample_rate=44100,
            bits_per_sample=16,
        )
        self._roundtrip("signal_linear_ramp_and_nyquist", cat, wp)

        # Isolated Dirac impulse surrounded by silence
        imp = np.zeros(n * 2, dtype=np.int16)
        imp[4096] = 32767
        imp[4097] = -32768
        wp = write_wav(
            self.work_dir / "sig_impulse.wav",
            imp,
            num_channels=2,
            sample_rate=44100,
            bits_per_sample=16,
        )
        self._roundtrip("signal_dirac_impulse", cat, wp)

        # Wasted bits: 16-bit audio shifted left by 8 bits inside a 24-bit container
        sig16 = synth_music_mix(n, sample_rate=48000, num_channels=2, bits_per_sample=16)
        wasted24 = sig16.astype(np.int32) << 8
        wp = write_wav(
            self.work_dir / "sig_wasted24.wav",
            wasted24,
            num_channels=2,
            sample_rate=48000,
            bits_per_sample=24,
        )
        self._roundtrip("signal_24bit_with_8_wasted_bits", cat, wp)

        # Maximum-entropy uniform white noise (incompressible)
        rng = np.random.default_rng(999)
        wn16 = rng.integers(-32768, 32768, size=n * 2, dtype=np.int16)
        wp = write_wav(
            self.work_dir / "sig_whitenoise16.wav",
            wn16,
            num_channels=2,
            sample_rate=44100,
            bits_per_sample=16,
        )
        self._roundtrip("signal_fullscale_white_noise_16bit", cat, wp)

        # Rail-to-rail extremes (INT_MIN / INT_MAX) at 8, 16, 24, and 32 bits
        extremes = [
            (8, np.where(np.arange(4096) % 2 == 0, -128, 127).astype(np.int16)),
            (16, np.where(np.arange(4096) % 2 == 0, -32768, 32767).astype(np.int16)),
            (24, np.where(np.arange(4096) % 2 == 0, -8388608, 8388607).astype(np.int32)),
            (32, np.where(np.arange(4096) % 2 == 0, -2147483648, 2147483647).astype(np.int32)),
        ]
        for bps, arr in extremes:
            wp = write_wav(
                self.work_dir / f"sig_extremes_{bps}b.wav",
                arr,
                num_channels=2,
                sample_rate=44100,
                bits_per_sample=bps,
            )
            self._roundtrip(f"signal_rail_to_rail_extremes_{bps}bit", cat, wp)

    # 6. Speed Presets (fast, normal, slow)
    def _test_compression_speeds(self) -> None:
        cat = "Compression Presets"
        sig = synth_music_mix(45000, sample_rate=48000, num_channels=2, bits_per_sample=24)
        for speed in ("fast", "normal", "slow"):
            wp = write_wav(
                self.work_dir / f"speed_{speed}.wav",
                sig,
                num_channels=2,
                sample_rate=48000,
                bits_per_sample=24,
            )
            self._roundtrip(f"preset_{speed}_24bit", cat, wp, speed=speed)

    # 7. WAV Container Variations
    def _test_wav_container_quirks(self) -> None:
        cat = "WAV Container"
        sig = synth_music_mix(8192, sample_rate=48000, num_channels=2, bits_per_sample=24)

        # WAVEFORMATEXTENSIBLE (0xFFFE)
        wp_ext = write_wav(
            self.work_dir / "wav_extensible.wav",
            sig,
            num_channels=2,
            sample_rate=48000,
            bits_per_sample=24,
            use_extensible=True,
        )
        self._roundtrip("wav_format_extensible_0xFFFE", cat, wp_ext)

        # Extra JUNK + odd-sized LIST chunks (requires 1-byte RIFF padding alignment)
        extra = [
            (b"JUNK", b"\x00" * 28),
            (b"LIST", b"INFOISFT\x0d\x00\x00\x00RLACTestSuite"),  # odd byte length
        ]
        wp_chunks = write_wav(
            self.work_dir / "wav_odd_chunks.wav",
            sig,
            num_channels=2,
            sample_rate=48000,
            bits_per_sample=24,
            extra_chunks_before_data=extra,
        )
        self._roundtrip("wav_extra_junk_and_odd_padded_list_chunk", cat, wp_chunks)

    # 8. C++ API Harness (Seek, TLV Metadata, In-Memory Decode)
    def _test_cpp_api_harness(self) -> None:
        cat = "C++ API (Seek & TLV Metadata)"
        harness_bin = ensure_api_harness(sanitized=self.sanitized)
        api_tmp = self.work_dir / "api"
        api_tmp.mkdir(parents=True, exist_ok=True)
        res = run_measured([str(harness_bin), str(api_tmp)], timeout_s=30.0)

        lines = [ln.strip() for ln in (res.stdout + "\n" + res.stderr).splitlines() if ln.strip()]
        parsed_any = False
        for ln in lines:
            if ln.startswith("[PASS] "):
                tname = ln[len("[PASS] ") :].strip()
                self.results.append(EdgeTestResult(tname, cat, True, "OK (C++ API verified)"))
                parsed_any = True
            elif ln.startswith("[FAIL] "):
                rest = ln[len("[FAIL] ") :]
                tname, _, msg = rest.partition(":")
                self.results.append(EdgeTestResult(tname.strip(), cat, False, msg.strip()))
                parsed_any = True

        if res.crashed or res.timed_out or (res.returncode != 0 and not parsed_any):
            self.results.append(
                EdgeTestResult(
                    "cpp_api_harness_execution",
                    cat,
                    False,
                    f"Harness failed/crashed: rc={res.returncode}, sig={res.signal_name}, san={res.has_sanitizer_error}",
                )
            )


def print_summary(results: List[EdgeTestResult]) -> int:
    total = len(results)
    passed = sum(1 for r in results if r.passed)
    failed = total - passed

    print("\n" + "=" * 88)
    print(f" RLAC EDGE-CASE & BIT-EXACT VALIDATION SUITE ({passed}/{total} passed)")
    print("=" * 88)

    by_cat = {}
    for r in results:
        by_cat.setdefault(r.category, []).append(r)

    for cat, items in by_cat.items():
        cat_ok = sum(1 for r in items if r.passed)
        print(f"\n[{cat}] ({cat_ok}/{len(items)})")
        for r in items:
            tag = "[PASS]" if r.passed else "[FAIL]"
            ratio_info = ""
            if r.wav_bytes > 0 and r.rlac_bytes > 0:
                pct = 100.0 * r.rlac_bytes / r.wav_bytes
                ratio_info = f" [{pct:5.1f}% | enc {r.encode_time_s*1000:5.1f}ms, dec {r.decode_time_s*1000:5.1f}ms]"
            print(f"  {tag} {r.name:<44}{ratio_info} - {r.detail}")

    out_json = REPORTS_DIR / "edge_cases_results.json"
    out_json.write_text(
        json.dumps(
            {
                "total": total,
                "passed": passed,
                "failed": failed,
                "results": [asdict(r) for r in results],
            },
            indent=2,
            ensure_ascii=False,
        ),
        encoding="utf-8",
    )
    print(f"\nJSON report written to: {out_json}")
    return 0 if failed == 0 else 1


def main() -> int:
    parser = argparse.ArgumentParser(description="RLAC Edge-Case and Bit-Exact Roundtrip Test Suite")
    parser.add_argument("--sanitizers", action="store_true", help="Run with ASan + UBSan instrumentation")
    parser.add_argument("--keep-tmp", action="store_true", help="Retain temporary test files")
    parser.add_argument("--verbose", action="store_true", help="Enable verbose output")
    args = parser.parse_args()

    t0 = time.perf_counter()
    runner = EdgeCaseRunner(
        sanitized=args.sanitizers, keep_tmp=args.keep_tmp, verbose=args.verbose
    )
    results = runner.run_all()
    rc = print_summary(results)
    print(f"Total elapsed time: {time.perf_counter() - t0:.2f}s")
    return rc


if __name__ == "__main__":
    sys.exit(main())
