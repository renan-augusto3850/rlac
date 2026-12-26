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
RLAC Pre-Release Security Hardening and Structural Fuzzing Suite.

Technical approach:
Because the RLAC decoder validates CRC-8 on the frame header and CRC-16 on the payload *before*
executing the Rice, RLE, LPC, and stereo decoders, blind fuzzers stall at the CRC boundary.
This suite constructs adversarial payloads with **mathematically valid CRC-8 and CRC-16 checksums**
to deeply audit:

1. Memory Safety / Out-of-Bounds (OOB):
   - `predictor >= 36` reading past `rlac::predictor::INFO[36]`.
   - `num_warmups < INFO[predictor].order` causing underflow/OOB in `LPC_decoder`.
   - Channel sample-count asymmetry (`ch0 != ch1`) causing heap OOB in `decode_stereo`/`interleave`.
   - Over-read past end of buffer in `RLAC_MemBitReader` (`size_t bits_in_cache` underflow).
2. Undefined Behavior (UB) & Arithmetic:
   - `wasted_bits_shift > bits_per_sample` causing negative/oversized shifts in `read_bits` and `s << shift`.
   - `coeff_bits = 0` and `coeff_bits = 31` (overflow in LPC accumulator).
   - `num_channels = 0` and `sample_rate = 0` (division by zero).
3. Denial of Service (DoS) — Infinite Loops / CPU Exhaustion:
   - RLE with `repetition = 0` (`j += repetition - 1` -> `j -= 1` -> infinite loop in 25 bytes).
   - Unterminated unary Rice code without a terminating `0` bit until EOF.
   - Underflow `q--` when `use_rle = 1` and the first Rice bit is `0` (`q = 0 -> UINT64_MAX`).
   - WAV chunk with extreme `chunk_size` (`0xFFFFFFFF` / `0x80000000`).
4. Denial of Service (DoS) — Allocation Bombs / OOM (guarded via `RLIMIT_AS`):
   - `metadata_total_size = 2 GiB` in a 16-byte file.
   - `frame_payload_size = 2 GiB` with a valid CRC-8.
   - `num_frame_samples = 0x3FFFFFFF` with a valid CRC-8 allocating gigabytes prior to CRC-16 validation.
   - `num_frames = 0x3FFFFFFF` in the global header.
5. Structure-Aware Mutational Fuzzing Campaign (recomputing CRC-8 and CRC-16).

