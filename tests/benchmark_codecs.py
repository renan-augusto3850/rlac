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
Comparative Lossless Audio Codec Benchmark: RLAC vs State of the Art.

Compares RLAC (`fast`, `normal`, `slow`) against:
- FLAC (levels 0, 5, 8, 12 — via native `flac` CLI if installed and/or `ffmpeg`)
- WavPack (`-f` fast, normal single-threaded, normal MT, `-h` high MT, `-hh -x3` extra-high MT)
- ALAC (Apple Lossless via `ffmpeg` in `.m4a` container)
- TTA (True Audio via `ffmpeg`)
- Monkey's Audio (`mac`), OptimFROG (`ofr`), and TAK (`takc`) — auto-detected if present in PATH.

Metrics collected per track and aggregated (median of N runs):
- Compression Quality: Compressed size (Bytes), Ratio (% of WAV), Space Saved (%), Bits/Sample (bps), and Delta vs RLAC.
- Timing Performance: Wall-Clock Encode & Decode (ms/s), Speed in `Nx` Real-Time, and Throughput (MB/s).
- CPU Usage: Total CPU Time (`user + sys` in s) and Average Core Utilization (`%`, e.g. `640%` multithreaded).
- RAM Usage: Exact Peak Resident Set Size (`Peak RSS` in MiB via `os.wait4` `ru_maxrss`) for Encode and Decode.
- Integrity: 100% bit-exact verification of decoded PCM against the source WAV.

