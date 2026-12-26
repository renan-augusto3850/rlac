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
RLAC Failure, Corruption, and I/O Resilience Validation Suite.

Verifies that the encoder and decoder:
1. Reject corrupted, truncated, or out-of-specification inputs with a non-zero exit code.
2. Never crash (SIGSEGV, SIGABRT, SIGFPE), trigger sanitizer errors, or enter infinite loops (timeouts).
3. Do not leave partial or corrupted output files behind when encoding or decoding fails.
4. Correctly validate CRC-8 (frame header) and CRC-16 (payload) for both single-frame files
   (sequential path) and multi-frame files (multithreaded path).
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
from typing import List

import numpy as np

from common import (
    REPORTS_DIR,
    TMP_DIR,
    build_rlac_frame,
    build_rlac_global_header,
    ensure_dirs,
    ensure_release_binaries,
    ensure_sanitized_binaries,
    run_measured,
    synth_music_mix,
    write_wav,
)


@dataclass
class FailureTestResult:
    name: str
    category: str
    passed: bool
    severity: str  # "OK", "BUG_LOGIC", "HANG_DOS", "CRASH_MEM"
    detail: str
    elapsed_s: float = 0.0


class FailureSuiteRunner:
    def __init__(self, sanitized: bool = False):
        ensure_dirs()
        self.sanitized = sanitized
        if sanitized:
            self.enc_bin, self.dec_bin = ensure_sanitized_binaries()
        else:
            self.enc_bin, self.dec_bin = ensure_release_binaries()
        self.work_dir = TMP_DIR / "failures"
        if self.work_dir.exists():
            shutil.rmtree(self.work_dir)
        self.work_dir.mkdir(parents=True, exist_ok=True)
        self.results: List[FailureTestResult] = []

    def _expect_clean_failure(
        self,
        name: str,
        category: str,
        cmd: List[str],
        output_should_not_exist: Path | None = None,
        timeout_s: float = 2.5,
    ) -> FailureTestResult:
        if output_should_not_exist is not None and output_should_not_exist.exists():
            output_should_not_exist.unlink()

        res = run_measured(
            cmd,
            timeout_s=timeout_s,
            max_vmem_mb=2048 if not self.sanitized else None,
        )

        if res.timed_out:
            out = FailureTestResult(
                name=name,
                category=category,
                passed=False,
                severity="HANG_DOS",
                detail=f"Infinite loop or hang detected (timeout > {timeout_s:.1f}s)",
                elapsed_s=res.wall_time_s,
            )
            self.results.append(out)
            return out

        if res.crashed:
            why = f"signal {res.signal_name}" if res.killed_by_signal else "ASan/UBSan error"
            err_line = res.stderr.strip().splitlines()[0] if res.stderr.strip() else ""
            out = FailureTestResult(
                name=name,
                category=category,
                passed=False,
                severity="CRASH_MEM",
                detail=f"Crash ({why}, rc={res.returncode}) {err_line[:110]}",
                elapsed_s=res.wall_time_s,
            )
            self.results.append(out)
            return out

        if res.returncode == 0:
            out = FailureTestResult(
                name=name,
                category=category,
                passed=False,
                severity="BUG_LOGIC",
                detail="Process returned success (exit 0) for invalid or corrupted input",
                elapsed_s=res.wall_time_s,
            )
            self.results.append(out)
            return out

        if output_should_not_exist is not None and output_should_not_exist.exists():
            sz = output_should_not_exist.stat().st_size
            output_should_not_exist.unlink(missing_ok=True)
            out = FailureTestResult(
                name=name,
                category=category,
                passed=False,
                severity="BUG_LOGIC",
                detail=f"Left residual output file ({sz} bytes) after failure (rc={res.returncode})",
                elapsed_s=res.wall_time_s,
            )
            self.results.append(out)
            return out

        out = FailureTestResult(
            name=name,
            category=category,
            passed=True,
            severity="OK",
            detail=f"Gracefully rejected (rc={res.returncode} in {res.wall_time_s*1000:.1f}ms)",
            elapsed_s=res.wall_time_s,
        )
        self.results.append(out)
        return out

    def run_all(self) -> List[FailureTestResult]:
        self._test_encoder_wav_failures()
        self._test_decoder_header_and_metadata_failures()
        self._test_decoder_crc_and_sync_corruption()
        self._test_decoder_truncation_sweep()
        self._test_io_path_failures()
        return self.results

    # 1. Malformed or Invalid WAV Inputs to Encoder
    def _test_encoder_wav_failures(self) -> None:
        cat = "Encoder - WAV Validation"

        def _make_raw_wav(
            riff_magic: bytes = b"RIFF",
            wave_magic: bytes = b"WAVE",
            fmt_payload: bytes | None = None,
            data_payload: bytes | None = b"\x00\x00\x00\x00",
            declared_data_size: int | None = None,
        ) -> bytes:
            chunks = bytearray()
            if fmt_payload is not None:
                chunks += b"fmt " + struct.pack("<I", len(fmt_payload)) + fmt_payload
            if data_payload is not None:
                dsz = len(data_payload) if declared_data_size is None else declared_data_size
                chunks += b"data" + struct.pack("<I", dsz) + data_payload
            body = wave_magic + bytes(chunks)
            return riff_magic + struct.pack("<I", len(body)) + body

        std_fmt = struct.pack("<HHIIHH", 1, 2, 44100, 176400, 4, 16)

        cases = [
            ("wav_empty_0_bytes", b""),
            ("wav_truncated_7_bytes", b"RIFF\x24\x00\x00"),
            ("wav_bad_magic_flac", b"fLaC\x00\x00\x00\x22" + b"\x00" * 40),
            ("wav_riff_not_wave_avi", _make_raw_wav(wave_magic=b"AVI ", fmt_payload=std_fmt)),
            ("wav_truncated_chunk_header", b"RIFF\x10\x00\x00\x00WAVEfmt \x10\x00"),
            ("wav_fmt_smaller_than_16b", _make_raw_wav(fmt_payload=b"\x01\x00\x02\x00\x44\xac\x00\x00")),
            ("wav_missing_fmt_chunk", _make_raw_wav(fmt_payload=None, data_payload=b"\x00" * 16)),
            ("wav_missing_data_chunk", _make_raw_wav(fmt_payload=std_fmt, data_payload=None)),
            (
                "wav_unsupported_format_mulaw_7",
                _make_raw_wav(fmt_payload=struct.pack("<HHIIHH", 7, 2, 44100, 88200, 2, 8)),
            ),
            (
                "wav_unsupported_float_16bit",
                _make_raw_wav(fmt_payload=struct.pack("<HHIIHH", 3, 2, 44100, 176400, 4, 16)),
            ),
            (
                "wav_unsupported_bit_depth_12bit",
                _make_raw_wav(fmt_payload=struct.pack("<HHIIHH", 1, 2, 44100, 132300, 3, 12)),
            ),
            (
                "wav_unsupported_bit_depth_64bit",
                _make_raw_wav(fmt_payload=struct.pack("<HHIIHH", 1, 2, 44100, 705600, 16, 64)),
            ),
            (
                "wav_zero_channels",
                _make_raw_wav(fmt_payload=struct.pack("<HHIIHH", 1, 0, 44100, 0, 0, 16)),
            ),
            (
                "wav_256_channels_overflow",
                _make_raw_wav(
                    fmt_payload=struct.pack("<HHIIHH", 1, 256, 44100, 44100 * 512, 512, 16),
                    data_payload=b"\x00" * 512,
                ),
            ),
            (
                "wav_zero_sample_rate",
                _make_raw_wav(fmt_payload=struct.pack("<HHIIHH", 1, 2, 0, 0, 4, 16)),
            ),
            (
                "wav_unaligned_bytes_per_sample_24b",
                _make_raw_wav(
                    fmt_payload=struct.pack("<HHIIHH", 1, 1, 44100, 132300, 3, 24),
                    data_payload=b"\x00" * 10,  # 10 is not a multiple of 3
                ),
            ),
            (
                "wav_unaligned_channel_samples",
                _make_raw_wav(
                    fmt_payload=std_fmt,
                    data_payload=b"\x00" * 6,  # 3 16-bit samples for 2 channels
                ),
            ),
            (
                "wav_truncated_pcm_data_body",
                _make_raw_wav(
                    fmt_payload=std_fmt,
                    data_payload=b"\x00" * 128,
                    declared_data_size=65536,  # declares 64 KB but file ends at 128 B
                ),
            ),
        ]

        for name, raw_bytes in cases:
            in_wav = self.work_dir / f"{name}.wav"
            out_rlac = self.work_dir / f"{name}.rlac"
            in_wav.write_bytes(raw_bytes)
            self._expect_clean_failure(
                name,
                cat,
                [str(self.enc_bin), str(in_wav), str(out_rlac), "normal"],
                output_should_not_exist=out_rlac,
            )

    # 2. Invalid Global Headers and TLV Metadata in Decoder
    def _test_decoder_header_and_metadata_failures(self) -> None:
        cat = "Decoder - Header & TLV"

        bad_tlv_truncated = struct.pack(">HI", 0x0001, 500) + b"short"
        cases = [
            ("rlac_empty_0_bytes", b""),
            ("rlac_truncated_3_bytes", b"RLA"),
            ("rlac_bad_signature_RLAX", build_rlac_global_header(signature=b"RLAX")),
            ("rlac_unsupported_version_0", build_rlac_global_header(format_version=0)),
            ("rlac_unsupported_version_2", build_rlac_global_header(format_version=2)),
            ("rlac_unsupported_version_255", build_rlac_global_header(format_version=255)),
            ("rlac_reserved_samplerate_code_6", build_rlac_global_header(sample_rate_code=6)),
            ("rlac_reserved_samplerate_code_7", build_rlac_global_header(sample_rate_code=7)),
            (
                "rlac_invalid_bits_per_sample_13",
                build_rlac_global_header(bits_per_sample=13, num_frames=1),
            ),
            (
                "rlac_tlv_field_exceeds_block",
                build_rlac_global_header(metadata_payload=bad_tlv_truncated),
            ),
            (
                "rlac_tlv_header_truncated_4bytes",
                build_rlac_global_header(metadata_payload=b"\x00\x01\x00\x00"),
            ),
            (
                "rlac_metadata_size_truncated_eof",
                build_rlac_global_header(metadata_total_size=1024, metadata_payload=b"abc"),
            ),
        ]

        for name, blob in cases:
            in_rlac = self.work_dir / f"{name}.rlac"
            out_wav = self.work_dir / f"{name}.wav"
            in_rlac.write_bytes(blob)
            self._expect_clean_failure(
                name,
                cat,
                [str(self.dec_bin), str(in_rlac), str(out_wav)],
                output_should_not_exist=out_wav,
            )

    # 3. Sync Code, CRC-8, and CRC-16 Corruption (Single-Frame vs Multi-Frame)
    def _test_decoder_crc_and_sync_corruption(self) -> None:
        cat = "Decoder - CRC-8 / CRC-16 / Sync Integrity"

        # Generate 1 valid single-frame file (8,000 samples) and 1 three-frame file (80,000 samples)
        w1 = write_wav(
            self.work_dir / "ref_1frame.wav",
            synth_music_mix(8000, sample_rate=44100, num_channels=2, bits_per_sample=16),
            num_channels=2,
            sample_rate=44100,
            bits_per_sample=16,
        )
        r1 = self.work_dir / "ref_1frame.rlac"
        run_measured([str(self.enc_bin), str(w1), str(r1), "fast"])
        valid_1f = bytearray(r1.read_bytes())

        w3 = write_wav(
            self.work_dir / "ref_3frames.wav",
            synth_music_mix(80000, sample_rate=44100, num_channels=2, bits_per_sample=16),
            num_channels=2,
            sample_rate=44100,
            bits_per_sample=16,
        )
        r3 = self.work_dir / "ref_3frames.rlac"
        run_measured([str(self.enc_bin), str(w3), str(r3), "fast"])
        valid_3f = bytearray(r3.read_bytes())

        # For sample_rate=44100 (code 0) with no metadata:
        # Global header = 4 ("RLAC") + 4 (ver+ch+bps+flt+sr+pad) + 4 (num_frames) + 16 (pcm_md5) + 4 (meta_size=0) = 32 bytes
        # Bytes [12..28]: pcm_md5 (16 bytes)
        # Frame 0 starts at exact offset 32:
        # [32..34]: sync 0xFFF8
        # [34..38]: payload_size (uint32 BE)
        # [38..42]: num_samples (uint32 BE)
        # [42]: stereo_modes + fill_byte (2 channels -> 2 bits + 6 pad = 1 byte)
        # [43]: header_crc8
        # [44 .. 44+payload_size]: payload
        # [44+payload_size .. 46+payload_size]: payload_crc16
        md5_offset = 12
        f0_offset = 32
        assert valid_1f[md5_offset : md5_offset + 16] != b"\x00" * 16, "Encoder emitted an all-zero MD5 digest"
        assert valid_1f[f0_offset : f0_offset + 2] == b"\xFF\xF8", "Unexpected frame 0 offset"
        f0_p_size_1f = struct.unpack_from(">I", valid_1f, f0_offset + 2)[0]
        f0_p_size_3f = struct.unpack_from(">I", valid_3f, f0_offset + 2)[0]
        f1_offset_3f = f0_offset + 12 + f0_p_size_3f + 2
        assert valid_3f[f1_offset_3f : f1_offset_3f + 2] == b"\xFF\xF8", "Unexpected frame 1 offset"

        def _mut(base: bytearray, idx: int, xor_mask: int) -> bytes:
            b = bytearray(base)
            b[idx] ^= xor_mask
            return bytes(b)

        mutations = [
            # PCM MD5 integrity (frames and CRCs 100% valid, but mismatched MD5)
            ("corrupt_1frame_header_md5_byte", _mut(valid_1f, md5_offset, 0x01)),
            ("corrupt_3frames_header_md5_byte", _mut(valid_3f, md5_offset + 15, 0x80)),
            # Single-frame (exercises sequential path: count == 1)
            ("corrupt_1frame_sync_code", _mut(valid_1f, f0_offset + 1, 0x01)),
            ("corrupt_1frame_header_num_samples_bad_crc8", _mut(valid_1f, f0_offset + 9, 0x01)),
            ("corrupt_1frame_header_crc8_byte", _mut(valid_1f, f0_offset + 11, 0xFF)),
            ("corrupt_1frame_payload_middle_bit", _mut(valid_1f, f0_offset + 12 + f0_p_size_1f // 2, 0x04)),
            ("corrupt_1frame_footer_crc16", _mut(valid_1f, len(valid_1f) - 1, 0x01)),
            # Multi-frame (exercises parallel path: count > 1 and mid-stream corruption)
            ("corrupt_3frames_frame1_sync_code", _mut(valid_3f, f1_offset_3f, 0x7F)),
            ("corrupt_3frames_frame1_header_crc8", _mut(valid_3f, f1_offset_3f + 11, 0x55)),
            ("corrupt_3frames_frame1_payload_bit", _mut(valid_3f, f1_offset_3f + 25, 0x80)),
            ("corrupt_3frames_last_frame_crc16", _mut(valid_3f, len(valid_3f) - 2, 0x80)),
        ]

        for name, mutated in mutations:
            p_rlac = self.work_dir / f"{name}.rlac"
            p_wav = self.work_dir / f"{name}.wav"
            p_rlac.write_bytes(mutated)
            self._expect_clean_failure(
                name,
                cat,
                [str(self.dec_bin), str(p_rlac), str(p_wav)],
                output_should_not_exist=p_wav,
            )

    # 4. Progressive Truncation Sweep
    def _test_decoder_truncation_sweep(self) -> None:
        cat = "Decoder - Stream Truncation"
        r3 = self.work_dir / "ref_3frames.rlac"
        full = r3.read_bytes()

        cut_points = [
            ("trunc_at_8b_mid_global_header", 8),
            ("trunc_at_20b_mid_pcm_md5", 20),
            ("trunc_at_31b_before_first_frame", 31),
            ("trunc_at_32b_zero_frame_bytes", 32),
            ("trunc_at_38b_mid_frame0_header", 38),
            ("trunc_at_44b_zero_payload_bytes", 44),
            ("trunc_at_25pct_file", len(full) // 4),
            ("trunc_at_50pct_file", len(full) // 2),
            ("trunc_at_90pct_file", (len(full) * 9) // 10),
            ("trunc_missing_last_crc16_byte", len(full) - 1),
        ]

        for name, cut in cut_points:
            p_rlac = self.work_dir / f"{name}.rlac"
            p_wav = self.work_dir / f"{name}.wav"
            p_rlac.write_bytes(full[:cut])
            self._expect_clean_failure(
                name,
                cat,
                [str(self.dec_bin), str(p_rlac), str(p_wav)],
                output_should_not_exist=p_wav,
            )

    # 5. Path / Filesystem Failures
    def _test_io_path_failures(self) -> None:
        cat = "I/O & Path Resilience"
        valid_wav = self.work_dir / "ref_1frame.wav"
        valid_rlac = self.work_dir / "ref_1frame.rlac"

        self._expect_clean_failure(
            "io_encode_nonexistent_input",
            cat,
            [str(self.enc_bin), str(self.work_dir / "nonexistent.wav"), str(self.work_dir / "x.rlac")],
            output_should_not_exist=self.work_dir / "x.rlac",
        )
        self._expect_clean_failure(
            "io_encode_unwritable_output_dir",
            cat,
            [str(self.enc_bin), str(valid_wav), "/nonexistent_rlac_test_dir/out.rlac"],
        )
        self._expect_clean_failure(
            "io_decode_nonexistent_input",
            cat,
            [str(self.dec_bin), str(self.work_dir / "nonexistent.rlac"), str(self.work_dir / "x.wav")],
            output_should_not_exist=self.work_dir / "x.wav",
        )
        self._expect_clean_failure(
            "io_decode_unwritable_output_dir",
            cat,
            [str(self.dec_bin), str(valid_rlac), "/nonexistent_rlac_test_dir/out.wav"],
        )


def print_summary(results: List[FailureTestResult]) -> int:
    total = len(results)
    passed = sum(1 for r in results if r.passed)
    failed = total - passed

    print("\n" + "=" * 88)
    print(f" RLAC FAILURE, CORRUPTION & I/O VALIDATION SUITE ({passed}/{total} passed)")
    print("=" * 88)

    by_cat = {}
    for r in results:
        by_cat.setdefault(r.category, []).append(r)

    for cat, items in by_cat.items():
        cat_ok = sum(1 for r in items if r.passed)
        print(f"\n[{cat}] ({cat_ok}/{len(items)})")
        for r in items:
            if r.passed:
                tag = "[PASS]"
            elif r.severity == "HANG_DOS":
                tag = "[TIMEOUT]"
            elif r.severity == "CRASH_MEM":
                tag = "[CRASH]"
            else:
                tag = "[FAIL]"
            print(f"  {tag:<9} {r.name:<40} [{r.severity:<9}] - {r.detail}")

    out_json = REPORTS_DIR / "failures_results.json"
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
    parser = argparse.ArgumentParser(description="RLAC Failure, Corruption, and I/O Resilience Test Suite")
    parser.add_argument("--sanitizers", action="store_true", help="Run with ASan + UBSan instrumentation")
    args = parser.parse_args()

    t0 = time.perf_counter()
    runner = FailureSuiteRunner(sanitized=args.sanitizers)
    results = runner.run_all()
    rc = print_summary(results)
    print(f"Total elapsed time: {time.perf_counter() - t0:.2f}s")
    return rc


if __name__ == "__main__":
    sys.exit(main())