By default, builds and runs against binaries instrumented with **AddressSanitizer + UBSan**
(also supports `--release-only`).
"""

from __future__ import annotations

import argparse
import json
import re
import shutil
import struct
import sys
import time
from dataclasses import asdict, dataclass
from pathlib import Path
from typing import List, Optional

import numpy as np

from common import (
    REPORTS_DIR,
    RLACBitBuilder,
    TMP_DIR,
    build_rlac_frame,
    build_rlac_global_header,
    crc16_rlac,
    crc8_rlac,
    ensure_dirs,
    ensure_release_binaries,
    ensure_sanitized_binaries,
    probe_sanitizer_flags,
    run_measured,
    synth_music_mix,
    write_wav,
    zigzag_in,
)


@dataclass
class SecurityFinding:
    name: str
    category: str
    cwe: str
    passed: bool
    finding_type: str  # "SAFE", "ASAN_UBSAN_MEM", "CRASH_SIGNAL", "INFINITE_LOOP_DOS", "OOM_ALLOC_DOS", "SILENT_ACCEPT_INVALID"
    detail: str
    elapsed_s: float = 0.0
    peak_rss_mb: float = 0.0


def _extract_sanitizer_summary(stderr: str, sig_name: Optional[str] = None) -> str:
    for line in stderr.splitlines():
        line_s = line.strip()
        if (
            "SUMMARY:" in line_s
            or "runtime error:" in line_s
            or "ERROR: AddressSanitizer:" in line_s
            or "__glibcxx_assert_fail" in line_s
            or "Assertion '" in line_s
        ):
            return re.sub(r"\s+", " ", line_s)[:140]
    if sig_name == "SIGILL":
        return "UBSan/BoundsSan hardware trap (SIGILL: C array out-of-bounds access or shift UB)"
    lines = [l.strip() for l in stderr.splitlines() if l.strip()]
    return lines[0][:140] if lines else "no stderr details"


def build_crafted_block_payload(
    *,
    num_channels: int = 1,
    bits_per_sample: int = 16,
    wasted_bits: bool = False,
    wasted_bits_shift: int = 0,
    num_blocks: int = 1,
    num_warmups: int = 0,
    warmup_values: Optional[List[int]] = None,
    num_residuals: int = 16,
    ks: Optional[List[int]] = None,
    predictor: int = 35,  # 35 = RAW
    uses_coeffs_in_stream: bool = False,
    coeff_bits: int = 4,
    coeffs: Optional[List[int]] = None,
    use_rle: bool = False,
    raw_rice_bits: Optional[List[int]] = None,
    per_channel_overrides: Optional[List[dict]] = None,
) -> bytes:
    """Build a custom bit-level RLAC frame payload for security testing."""
    bw = RLACBitBuilder()

    for ch in range(num_channels):
        cfg = {
            "wasted_bits": wasted_bits,
            "wasted_bits_shift": wasted_bits_shift,
            "num_blocks": num_blocks,
            "num_warmups": num_warmups,
            "warmup_values": warmup_values,
            "num_residuals": num_residuals,
            "ks": ks,
            "predictor": predictor,
            "uses_coeffs_in_stream": uses_coeffs_in_stream,
            "coeff_bits": coeff_bits,
            "coeffs": coeffs,
            "use_rle": use_rle,
            "raw_rice_bits": raw_rice_bits,
        }
        if per_channel_overrides and ch < len(per_channel_overrides):
            cfg.update(per_channel_overrides[ch])

        wb = bool(cfg["wasted_bits"])
        wb_shift = int(cfg["wasted_bits_shift"])
        bw.write_bit(1 if wb else 0)
        if wb:
            bw.write_bits(wb_shift & 0x1F, 5)

        n_blks = int(cfg["num_blocks"])
        bw.write_bits(n_blks & 0xFFFF, 16)

        for _ in range(min(n_blks, 4)):  # write up to 4 actual blocks if requested
            nw = int(cfg["num_warmups"])
            nr = int(cfg["num_residuals"])
            bw.write_bits(nw & 0xFF, 8)
            bw.write_bits(nr & 0xFFFF, 16)

            w_bits = max(1, (bits_per_sample - wb_shift) + 2)
            w_vals = cfg["warmup_values"] or ([0] * nw)
            for wv in w_vals[:nw]:
                bw.write_bits(zigzag_in(wv), w_bits)

            n_parts = (nr + 511) // 512
            part_ks = cfg["ks"] if cfg["ks"] is not None else ([0] * n_parts)
            for k in part_ks[:n_parts]:
                bw.write_bits(k & 0x1F, 5)

            pred = int(cfg["predictor"])
            bw.write_bits(pred & 0xFF, 8)

            if cfg["uses_coeffs_in_stream"]:
                cb = int(cfg["coeff_bits"])
                bw.write_bits(cb & 0x1F, 5)
                c_list = cfg["coeffs"] or []
                for cv in c_list:
                    if cb > 0:
                        bw.write_bits(zigzag_in(cv), cb)

            bw.write_bit(1 if cfg["use_rle"] else 0)
            bw.write_bits(0, 2)  # reserved

            r_bits = cfg["raw_rice_bits"]
            if r_bits is not None:
                for b in r_bits:
                    bw.write_bit(b)
            else:
                # If k != 31, write sufficient unary zeros
                if any((k != 31) for k in part_ks[:n_parts]):
                    for _ in range(nr):
                        if cfg["use_rle"]:
                            bw.write_bit(1)
                            bw.write_bit(0)
                            bw.write_bit(1)  # no RLE repetition
                        else:
                            bw.write_bit(0)

    return bw.to_bytes()


class SecurityAuditRunner:
    def __init__(self, use_sanitizers: bool = True, fuzz_iters: int = 40):
        ensure_dirs()
        self.use_sanitizers = use_sanitizers
        self.fuzz_iters = fuzz_iters
        self.rel_enc, self.rel_dec = ensure_release_binaries()
        self.san_flags, self.san_label = (
            probe_sanitizer_flags() if use_sanitizers else ([], "Release Binaries Only")
        )
        self.uses_asan_vmem = any("address" in f for f in self.san_flags)
        if use_sanitizers:
            self.enc_bin, self.dec_bin = ensure_sanitized_binaries()
        else:
            self.enc_bin, self.dec_bin = self.rel_enc, self.rel_dec

        self.work_dir = TMP_DIR / "security"
        if self.work_dir.exists():
            shutil.rmtree(self.work_dir)
        self.work_dir.mkdir(parents=True, exist_ok=True)
        self.findings: List[SecurityFinding] = []

    def _audit_malicious_input(
        self,
        name: str,
        category: str,
        cwe: str,
        binary: Path,
        input_path: Path,
        output_path: Path,
        *,
        allow_success_exit: bool = False,
        timeout_s: float = 2.0,
        use_rlimit_on_release: bool = False,
    ) -> SecurityFinding:
        """
        Execute a target binary against a malicious input.
        - For OOM/allocation tests, uses the Release binary with RLIMIT_AS=1024 MB
          (ASan reserves ~16 TB of virtual shadow memory, which is incompatible with RLIMIT_AS).
        """
        target_bin = binary
        vmem_limit: Optional[int] = None
        if use_rlimit_on_release:
            target_bin = self.rel_dec if "decode" in binary.name else self.rel_enc
            vmem_limit = 1024  # Strict 1 GiB cap to detect allocation bombs without exhausting host memory
        elif not self.uses_asan_vmem:
            vmem_limit = 1536

        output_path.unlink(missing_ok=True)
        res = run_measured(
            [str(target_bin), str(input_path), str(output_path)],
            timeout_s=timeout_s,
            max_vmem_mb=vmem_limit,
        )
        output_path.unlink(missing_ok=True)

        if res.timed_out:
            f = SecurityFinding(
                name=name,
                category=category,
                cwe=cwe,
                passed=False,
                finding_type="INFINITE_LOOP_DOS",
                detail=f"Infinite loop / CPU hang DoS (> {timeout_s:.1f}s)",
                elapsed_s=res.wall_time_s,
                peak_rss_mb=res.peak_rss_mb,
            )
            self.findings.append(f)
            return f

        if res.has_sanitizer_error:
            summary = _extract_sanitizer_summary(res.stderr, res.signal_name)
            f = SecurityFinding(
                name=name,
                category=category,
                cwe=cwe,
                passed=False,
                finding_type="ASAN_UBSAN_MEM",
                detail=f"Memory safety / UB violation detected: {summary}",
                elapsed_s=res.wall_time_s,
                peak_rss_mb=res.peak_rss_mb,
            )
            self.findings.append(f)
            return f

        if res.killed_by_signal:
            is_oom_abort = (
                use_rlimit_on_release
                and res.signal_name == "SIGABRT"
                and ("bad_alloc" in res.stderr or "terminate" in res.stderr)
            )
            ftype = "OOM_ALLOC_DOS" if is_oom_abort else "CRASH_SIGNAL"
            err_hint = _extract_sanitizer_summary(res.stderr, res.signal_name)
            f = SecurityFinding(
                name=name,
                category=category,
                cwe=cwe,
                passed=False,
                finding_type=ftype,
                detail=(
                    f"Unvalidated allocation triggered std::bad_alloc/SIGABRT under 1 GiB cap ({err_hint})"
                    if is_oom_abort
                    else f"Process terminated by signal {res.signal_name} ({err_hint})"
                ),
                elapsed_s=res.wall_time_s,
                peak_rss_mb=res.peak_rss_mb,
            )
            self.findings.append(f)
            return f

        if use_rlimit_on_release and res.peak_rss_mb > 256.0:
            f = SecurityFinding(
                name=name,
                category=category,
                cwe=cwe,
                passed=False,
                finding_type="OOM_ALLOC_DOS",
                detail=f"Allocated excessive RAM ({res.peak_rss_mb:.1f} MB) from a minimal input file",
                elapsed_s=res.wall_time_s,
                peak_rss_mb=res.peak_rss_mb,
            )
            self.findings.append(f)
            return f

        if not allow_success_exit and res.returncode == 0:
            f = SecurityFinding(
                name=name,
                category=category,
                cwe=cwe,
                passed=False,
                finding_type="SILENT_ACCEPT_INVALID",
                detail="Accepted malformed/invalid bitstream with exit code 0 without validation",
                elapsed_s=res.wall_time_s,
                peak_rss_mb=res.peak_rss_mb,
            )
            self.findings.append(f)
            return f

        f = SecurityFinding(
            name=name,
            category=category,
            cwe=cwe,
            passed=True,
            finding_type="SAFE",
            detail=f"Safely rejected (rc={res.returncode}, {res.wall_time_s*1000:.1f}ms, RSS {res.peak_rss_mb:.1f}MB)",
            elapsed_s=res.wall_time_s,
            peak_rss_mb=res.peak_rss_mb,
        )
        self.findings.append(f)
        return f

    def run_all(self) -> List[SecurityFinding]:
        self._test_oob_memory_safety()
        self._test_ub_shifts_and_arithmetic()
        self._test_dos_infinite_loops()
        self._test_dos_allocation_bombs()
        self._test_crc_valid_structural_fuzzing()
        return self.findings

    # 1. Memory Safety & Out-of-Bounds (Valid CRC-8 & CRC-16)
    def _test_oob_memory_safety(self) -> None:
        cat = "Memory Safety & Out-of-Bounds (OOB)"

        # 1a. predictor = 36 and predictor = 200 -> out-of-bounds read past rlac::predictor::INFO[36]
        for pred_val in (36, 200):
            payload = build_crafted_block_payload(
                num_channels=1,
                bits_per_sample=16,
                num_warmups=0,
                num_residuals=16,
                ks=[31],
                predictor=pred_val,
            )
            blob = build_rlac_global_header(num_channels=1, bits_per_sample=16, num_frames=1) + build_rlac_frame(
                payload, num_samples=16, num_channels=1
            )
            p = self.work_dir / f"oob_pred_{pred_val}.rlac"
            p.write_bytes(blob)
            self._audit_malicious_input(
                f"sec_oob_predictor_index_{pred_val}",
                cat,
                "CWE-125 (Out-of-bounds Read)",
                self.dec_bin,
                p,
                self.work_dir / "out.wav",
            )

        # 1b. predictor = LPC_32 (order=32), but num_warmups = 0 -> underflow/OOB in LPC_decoder
        payload_warmup_underflow = build_crafted_block_payload(
            num_channels=1,
            bits_per_sample=16,
            num_warmups=0,  # should be 32!
            num_residuals=64,
            ks=[31],
            predictor=31,  # LPC_32 (order=32)
            uses_coeffs_in_stream=True,
            coeff_bits=4,
            coeffs=[1] * 32,
        )
        blob = build_rlac_global_header(num_channels=1, bits_per_sample=16, num_frames=1) + build_rlac_frame(
            payload_warmup_underflow, num_samples=64, num_channels=1
        )
        p = self.work_dir / "oob_warmup_underflow.rlac"
        p.write_bytes(blob)
        self._audit_malicious_input(
            "sec_oob_lpc32_zero_warmups_underflow",
            cat,
            "CWE-125 / CWE-787 (Heap OOB in LPC_decoder)",
            self.dec_bin,
            p,
            self.work_dir / "out.wav",
        )

        # 1c. Sample count asymmetry between Channel 0 (128 samples) and Channel 1 (4 samples) in Stereo
        payload_asym = build_crafted_block_payload(
            num_channels=2,
            bits_per_sample=16,
            per_channel_overrides=[
                {"num_warmups": 0, "num_residuals": 128, "ks": [31], "predictor": 35},
                {"num_warmups": 0, "num_residuals": 4, "ks": [31], "predictor": 35},
            ],
        )
        blob = build_rlac_global_header(num_channels=2, bits_per_sample=16, num_frames=1) + build_rlac_frame(
            payload_asym,
            num_samples=128,
            num_channels=2,
            stereo_modes=[0],  # STEREO_MID_SIDE: iterates mid.size() (128) while reading side[i] (size 4)!
        )
        p = self.work_dir / "oob_stereo_asym.rlac"
        p.write_bytes(blob)
        self._audit_malicious_input(
            "sec_oob_stereo_channel_size_asymmetry",
            cat,
            "CWE-125 (Heap Buffer Overflow in decode_stereo/interleave)",
            self.dec_bin,
            p,
            self.work_dir / "out.wav",
        )

        # 1d. Internally truncated payload (with valid CRC-16) forcing MemBitReader past mem_size
        tiny_payload = b"\x00\x05\x20\x10\x00"  # declares 5 blocks, 32 warmups, 4096 residuals in 5 bytes
        blob = build_rlac_global_header(num_channels=1, bits_per_sample=16, num_frames=1) + build_rlac_frame(
            tiny_payload, num_samples=16, num_channels=1
        )
        p = self.work_dir / "oob_membitreader_eof.rlac"
        p.write_bytes(blob)
        self._audit_malicious_input(
            "sec_oob_membitreader_bitcache_underflow",
            cat,
            "CWE-191 (Integer Underflow in bits_in_cache on EOF)",
            self.dec_bin,
            p,
            self.work_dir / "out.wav",
        )

    # 2. Undefined Behavior: Invalid Shifts & Division by Zero
    def _test_ub_shifts_and_arithmetic(self) -> None:
        cat = "Undefined Behavior & Arithmetic"

        # 2a. wasted_bits_shift = 31 on 8-bit audio -> (8 - 31) + 2 = -21 converted to size_t in read_bits
        bw = RLACBitBuilder()
        bw.write_bit(1)            # wasted_bits = true
        bw.write_bits(31, 5)       # wasted_bits_shift = 31 (> bits_per_sample=8!)
        bw.write_bits(1, 16)       # num_blocks = 1
        bw.write_bits(2, 8)        # num_warmups = 2
        bw.write_bits(16, 16)      # num_residuals = 16
        bw.write_bits(0, 32)       # padding bits
        payload_wb = bw.to_bytes()
        blob = build_rlac_global_header(num_channels=1, bits_per_sample=8, num_frames=1) + build_rlac_frame(
            payload_wb, num_samples=18, num_channels=1
        )
        p = self.work_dir / "ub_wasted_shift_31.rlac"
        p.write_bytes(blob)
        self._audit_malicious_input(
            "sec_ub_wasted_bits_shift_exceeds_depth",
            cat,
            "CWE-191 / CWE-758 (Invalid Bit Shift > 64 / Signed Shift UB)",
            self.dec_bin,
            p,
            self.work_dir / "out.wav",
        )

        # 2b. num_channels = 0 in global header -> division by zero (total_samples / num_channels)
        blob_ch0 = build_rlac_global_header(num_channels=0, bits_per_sample=16, num_frames=0)
        p = self.work_dir / "ub_zero_channels.rlac"
        p.write_bytes(blob_ch0)
        self._audit_malicious_input(
            "sec_ub_global_header_zero_channels",
            cat,
            "CWE-369 (Divide By Zero)",
            self.dec_bin,
            p,
            self.work_dir / "out.wav",
        )

        # 2c. sample_rate = 0 (sample_rate_code = 4, custom 16-bit = 0) with 1 valid frame
        valid_min_payload = build_crafted_block_payload(
            num_channels=1, bits_per_sample=16, num_warmups=0, num_residuals=16, ks=[31], predictor=35
        )
        blob_sr0 = build_rlac_global_header(
            num_channels=1, bits_per_sample=16, sample_rate_code=4, sample_rate=0, num_frames=1
        ) + build_rlac_frame(valid_min_payload, num_samples=16, num_channels=1)
        p = self.work_dir / "ub_zero_samplerate.rlac"
        p.write_bytes(blob_sr0)
        self._audit_malicious_input(
            "sec_ub_global_header_zero_sample_rate",
            cat,
            "CWE-369 (Divide By Zero / Invalid WAV Header Generation)",
            self.dec_bin,
            p,
            self.work_dir / "out.wav",
        )

    # 3. Denial of Service (DoS) — Infinite Loops
    def _test_dos_infinite_loops(self) -> None:
        cat = "Denial of Service — Infinite Loops"

        # 3a. RLE with repetition = 0 (0b000): j += 0 - 1 -> infinite loop
        # Rice bits with use_rle=1, k=0: [1, 0] (q=1 -> q-- = 0), r=(0 bits), RLE flag=0, rep=000
        payload_rle0 = build_crafted_block_payload(
            num_channels=1,
            bits_per_sample=16,
            num_warmups=0,
            num_residuals=16,
            ks=[0],
            predictor=35,
            use_rle=True,
            raw_rice_bits=[1, 0, 0, 0, 0, 0],  # Rice q=1 ('10'), RLE trigger ('0'), repetition=0 ('000')
        )
        blob = build_rlac_global_header(num_channels=1, bits_per_sample=16, num_frames=1) + build_rlac_frame(
            payload_rle0, num_samples=16, num_channels=1
        )
        p = self.work_dir / "dos_rle_rep0.rlac"
        p.write_bytes(blob)
        self._audit_malicious_input(
            "sec_dos_rle_repetition_zero_infinite_loop",
            cat,
            "CWE-835 (Loop with Unreachable Exit Condition)",
            self.dec_bin,
            p,
            self.work_dir / "out.wav",
            timeout_s=1.8,
        )

        # 3b. Unary Rice consisting solely of '1' bits until end of buffer (no terminating '0')
        payload_ones = build_crafted_block_payload(
            num_channels=1,
            bits_per_sample=16,
            num_warmups=0,
            num_residuals=16,
            ks=[2],
            predictor=35,
            use_rle=False,
            raw_rice_bits=[1] * 128,
        )
        blob = build_rlac_global_header(num_channels=1, bits_per_sample=16, num_frames=1) + build_rlac_frame(
            payload_ones, num_samples=16, num_channels=1
        )
        p = self.work_dir / "dos_rice_all_ones.rlac"
        p.write_bytes(blob)
        self._audit_malicious_input(
            "sec_dos_rice_unterminated_unary_eof",
            cat,
            "CWE-835 / CWE-191 (Unary Decode Without EOF Check)",
            self.dec_bin,
            p,
            self.work_dir / "out.wav",
            timeout_s=1.8,
        )

        # 3c. use_rle = 1 with first Rice bit = 0 -> q = 0 -> if (use_rle) q-- -> q = UINT64_MAX
        payload_q_wrap = build_crafted_block_payload(
            num_channels=1,
            bits_per_sample=16,
            num_warmups=0,
            num_residuals=4,
            ks=[2],
            predictor=35,
            use_rle=True,
            raw_rice_bits=[0] * 32,
        )
        blob = build_rlac_global_header(num_channels=1, bits_per_sample=16, num_frames=1) + build_rlac_frame(
            payload_q_wrap, num_samples=4, num_channels=1
        )
        p = self.work_dir / "dos_rle_q_underflow.rlac"
        p.write_bytes(blob)
        self._audit_malicious_input(
            "sec_dos_rle_quotient_zero_underflow",
            cat,
            "CWE-191 (Integer Underflow q-- when q==0)",
            self.dec_bin,
            p,
            self.work_dir / "out.wav",
            timeout_s=1.8,
        )

        # 3d. WAV with unknown chunk of size 0xFFFFFFFF (tests seek overflow in WAV parser)
        fmt_chunk = b"fmt " + struct.pack("<IHHIIHH", 16, 1, 2, 44100, 176400, 4, 16)
        evil_chunk = b"JUNK" + struct.pack("<I", 0xFFFFFFFF) + b"\x00" * 16
        wav_evil = b"RIFF" + struct.pack("<I", 64) + b"WAVE" + fmt_chunk + evil_chunk
        p_wav = self.work_dir / "dos_wav_chunk_4gb.wav"
        p_wav.write_bytes(wav_evil)
        self._audit_malicious_input(
            "sec_dos_wav_chunk_size_0xffffffff_seek",
            cat,
            "CWE-190 (WAV Chunk Size Integer Overflow / Seek)",
            self.enc_bin,
            p_wav,
            self.work_dir / "out.rlac",
            timeout_s=1.8,
        )

    # 4. Denial of Service (DoS) — Allocation Bombs / OOM (16–30 bytes -> Gigabytes of RAM)
    def _test_dos_allocation_bombs(self) -> None:
        cat = "Denial of Service — Allocation Bombs (OOM)"

        # 4a. metadata_total_size = 0x70000000 (~1.75 GiB) in a 16-byte file
        blob_meta_bomb = build_rlac_global_header(
            num_channels=2, bits_per_sample=16, num_frames=1, metadata_total_size=0x70000000
        )
        p = self.work_dir / "oom_metadata_2gb.rlac"
        p.write_bytes(blob_meta_bomb)
        self._audit_malicious_input(
            "sec_oom_untrusted_metadata_size_1_75gb",
            cat,
            "CWE-789 (Memory Allocation with Excessive Size Value)",
            self.dec_bin,
            p,
            self.work_dir / "out.wav",
            use_rlimit_on_release=True,
        )

        # 4b. frame_payload_size = 0x70000000 (~1.75 GiB) with valid CRC-8 in a 32-byte file
        blob_payload_bomb = build_rlac_global_header(
            num_channels=2, bits_per_sample=16, num_frames=1
        ) + build_rlac_frame(
            b"\x00\x00",
            num_samples=1024,
            num_channels=2,
            override_payload_size=0x70000000,
        )
        p = self.work_dir / "oom_frame_payload_2gb.rlac"
        p.write_bytes(blob_payload_bomb)
        self._audit_malicious_input(
            "sec_oom_untrusted_frame_payload_size_1_75gb",
            cat,
            "CWE-789 (Untrusted frame_payload_size Allocation Before File Size Check)",
            self.dec_bin,
            p,
            self.work_dir / "out.wav",
            use_rlimit_on_release=True,
        )

        # 4c. num_frame_samples = 0x20000000 (536M samples * 2ch * 4B = 4 GiB) with a 2-byte payload
        blob_samples_bomb = build_rlac_global_header(
            num_channels=2, bits_per_sample=16, num_frames=1
        ) + build_rlac_frame(
            b"\x00\x00",
            num_samples=0x20000000,  # > MAX_SAMPLES_PER_FRAME (32768), unvalidated!
            num_channels=2,
        )
        p = self.work_dir / "oom_frame_samples_4gb.rlac"
        p.write_bytes(blob_samples_bomb)
        self._audit_malicious_input(
            "sec_oom_untrusted_num_frame_samples_4gb",
            cat,
            "CWE-789 (out_samples.resize Exceeding MAX_SAMPLES_PER_FRAME)",
            self.dec_bin,
            p,
            self.work_dir / "out.wav",
            use_rlimit_on_release=True,
        )

        # 4d. num_frames = 0x3FFFFFFF in global header with no frames in the file
        blob_frames_bomb = build_rlac_global_header(
            num_channels=2, bits_per_sample=16, num_frames=0x3FFFFFFF
        )
        p = self.work_dir / "oom_num_frames_huge.rlac"
        p.write_bytes(blob_frames_bomb)
        self._audit_malicious_input(
            "sec_oom_untrusted_global_num_frames_1billion",
            cat,
            "CWE-789 / CWE-835 (Huge num_frames Header Without EOF Check)",
            self.dec_bin,
            p,
            self.work_dir / "out.wav",
            use_rlimit_on_release=True,
        )

    # 5. Mutational Fuzzing Campaign with Recalculated CRC-8 and CRC-16
    def _test_crc_valid_structural_fuzzing(self) -> None:
        cat = "Structural Fuzzing (Recalculated CRC-8 & CRC-16)"

        # Create a real valid base frame using the RLAC encoder itself
        ref_wav = write_wav(
            self.work_dir / "fuzz_seed.wav",
            synth_music_mix(2048, sample_rate=44100, num_channels=2, bits_per_sample=16),
            num_channels=2,
            sample_rate=44100,
            bits_per_sample=16,
        )
        ref_rlac = self.work_dir / "fuzz_seed.rlac"
        run_measured([str(self.rel_enc), str(ref_wav), str(ref_rlac), "normal"])
        seed_blob = ref_rlac.read_bytes()

        # Extract global header (16 bytes), frame 0 header (12 bytes), and payload
        global_hdr = seed_blob[:16]
        orig_frame_hdr = seed_blob[16:27]  # 11 bytes before crc8
        orig_p_size = struct.unpack_from(">I", seed_blob, 18)[0]
        orig_payload = seed_blob[28 : 28 + orig_p_size]

        rng = np.random.default_rng(20261225)
        crashes = 0
        hangs = 0
        san_errors = 0
        first_failure_detail = ""

        for it in range(self.fuzz_iters):
            mut_payload = bytearray(orig_payload)
            # Mutate 1 to 6 bytes within the first 64 bytes (where block/predictor/ks/RLE metadata live)
            n_muts = int(rng.integers(1, 7))
            max_idx = min(len(mut_payload), 64) if it % 2 == 0 else len(mut_payload)
            for _ in range(n_muts):
                pos = int(rng.integers(0, max_idx))
                mut_payload[pos] ^= int(rng.integers(1, 256))

            # Occasionally truncate the payload while maintaining a valid CRC-16
            if it % 5 == 0 and len(mut_payload) > 8:
                cut = int(rng.integers(1, len(mut_payload)))
                mut_payload = mut_payload[:cut]

            # Rebuild frame header with updated payload_size + valid CRC-8 + valid CRC-16
            new_hdr = bytearray(orig_frame_hdr)
            struct.pack_into(">I", new_hdr, 2, len(mut_payload))
            c8 = crc8_rlac(bytes(new_hdr))
            c16 = crc16_rlac(bytes(mut_payload))
            fuzzed_rlac = global_hdr + bytes(new_hdr) + bytes([c8]) + bytes(mut_payload) + struct.pack(">H", c16)

            f_in = self.work_dir / f"fuzz_{it}.rlac"
            f_out = self.work_dir / f"fuzz_{it}.wav"
            f_in.write_bytes(fuzzed_rlac)

            res = run_measured(
                [str(self.dec_bin), str(f_in), str(f_out)],
                timeout_s=1.2,
                max_vmem_mb=1536 if not self.uses_asan_vmem else None,
            )
            f_in.unlink(missing_ok=True)
            f_out.unlink(missing_ok=True)

            if res.timed_out:
                hangs += 1
                if not first_failure_detail:
                    first_failure_detail = f"Iteration #{it}: infinite loop/timeout (>1.2s)"
            elif res.has_sanitizer_error:
                san_errors += 1
                if not first_failure_detail:
                    first_failure_detail = (
                        f"Iteration #{it}: {_extract_sanitizer_summary(res.stderr, res.signal_name)}"
                    )
            elif res.killed_by_signal:
                crashes += 1
                if not first_failure_detail:
                    first_failure_detail = f"Iteration #{it}: crash with {res.signal_name}"

        total_issues = crashes + hangs + san_errors
        if total_issues == 0:
            self.findings.append(
                SecurityFinding(
                    name=f"sec_fuzz_crc_valid_payloads_{self.fuzz_iters}_iters",
                    category=cat,
                    cwe="Fuzzing Campaign",
                    passed=True,
                    finding_type="SAFE",
                    detail=f"{self.fuzz_iters}/{self.fuzz_iters} CRC-valid mutations processed without crash, UB, or hang",
                )
            )
        else:
            ftype = "ASAN_UBSAN_MEM" if san_errors > 0 else ("CRASH_SIGNAL" if crashes > 0 else "INFINITE_LOOP_DOS")
            self.findings.append(
                SecurityFinding(
                    name=f"sec_fuzz_crc_valid_payloads_{self.fuzz_iters}_iters",
                    category=cat,
                    cwe="Multiple Memory/Loop Flaws Under Fuzzing",
                    passed=False,
                    finding_type=ftype,
                    detail=(
                        f"{total_issues}/{self.fuzz_iters} critical failures "
                        f"(ASan/UBSan={san_errors}, Crashes={crashes}, Hangs={hangs}). Example: {first_failure_detail}"
                    ),
                )
            )


def print_summary(findings: List[SecurityFinding], sanitized: bool, mode_label: str = "") -> int:
    total = len(findings)
    passed = sum(1 for f in findings if f.passed)
    failed = total - passed

    mode_str = mode_label or ("Sanitizers Enabled" if sanitized else "Release Binaries Only")
    print("\n" + "=" * 92)
    print(f" RLAC — SECURITY AUDIT & FUZZING [{mode_str}] ({passed}/{total} safe)")
    print("=" * 92)

    by_cat = {}
    for f in findings:
        by_cat.setdefault(f.category, []).append(f)

    for cat, items in by_cat.items():
        cat_ok = sum(1 for f in items if f.passed)
        print(f"\n> {cat} ({cat_ok}/{len(items)})")
        for f in items:
            status_tag = "[SAFE]      " if f.passed else "[VULNERABLE]"
            print(f"  {status_tag} {f.name:<44} [{f.finding_type:<18}] ({f.cwe})")
            if not f.passed:
                print(f"     -> {f.detail}")

    out_json = REPORTS_DIR / "security_results.json"
    out_json.write_text(
        json.dumps(
            {
                "sanitizers_enabled": sanitized,
                "total": total,
                "passed": passed,
                "vulnerabilities_found": failed,
                "findings": [asdict(f) for f in findings],
            },
            indent=2,
            ensure_ascii=False,
        ),
        encoding="utf-8",
    )
    print(f"\nJSON report saved to: {out_json}")
    return 0 if failed == 0 else 1


def main() -> int:
    parser = argparse.ArgumentParser(description="RLAC Security Audit and Structural Fuzzing Suite")
    parser.add_argument(
        "--release-only",
        action="store_true",
        help="Skip ASan/UBSan builds; test standard -O3 release binaries only",
    )
    parser.add_argument(
        "--fuzz-iterations",
        type=int,
        default=40,
        help="Number of CRC-valid structural fuzzing mutations (default: 40)",
    )
    args = parser.parse_args()

    t0 = time.perf_counter()
    runner = SecurityAuditRunner(
        use_sanitizers=not args.release_only,
        fuzz_iters=args.fuzz_iterations,
    )
    findings = runner.run_all()
    rc = print_summary(findings, sanitized=not args.release_only, mode_label=runner.san_label)
    print(f"Total elapsed time: {time.perf_counter() - t0:.2f}s")
    return rc


if __name__ == "__main__":
    sys.exit(main())