Exports reports to Terminal, Markdown (`tests/reports/benchmark_report.md`), JSON, and CSV.
"""

from __future__ import annotations

import argparse
import csv
import json
import shutil
import statistics
import sys
import time
from dataclasses import asdict, dataclass
from pathlib import Path
from typing import Callable, Dict, List, Optional, Sequence, Tuple

import numpy as np

from common import (
    PROJECT_ROOT,
    REPORTS_DIR,
    SRC_DIR,
    TMP_DIR,
    WavInfo,
    compare_wav_bit_exact,
    ensure_dirs,
    ensure_release_binaries,
    read_wav_raw_pcm,
    run_measured,
    synth_music_mix,
    synth_speech_bursts,
    write_wav,
)


@dataclass
class CodecSpec:
    codec_id: str
    display_name: str
    family: str
    ext: str
    supports_check: Callable[[WavInfo], Tuple[bool, str]]
    build_encode_cmd: Callable[[Path, Path, WavInfo], List[str]]
    build_decode_cmd: Callable[[Path, Path, WavInfo], List[str]]


@dataclass
class BenchmarkRow:
    track_name: str
    track_desc: str
    sample_rate: int
    bits_per_sample: int
    num_channels: int
    is_float: bool
    duration_s: float
    wav_bytes: int
    pcm_bytes: int
    codec_id: str
    codec_name: str
    family: str
    supported: bool
    skip_reason: str = ""
    bit_exact: bool = False
    compressed_bytes: int = 0
    ratio_pct: float = 0.0
    saved_pct: float = 0.0
    bits_per_sample_compressed: float = 0.0
    enc_wall_s: float = 0.0
    enc_realtime_x: float = 0.0
    enc_throughput_mbs: float = 0.0
    enc_cpu_s: float = 0.0
    enc_cpu_pct: float = 0.0
    enc_peak_rss_mb: float = 0.0
    dec_wall_s: float = 0.0
    dec_realtime_x: float = 0.0
    dec_throughput_mbs: float = 0.0
    dec_cpu_s: float = 0.0
    dec_cpu_pct: float = 0.0
    dec_peak_rss_mb: float = 0.0
    error_msg: str = ""


def _ffmpeg_pcm_codec(info: WavInfo) -> str:
    if info.is_float:
        return "pcm_f32le"
    return {
        8: "pcm_u8",
        16: "pcm_s16le",
        24: "pcm_s24le",
        32: "pcm_s32le",
    }[info.bits_per_sample]


def discover_codecs(enc_bin: Path, dec_bin: Path, fast_suite: bool = False) -> List[CodecSpec]:
    """Automatically discover installed lossless audio codecs and construct their CLI commands."""
    codecs: List[CodecSpec] = []

    # 1. RLAC (fast, normal, slow)
    for preset in ("fast", "normal", "slow"):
        codecs.append(
            CodecSpec(
                codec_id=f"rlac_{preset}",
                display_name=f"RLAC ({preset})",
                family="RLAC",
                ext=".rlac",
                supports_check=lambda info: (True, ""),
                build_encode_cmd=lambda inp, out, _info, p=preset: [
                    str(enc_bin),
                    str(inp),
                    str(out),
                    p,
                ],
                build_decode_cmd=lambda inp, out, _info: [
                    str(dec_bin),
                    str(inp),
                    str(out),
                ],
            )
        )

    has_native_flac = shutil.which("flac") is not None
    has_ffmpeg = shutil.which("ffmpeg") is not None
    has_wavpack = shutil.which("wavpack") is not None and shutil.which("wvunpack") is not None
    has_mac = shutil.which("mac") is not None

    # 2. FLAC (native CLI if available, otherwise FFmpeg FLAC)
    def _flac_supports(info: WavInfo) -> Tuple[bool, str]:
        if info.is_float:
            return False, "FLAC does not support 32-bit IEEE Float"
        if info.num_channels > 8:
            return False, "FLAC supports at most 8 channels"
        if info.bits_per_sample == 8 and not has_native_flac:
            return False, "FFmpeg FLAC requires 16-bit or 32-bit integer PCM"
        return True, ""

    if has_native_flac:
        flac_levels = [("0", "fast"), ("5", "default"), ("8", "max")]
        for lv, tag in flac_levels:
            codecs.append(
                CodecSpec(
                    codec_id=f"flac_{lv}",
                    display_name=f"FLAC -{lv} ({tag})",
                    family="FLAC",
                    ext=".flac",
                    supports_check=_flac_supports,
                    build_encode_cmd=lambda inp, out, _info, l=lv: [
                        "flac",
                        "-s",
                        "-f",
                        f"-{l}",
                        str(inp),
                        "-o",
                        str(out),
                    ],
                    build_decode_cmd=lambda inp, out, _info: [
                        "flac",
                        "-s",
                        "-f",
                        "-d",
                        str(inp),
                        "-o",
                        str(out),
                    ],
                )
            )
    elif has_ffmpeg:
        flac_levels = [("0", "fast"), ("5", "default"), ("8", "high")]
        if not fast_suite:
            flac_levels.append(("12", "max"))
        for lv, tag in flac_levels:
            codecs.append(
                CodecSpec(
                    codec_id=f"flac_ff_{lv}",
                    display_name=f"FLAC lv.{lv} ({tag})",
                    family="FLAC",
                    ext=".flac",
                    supports_check=_flac_supports,
                    build_encode_cmd=lambda inp, out, info, l=lv: [
                        "ffmpeg",
                        "-hide_banner",
                        "-loglevel",
                        "error",
                        "-y",
                        "-i",
                        str(inp),
                        "-strict",
                        "-2",
                        "-c:a",
                        "flac",
                        "-compression_level",
                        l,
                        str(out),
                    ],
                    build_decode_cmd=lambda inp, out, info: [
                        "ffmpeg",
                        "-hide_banner",
                        "-loglevel",
                        "error",
                        "-y",
                        "-i",
                        str(inp),
                        "-c:a",
                        _ffmpeg_pcm_codec(info),
                        str(out),
                    ],
                )
            )

    # 3. WavPack (native 5.x CLI with single-threaded and multithreaded support)
    if has_wavpack:
        def _wv_enc(inp: Path, out: Path, info: WavInfo, extra_flags: Sequence[str]) -> List[str]:
            cmd = ["wavpack", "-q", "-y", *extra_flags]
            if info.num_channels > 2:
                cmd.append("--channel-order=...")
            cmd.extend([str(inp), "-o", str(out)])
            return cmd

        wv_modes = [
            ("wv_fast_mt", "WavPack (-f, MT)", ["-f", "--threads"]),
            ("wv_norm_1t", "WavPack (normal, 1T)", ["--no-threads"]),
            ("wv_norm_mt", "WavPack (normal, MT)", ["--threads"]),
            ("wv_high_mt", "WavPack (-h, MT)", ["-h", "--threads"]),
        ]
        if not fast_suite:
            wv_modes.append(("wv_xhigh_mt", "WavPack (-hh -x3, MT)", ["-hh", "-x3", "--threads"]))

        for cid, dname, flags in wv_modes:
            use_mt_dec = "--threads" in flags
            codecs.append(
                CodecSpec(
                    codec_id=cid,
                    display_name=dname,
                    family="WavPack",
                    ext=".wv",
                    supports_check=lambda info: (True, ""),
                    build_encode_cmd=lambda inp, out, info, fl=flags: _wv_enc(inp, out, info, fl),
                    build_decode_cmd=lambda inp, out, _info, mt=use_mt_dec: [
                        "wvunpack",
                        "-q",
                        "-y",
                        *(["--threads"] if mt else ["--no-threads"]),
                        str(inp),
                        "-o",
                        str(out),
                    ],
                )
            )

    # 4. ALAC (Apple Lossless via FFmpeg)
    if has_ffmpeg:
        def _alac_supports(info: WavInfo) -> Tuple[bool, str]:
            if info.is_float:
                return False, "ALAC does not support 32-bit IEEE Float"
            if info.bits_per_sample == 8:
                return False, "ALAC supports 16/24/32-bit integer PCM only"
            if info.num_channels not in (1, 2, 3, 4, 5, 6, 7, 8):
                return False, "ALAC supports up to 8 channels"
            return True, ""

        codecs.append(
            CodecSpec(
                codec_id="alac_ff",
                display_name="ALAC (Apple Lossless)",
                family="ALAC",
                ext=".m4a",
                supports_check=_alac_supports,
                build_encode_cmd=lambda inp, out, _info: [
                    "ffmpeg",
                    "-hide_banner",
                    "-loglevel",
                    "error",
                    "-y",
                    "-i",
                    str(inp),
                    "-c:a",
                    "alac",
                    str(out),
                ],
                build_decode_cmd=lambda inp, out, info: [
                    "ffmpeg",
                    "-hide_banner",
                    "-loglevel",
                    "error",
                    "-y",
                    "-i",
                    str(inp),
                    "-c:a",
                    _ffmpeg_pcm_codec(info),
                    str(out),
                ],
            )
        )

        # 5. TTA (True Audio via FFmpeg)
        def _tta_supports(info: WavInfo) -> Tuple[bool, str]:
            if info.is_float:
                return False, "TTA does not support 32-bit IEEE Float"
            if info.bits_per_sample not in (8, 16, 24):
                return False, "TTA supports 8/16/24-bit integer PCM only"
            return True, ""

        codecs.append(
            CodecSpec(
                codec_id="tta_ff",
                display_name="TTA (True Audio)",
                family="TTA",
                ext=".tta",
                supports_check=_tta_supports,
                build_encode_cmd=lambda inp, out, _info: [
                    "ffmpeg",
                    "-hide_banner",
                    "-loglevel",
                    "error",
                    "-y",
                    "-i",
                    str(inp),
                    "-c:a",
                    "tta",
                    str(out),
                ],
                build_decode_cmd=lambda inp, out, info: [
                    "ffmpeg",
                    "-hide_banner",
                    "-loglevel",
                    "error",
                    "-y",
                    "-i",
                    str(inp),
                    "-c:a",
                    _ffmpeg_pcm_codec(info),
                    str(out),
                ],
            )
        )

    # 6. Monkey's Audio (APE) if `mac` is installed
    if has_mac:
        codecs.append(
            CodecSpec(
                codec_id="ape_normal",
                display_name="Monkey's Audio (Normal)",
                family="APE",
                ext=".ape",
                supports_check=lambda info: (
                    (not info.is_float and info.bits_per_sample in (8, 16, 24, 32)),
                    "APE does not support floating-point PCM",
                ),
                build_encode_cmd=lambda inp, out, _info: ["mac", str(inp), str(out), "-c2000"],
                build_decode_cmd=lambda inp, out, _info: ["mac", str(inp), str(out), "-d"],
            )
        )

    return codecs


@dataclass
class TrackEntry:
    name: str
    description: str
    path: Path
    is_temporary: bool = False


def prepare_benchmark_tracks(
    custom_inputs: Sequence[str],
    include_synthetic: bool,
    quick: bool,
    dec_bin: Path,
    work_dir: Path,
) -> List[TrackEntry]:
    tracks: List[TrackEntry] = []

    # 1. Custom inputs provided by the user (--input file.wav or directory)
    for raw in custom_inputs:
        p = Path(raw).expanduser().resolve()
        if p.is_file() and p.suffix.lower() == ".wav":
            tracks.append(TrackEntry(p.stem, f"Real audio file ({p.name})", p, False))
        elif p.is_dir():
            for wp in sorted(p.rglob("*.wav")):
                tracks.append(TrackEntry(wp.stem, f"Real audio file ({wp.name})", wp, False))

    # 2. If no manual input was provided, check for real audio in the project (src/output.wav or src/be_moved.rlac)
    if not custom_inputs:
        existing_wav = SRC_DIR / "output.wav"
        existing_rlac = SRC_DIR / "be_moved.rlac"
        if existing_wav.is_file():
            tracks.append(
                TrackEntry(
                    "be_moved_real_hires",
                    "Hi-Res Real Audio (24-bit, 96 kHz, Stereo — src/output.wav)",
                    existing_wav,
                    False,
                )
            )
        elif existing_rlac.is_file():
            rec_wav = work_dir / "be_moved_recovered.wav"
            res = run_measured([str(dec_bin), str(existing_rlac), str(rec_wav)], timeout_s=30.0)
            if res.returncode == 0 and rec_wav.exists():
                tracks.append(
                    TrackEntry(
                        "be_moved_real_hires",
                        "Hi-Res Real Audio (24-bit, 96 kHz, Stereo — from be_moved.rlac)",
                        rec_wav,
                        True,
                    )
                )

    # 3. Diverse synthetic corpus
    if include_synthetic:
        dur_scale = 0.4 if quick else 1.0

        # Track A: CD Music 16-bit / 44.1 kHz Stereo
        n_cd = int(44100 * 15 * dur_scale)
        p_cd = write_wav(
            work_dir / "synth_cd_music_16b_44k.wav",
            synth_music_mix(n_cd, sample_rate=44100, num_channels=2, bits_per_sample=16),
            num_channels=2,
            sample_rate=44100,
            bits_per_sample=16,
        )
        tracks.append(
            TrackEntry(
                "synth_cd_music_16b_44k",
                "Complex Synthetic Music (16-bit, 44.1 kHz, Stereo)",
                p_cd,
                True,
            )
        )

        # Track B: Speech/Podcast with silent pauses 16-bit / 48 kHz
        n_sp = int(48000 * 15 * dur_scale)
        p_sp = write_wav(
            work_dir / "synth_voice_bursts_16b_48k.wav",
            synth_speech_bursts(n_sp, sample_rate=48000, num_channels=2, bits_per_sample=16),
            num_channels=2,
            sample_rate=48000,
            bits_per_sample=16,
        )
        tracks.append(
            TrackEntry(
                "synth_voice_bursts_16b_48k",
                "Voice/Formants + 60% Silence (16-bit, 48 kHz, Stereo)",
                p_sp,
                True,
            )
        )

        # Track C: 5.1 Surround (6 channels) 24-bit / 48 kHz
        n_mc = int(48000 * 8 * dur_scale)
        p_mc = write_wav(
            work_dir / "synth_surround_5_1_24b_48k.wav",
            synth_music_mix(n_mc, sample_rate=48000, num_channels=6, bits_per_sample=24),
            num_channels=6,
            sample_rate=48000,
            bits_per_sample=24,
        )
        tracks.append(
            TrackEntry(
                "synth_surround_5_1_24b_48k",
                "5.1 Surround Multichannel (24-bit, 48 kHz, 6 channels)",
                p_mc,
                True,
            )
        )

        # Track D: DAW Master IEEE Float 32-bit / 48 kHz
        n_fl = int(48000 * 10 * dur_scale)
        p_fl = write_wav(
            work_dir / "synth_daw_float32_48k.wav",
            synth_music_mix(
                n_fl, sample_rate=48000, num_channels=2, bits_per_sample=32, is_float=True
            ),
            num_channels=2,
            sample_rate=48000,
            bits_per_sample=32,
            is_float=True,
        )
        tracks.append(
            TrackEntry(
                "synth_daw_float32_48k",
                "DAW Master IEEE Float (32-bit Float, 48 kHz, Stereo)",
                p_fl,
                True,
            )
        )

    return tracks


def benchmark_single_codec_on_track(
    track: TrackEntry,
    info: WavInfo,
    wav_bytes: int,
    codec: CodecSpec,
    runs: int,
    work_dir: Path,
) -> BenchmarkRow:
    ok_sup, reason = codec.supports_check(info)
    base_row = BenchmarkRow(
        track_name=track.name,
        track_desc=track.description,
        sample_rate=info.sample_rate,
        bits_per_sample=info.bits_per_sample,
        num_channels=info.num_channels,
        is_float=info.is_float,
        duration_s=info.duration_s,
        wav_bytes=wav_bytes,
        pcm_bytes=info.data_size,
        codec_id=codec.codec_id,
        codec_name=codec.display_name,
        family=codec.family,
        supported=ok_sup,
        skip_reason=reason,
    )
    if not ok_sup:
        return base_row

    out_comp = work_dir / f"bench_{track.name}_{codec.codec_id}{codec.ext}"
    out_dec = work_dir / f"bench_{track.name}_{codec.codec_id}_dec.wav"

    enc_walls: List[float] = []
    enc_cpus: List[float] = []
    enc_pcts: List[float] = []
    enc_rss: List[float] = []

    dec_walls: List[float] = []
    dec_cpus: List[float] = []
    dec_pcts: List[float] = []
    dec_rss: List[float] = []

    comp_size = 0
    verified_exact = False

    for r_idx in range(runs):
        out_comp.unlink(missing_ok=True)
        out_dec.unlink(missing_ok=True)

        enc_cmd = codec.build_encode_cmd(track.path, out_comp, info)
        enc_res = run_measured(enc_cmd, timeout_s=180.0, isolate_rss=True)
        if enc_res.returncode != 0 or enc_res.timed_out or enc_res.crashed or not out_comp.exists():
            err = enc_res.stderr.strip().splitlines()[-1] if enc_res.stderr.strip() else "encode failed"
            base_row.error_msg = f"Encode error (rc={enc_res.returncode}): {err[:100]}"
            out_comp.unlink(missing_ok=True)
            return base_row

        comp_size = out_comp.stat().st_size
        enc_walls.append(enc_res.wall_time_s)
        enc_cpus.append(enc_res.total_cpu_s)
        enc_pcts.append(enc_res.cpu_percent)
        enc_rss.append(enc_res.peak_rss_mb)

        dec_cmd = codec.build_decode_cmd(out_comp, out_dec, info)
        dec_res = run_measured(dec_cmd, timeout_s=180.0, isolate_rss=True)
        if dec_res.returncode != 0 or dec_res.timed_out or dec_res.crashed or not out_dec.exists():
            err = dec_res.stderr.strip().splitlines()[-1] if dec_res.stderr.strip() else "decode failed"
            base_row.error_msg = f"Decode error (rc={dec_res.returncode}): {err[:100]}"
            out_comp.unlink(missing_ok=True)
            out_dec.unlink(missing_ok=True)
            return base_row

        dec_walls.append(dec_res.wall_time_s)
        dec_cpus.append(dec_res.total_cpu_s)
        dec_pcts.append(dec_res.cpu_percent)
        dec_rss.append(dec_res.peak_rss_mb)

        if r_idx == 0:
            exact, cmp_msg = compare_wav_bit_exact(track.path, out_dec)
            verified_exact = exact
            if not exact:
                base_row.error_msg = f"NOT BIT-EXACT: {cmp_msg}"

    out_comp.unlink(missing_ok=True)
    out_dec.unlink(missing_ok=True)

    med_enc_wall = statistics.median(enc_walls)
    med_dec_wall = statistics.median(dec_walls)
    total_samples = max(1, info.num_frames * info.num_channels)
    wav_mb = wav_bytes / (1024.0 * 1024.0)

    base_row.bit_exact = verified_exact
    base_row.compressed_bytes = comp_size
    base_row.ratio_pct = (100.0 * comp_size / wav_bytes) if wav_bytes > 0 else 0.0
    base_row.saved_pct = 100.0 - base_row.ratio_pct
    base_row.bits_per_sample_compressed = (8.0 * comp_size) / total_samples

    base_row.enc_wall_s = med_enc_wall
    base_row.enc_realtime_x = info.duration_s / med_enc_wall if med_enc_wall > 0 else 0.0
    base_row.enc_throughput_mbs = wav_mb / med_enc_wall if med_enc_wall > 0 else 0.0
    base_row.enc_cpu_s = statistics.median(enc_cpus)
    base_row.enc_cpu_pct = statistics.median(enc_pcts)
    base_row.enc_peak_rss_mb = max(enc_rss)

    base_row.dec_wall_s = med_dec_wall
    base_row.dec_realtime_x = info.duration_s / med_dec_wall if med_dec_wall > 0 else 0.0
    base_row.dec_throughput_mbs = wav_mb / med_dec_wall if med_dec_wall > 0 else 0.0
    base_row.dec_cpu_s = statistics.median(dec_cpus)
    base_row.dec_cpu_pct = statistics.median(dec_pcts)
    base_row.dec_peak_rss_mb = max(dec_rss)

    return base_row


def format_size(num_bytes: int) -> str:
    if num_bytes >= 1024 * 1024:
        return f"{num_bytes / (1024 * 1024):.2f} MB"
    return f"{num_bytes / 1024.0:.1f} KB"


def print_and_export_reports(rows: List[BenchmarkRow], runs: int) -> None:
    tracks_order: List[str] = []
    for r in rows:
        if r.track_name not in tracks_order:
            tracks_order.append(r.track_name)

    md_lines: List[str] = [
        "# Comparative Benchmark Report — RLAC vs Modern Lossless Audio Codecs",
        "",
        f"- **Runs per codec/track (median):** `{runs}`",
        "- **Telemetry:** Kernel `os.wait4` (`rusage`: `ru_utime + ru_stime` for CPU time, `ru_maxrss` for Peak RSS RAM) + `perf_counter` for wall-clock time.",
        "- **Lossless Verification:** 100% bit-exact comparison of decoded PCM payload against the source WAV.",
        "",
    ]

    print("\n" + "=" * 124)
    print(f" RLAC — COMPARATIVE LOSSLESS CODEC BENCHMARK (Median of {runs} runs)")
    print("=" * 124)

    for tname in tracks_order:
        trows = [r for r in rows if r.track_name == tname]
        head = trows[0]
        fmt_label = "Float32" if head.is_float else f"{head.bits_per_sample}-bit PCM"

        # RLAC reference (slow if available, otherwise normal) for size delta
        rlac_ref = next(
            (r for r in trows if r.codec_id == "rlac_slow" and r.bit_exact),
            next((r for r in trows if r.codec_id == "rlac_normal" and r.bit_exact), None),
        )

        title = (
            f"{head.track_name} — {head.track_desc} | "
            f"{head.sample_rate} Hz, {fmt_label}, {head.num_channels} ch, "
            f"{head.duration_s:.2f}s ({format_size(head.wav_bytes)})"
        )
        print(f"\n> {title}")
        print("-" * 124)
        print(
            f"{'Codec':<24} | {'Size':>11} | {'Ratio':>6} | {'bps':>5} | {'vs RLAC':>9} | "
            f"{'Enc (s)':>7} | {'Enc xRT':>7} | {'Enc CPU':>7} | {'Enc RAM':>7} | "
            f"{'Dec (s)':>7} | {'Dec xRT':>7} | {'Dec CPU':>7} | {'Dec RAM':>7} | {'Exact':>5}"
        )
        print("-" * 124)

        md_lines.append(f"## Track: `{head.track_name}`")
        md_lines.append(
            f"**Specification:** {head.track_desc} — `{head.sample_rate} Hz`, `{fmt_label}`, "
            f"`{head.num_channels} ch`, `{head.duration_s:.2f}s`, Source: `{head.wav_bytes:,} B` ({format_size(head.wav_bytes)})"
        )
        md_lines.append("")
        md_lines.append(
            "| Codec | Size (B) | Ratio (%) | Saved (%) | bps | Delta vs RLAC slow | "
            "Enc (s) | Enc (xRT) | Enc CPU (%) | Enc RAM (MB) | "
            "Dec (s) | Dec (xRT) | Dec CPU (%) | Dec RAM (MB) | Bit-Exact |"
        )
        md_lines.append(
            "|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|:---:|"
        )

        # Sort supported codecs by ascending compressed size to highlight compression ranking
        valid_rows = sorted(
            [r for r in trows if r.supported and not r.error_msg],
            key=lambda x: x.compressed_bytes,
        )
        other_rows = [r for r in trows if not r.supported or r.error_msg]

        for r in valid_rows:
            delta_str = "ref"
            if rlac_ref is not None and r.codec_id != rlac_ref.codec_id:
                diff_kb = (r.compressed_bytes - rlac_ref.compressed_bytes) / 1024.0
                sign = "+" if diff_kb >= 0 else ""
                delta_str = f"{sign}{diff_kb:.1f} KB"

            exact_tag = "PASS" if r.bit_exact else "FAIL"
            print(
                f"{r.codec_name:<24} | {r.compressed_bytes:>10,}B | {r.ratio_pct:>5.2f}% | "
                f"{r.bits_per_sample_compressed:>5.2f} | {delta_str:>9} | "
                f"{r.enc_wall_s:>6.3f}s | {r.enc_realtime_x:>6.1f}x | {r.enc_cpu_pct:>6.0f}% | {r.enc_peak_rss_mb:>5.1f}MB | "
                f"{r.dec_wall_s:>6.3f}s | {r.dec_realtime_x:>6.1f}x | {r.dec_cpu_pct:>6.0f}% | {r.dec_peak_rss_mb:>5.1f}MB | "
                f"{exact_tag:>5}"
            )
            md_lines.append(
                f"| **{r.codec_name}** | `{r.compressed_bytes:,}` | {r.ratio_pct:.2f}% | {r.saved_pct:.2f}% | "
                f"{r.bits_per_sample_compressed:.2f} | `{delta_str}` | "
                f"{r.enc_wall_s:.3f}s | {r.enc_realtime_x:.1f}x | {r.enc_cpu_pct:.0f}% | {r.enc_peak_rss_mb:.1f} | "
                f"{r.dec_wall_s:.3f}s | {r.dec_realtime_x:.1f}x | {r.dec_cpu_pct:.0f}% | {r.dec_peak_rss_mb:.1f} | "
                f"{exact_tag} |"
            )

        for r in other_rows:
            msg = r.skip_reason if not r.supported else r.error_msg
            print(f"{r.codec_name:<24} | {'N/A':>11} |   —    |   —   |     —     | {msg}")
            md_lines.append(
                f"| *{r.codec_name}* | — | — | — | — | — | — | — | — | — | — | — | — | — | _{msg}_ |"
            )
        md_lines.append("")

    md_path = REPORTS_DIR / "benchmark_report.md"
    json_path = REPORTS_DIR / "benchmark_results.json"
    csv_path = REPORTS_DIR / "benchmark_results.csv"

    md_path.write_text("\n".join(md_lines), encoding="utf-8")
    json_path.write_text(
        json.dumps([asdict(r) for r in rows], indent=2, ensure_ascii=False),
        encoding="utf-8",
    )
    if rows:
        with csv_path.open("w", newline="", encoding="utf-8") as f:
            writer = csv.DictWriter(f, fieldnames=list(asdict(rows[0]).keys()))
            writer.writeheader()
            for r in rows:
                writer.writerow(asdict(r))

    print("\nReports saved to:")
    print(f"  - Markdown : {md_path}")
    print(f"  - JSON     : {json_path}")
    print(f"  - CSV      : {csv_path}")


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Comparative Benchmark: RLAC vs FLAC, WavPack, ALAC, TTA, and others"
    )
    parser.add_argument(
        "--input",
        "-i",
        action="append",
        default=[],
        help="WAV file or directory containing WAV files to include in the benchmark (repeatable)",
    )
    parser.add_argument(
        "--no-synthetic",
        action="store_true",
        help="Run only on provided or discovered real WAV files",
    )
    parser.add_argument(
        "--runs",
        "-r",
        type=int,
        default=2,
        help="Number of runs per codec/track for median calculation (default: 2)",
    )
    parser.add_argument(
        "--quick",
        action="store_true",
        help="Quick mode: shorter synthetic signals, 1 run, and skip ultra-slow external presets",
    )
    args = parser.parse_args()

    ensure_dirs()
    enc_bin, dec_bin = ensure_release_binaries()

    work_dir = TMP_DIR / "benchmark"
    if work_dir.exists():
        shutil.rmtree(work_dir)
    work_dir.mkdir(parents=True, exist_ok=True)

    runs = 1 if args.quick else max(1, args.runs)
    codecs = discover_codecs(enc_bin, dec_bin, fast_suite=args.quick)
    tracks = prepare_benchmark_tracks(
        custom_inputs=args.input,
        include_synthetic=not args.no_synthetic,
        quick=args.quick,
        dec_bin=dec_bin,
        work_dir=work_dir,
    )

    if not tracks:
        print("No WAV tracks found for benchmarking.", file=sys.stderr)
        return 1

    print(
        f"Starting benchmark with {len(codecs)} codec configurations across {len(tracks)} track(s) "
        f"({runs} run(s) each)..."
    )

    t0 = time.perf_counter()
    all_rows: List[BenchmarkRow] = []
    for track in tracks:
        info, _ = read_wav_raw_pcm(track.path)
        wav_sz = track.path.stat().st_size
        print(f"  -> Evaluating track: {track.name} ({format_size(wav_sz)})...")
        for codec in codecs:
            row = benchmark_single_codec_on_track(
                track=track,
                info=info,
                wav_bytes=wav_sz,
                codec=codec,
                runs=runs,
                work_dir=work_dir,
            )
            all_rows.append(row)

        if track.is_temporary:
            track.path.unlink(missing_ok=True)

    print_and_export_reports(all_rows, runs=runs)
    print(f"Benchmark completed in {time.perf_counter() - t0:.2f}s.")

    # Return non-zero only if RLAC itself fails or is not bit-exact on any track
    rlac_failures = [
        r for r in all_rows if r.family == "RLAC" and (bool(r.error_msg) or not r.bit_exact)
    ]
    return 1 if rlac_failures else 0


if __name__ == "__main__":
    sys.exit(main())
