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
Shared infrastructure for the RLAC codec test and benchmark suite.

Provides:
- Automatic compilation of release binaries, sanitized binaries (ASan/UBSan),
  and the C++ API test harness.
- Safe subprocess execution with kernel-level telemetry via os.wait4 (rusage):
  wall-clock time, CPU time (user/sys/%), peak RAM (RSS), timeout enforcement,
  and optional RLIMIT_AS memory cap to guard against OOM conditions.
- Reading, writing, and bit-exact comparison of WAV files (8/16/24/32-bit PCM,
  IEEE Float32, and WAVEFORMATEXTENSIBLE).
- Synthetic signal generators (harmonic music, speech bursts, noise, silence,
  wasted bits, etc.).
- Binary RLAC bitstream builder and mutator with exact CRC-8 (0x07) and
  CRC-16 (0x8005) computation.
"""

from __future__ import annotations

import dataclasses
import hashlib
import math
import os
import resource
import shutil
import signal
import struct
import subprocess
import tempfile
import threading
import time
from pathlib import Path
from typing import Callable, Dict, List, Optional, Sequence, Tuple

import numpy as np

# ---------------------------------------------------------------------------
# Project Paths
# ---------------------------------------------------------------------------

TESTS_DIR = Path(__file__).resolve().parent
PROJECT_ROOT = TESTS_DIR.parent
SRC_DIR = PROJECT_ROOT / "src"
LIB_DIR = SRC_DIR / "librlac++"
BIN_DIR = SRC_DIR / "bin"

ENCODE_BIN = BIN_DIR / "encode"
DECODE_BIN = BIN_DIR / "decode"

BUILD_DIR = TESTS_DIR / ".build"
TMP_DIR = TESTS_DIR / ".tmp"
REPORTS_DIR = TESTS_DIR / "reports"

ENCODE_SAN_BIN = BUILD_DIR / "encode_san"
DECODE_SAN_BIN = BUILD_DIR / "decode_san"
API_HARNESS_BIN = BUILD_DIR / "api_harness"
API_HARNESS_SAN_BIN = BUILD_DIR / "api_harness_san"


def ensure_dirs() -> None:
    BUILD_DIR.mkdir(parents=True, exist_ok=True)
    TMP_DIR.mkdir(parents=True, exist_ok=True)
    REPORTS_DIR.mkdir(parents=True, exist_ok=True)


# ---------------------------------------------------------------------------
# Binary Compilation (Release, ASan/UBSan, and C++ API Harness)
# ---------------------------------------------------------------------------

COMMON_CPP_FILES = [
    "crc.cpp",
    "durbin.cpp",
    "lpc.cpp",
    "md5.cpp",
    "metadata.cpp",
    "multichannel.cpp",
    "rice.cpp",
    "zigzag.cpp",
]

ENCODE_LIB_FILES = COMMON_CPP_FILES + [
    "bitwriter.cpp",
    "blocks.cpp",
    "encoder.cpp",
    "frames.cpp",
    "heuristics.cpp",
    "rle.cpp",
]

DECODE_LIB_FILES = COMMON_CPP_FILES + [
    "bitreader.cpp",
    "decoder.cpp",
    "membitreader.cpp",
]

ALL_LIB_FILES = sorted(set(ENCODE_LIB_FILES + DECODE_LIB_FILES))


def ensure_release_binaries(force: bool = False) -> Tuple[Path, Path]:
    """Ensure src/bin/encode and src/bin/decode are up to date via Makefile."""
    _ = force
    proc = subprocess.run(
        ["make", "-j"],
        cwd=str(PROJECT_ROOT),
        capture_output=True,
        text=True,
    )
    if proc.returncode != 0:
        raise RuntimeError(
            f"Failed to build RLAC via Makefile:\n{proc.stdout}\n{proc.stderr}"
        )
    return ENCODE_BIN, DECODE_BIN


def _needs_rebuild(target: Path, sources: Sequence[Path]) -> bool:
    if not target.exists():
        return True
    target_mtime = target.stat().st_mtime
    for src in sources:
        if src.stat().st_mtime > target_mtime:
            return True
    return False


def probe_sanitizer_flags(cxx: str = "g++") -> Tuple[List[str], str]:
    """
    Automatically detect the strongest sanitizer instrumentation flags supported by the host:
    1. Full ASan + UBSan + _GLIBCXX_ASSERTIONS (when libasan/libubsan are installed).
    2. Inline UBSan + BoundsSan via hardware trap (-fsanitize-trap=all) + _GLIBCXX_ASSERTIONS
       (works without requiring libasan.so / libubsan.so on the system).
    """
    full_flags = ["-fsanitize=address,undefined", "-fno-omit-frame-pointer", "-D_GLIBCXX_ASSERTIONS"]
    probe = subprocess.run(
        [cxx, *full_flags, "-x", "c++", "-", "-o", os.devnull],
        input="int main(){return 0;}",
        text=True,
        capture_output=True,
    )
    if probe.returncode == 0:
        return full_flags, "ASan + UBSan + GLIBCXX_ASSERTIONS"

    trap_flags = [
        "-fsanitize=undefined,bounds",
        "-fsanitize-trap=all",
        "-fno-omit-frame-pointer",
        "-D_GLIBCXX_ASSERTIONS",
    ]
    probe2 = subprocess.run(
        [cxx, *trap_flags, "-x", "c++", "-", "-o", os.devnull],
        input="int main(){return 0;}",
        text=True,
        capture_output=True,
    )
    if probe2.returncode == 0:
        return trap_flags, "UBSan/BoundsTrap + GLIBCXX_ASSERTIONS"

    return ["-D_GLIBCXX_ASSERTIONS"], "GLIBCXX_ASSERTIONS"


def ensure_sanitized_binaries(force: bool = False) -> Tuple[Path, Path]:
    """
    Build instrumented binaries (ASan/UBSan or UBSan-Trap + GLIBCXX_ASSERTIONS)
    into tests/.build/ without modifying src/bin/ or src/obj/.
    """
    ensure_dirs()
    cxx = os.environ.get("CXX", "g++")
    san_flags, _ = probe_sanitizer_flags(cxx)
    flags = [
        "-O1",
        "-g",
        "-std=c++17",
        "-pthread",
        *san_flags,
    ]
    headers = list(LIB_DIR.glob("*.hpp"))

    enc_srcs = [LIB_DIR / f for f in ENCODE_LIB_FILES] + [SRC_DIR / "main" / "encoder.cpp"]
    if force or _needs_rebuild(ENCODE_SAN_BIN, enc_srcs + headers):
        cmd = [cxx, *flags, *[str(p) for p in enc_srcs], "-o", str(ENCODE_SAN_BIN)]
        res = subprocess.run(cmd, cwd=str(PROJECT_ROOT), capture_output=True, text=True)
        if res.returncode != 0:
            raise RuntimeError(f"Failed to compile encode_san:\n{res.stderr}")

    dec_srcs = [LIB_DIR / f for f in DECODE_LIB_FILES] + [SRC_DIR / "main" / "decoder.cpp"]
    if force or _needs_rebuild(DECODE_SAN_BIN, dec_srcs + headers):
        cmd = [cxx, *flags, *[str(p) for p in dec_srcs], "-o", str(DECODE_SAN_BIN)]
        res = subprocess.run(cmd, cwd=str(PROJECT_ROOT), capture_output=True, text=True)
        if res.returncode != 0:
            raise RuntimeError(f"Failed to compile decode_san:\n{res.stderr}")

    return ENCODE_SAN_BIN, DECODE_SAN_BIN


def ensure_api_harness(sanitized: bool = False, force: bool = False) -> Path:
    """Compile tests/cpp_api_harness.cpp against librlac++ into tests/.build/."""
    ensure_dirs()
    cxx = os.environ.get("CXX", "g++")
    harness_src = TESTS_DIR / "cpp_api_harness.cpp"
    target = API_HARNESS_SAN_BIN if sanitized else API_HARNESS_BIN

    flags = ["-std=c++17", "-pthread", f"-I{LIB_DIR}"]
    if sanitized:
        san_flags, _ = probe_sanitizer_flags(cxx)
        flags += ["-O1", "-g", *san_flags]
    else:
        flags += ["-O3"]

    lib_srcs = [LIB_DIR / f for f in ALL_LIB_FILES]
    headers = list(LIB_DIR.glob("*.hpp"))
    if force or _needs_rebuild(target, [harness_src, *lib_srcs, *headers]):
        cmd = [cxx, *flags, str(harness_src), *[str(p) for p in lib_srcs], "-o", str(target)]
        res = subprocess.run(cmd, cwd=str(PROJECT_ROOT), capture_output=True, text=True)
        if res.returncode != 0:
            raise RuntimeError(f"Failed to compile cpp_api_harness:\n{res.stderr}")
    return target


# ---------------------------------------------------------------------------
# Process Execution with Kernel Telemetry (os.wait4 + rusage)
# ---------------------------------------------------------------------------

@dataclasses.dataclass
class ProcessResult:
    cmd: List[str]
    returncode: int
    stdout: str
    stderr: str
    wall_time_s: float
    user_cpu_s: float
    sys_cpu_s: float
    total_cpu_s: float
    cpu_percent: float
    peak_rss_kb: int
    peak_rss_mb: float
    timed_out: bool = False
    killed_by_signal: bool = False
    signal_num: Optional[int] = None
    signal_name: Optional[str] = None
    has_sanitizer_error: bool = False

    @property
    def crashed(self) -> bool:
        return self.killed_by_signal or self.has_sanitizer_error


def _signal_name(sig_num: int) -> str:
    try:
        return signal.Signals(sig_num).name
    except ValueError:
        return f"SIG{sig_num}"


GNU_TIME_BIN = Path("/usr/bin/time") if Path("/usr/bin/time").is_file() else None


def run_measured(
    cmd: Sequence[str],
    *,
    timeout_s: float = 30.0,
    max_vmem_mb: Optional[int] = None,
    cwd: Optional[Path] = None,
    env: Optional[Dict[str, str]] = None,
    isolate_rss: bool = False,
) -> ProcessResult:
    """
    Execute a command with kernel-level resource measurement (via os.wait4):
    - Wall-clock time (seconds)
    - User + system CPU time (seconds, aggregated across all threads)
    - Peak RSS memory (KiB / MiB). When `isolate_rss=True` and `/usr/bin/time`
      is available, wraps execution with `/usr/bin/time --quiet` to prevent the
      Linux kernel from inheriting the parent Python+NumPy `hiwater_rss` (~55 MB)
      across `fork()`.
    - Safe timeout enforcement via process-group SIGKILL
    - Optional virtual memory limit (RLIMIT_AS) to guard against allocation bombs
    """
    raw_cmd_list = [str(c) for c in cmd]
    rss_tmp_file: Optional[Path] = None
    if isolate_rss and GNU_TIME_BIN is not None:
        fd, tmp_name = tempfile.mkstemp(prefix="rlac_rss_", suffix=".txt", dir=str(TMP_DIR))
        os.close(fd)
        rss_tmp_file = Path(tmp_name)
        exec_cmd_list = [
            str(GNU_TIME_BIN),
            "--quiet",
            "-o",
            str(rss_tmp_file),
            "-f",
            "%M",
            "--",
            *raw_cmd_list,
        ]
    else:
        exec_cmd_list = raw_cmd_list

    proc_env = os.environ.copy()
    if env:
        proc_env.update(env)

    # Ensure sanitizers return an explicit exit code without unrelated leak noise unless requested
    if "ASAN_OPTIONS" not in proc_env:
        proc_env["ASAN_OPTIONS"] = "detect_leaks=0:abort_on_error=0:exitcode=99:allocator_may_return_null=0"
    if "UBSAN_OPTIONS" not in proc_env:
        proc_env["UBSAN_OPTIONS"] = "print_stacktrace=1:halt_on_error=1:exitcode=98"

    def _preexec() -> None:
        os.setsid()
        if max_vmem_mb is not None:
            limit_bytes = int(max_vmem_mb) * 1024 * 1024
            resource.setrlimit(resource.RLIMIT_AS, (limit_bytes, limit_bytes))
        # Disable core dumps during crash/fuzz testing
        resource.setrlimit(resource.RLIMIT_CORE, (0, 0))

    t0 = time.perf_counter()
    proc = subprocess.Popen(
        exec_cmd_list,
        cwd=str(cwd or PROJECT_ROOT),
        env=proc_env,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        preexec_fn=_preexec,
    )

    stdout_chunks: List[bytes] = []
    stderr_chunks: List[bytes] = []

    def _drain(pipe, sink: List[bytes]) -> None:
        try:
            while True:
                data = pipe.read(65536)
                if not data:
                    break
                sink.append(data)
        finally:
            pipe.close()

    t_out = threading.Thread(target=_drain, args=(proc.stdout, stdout_chunks), daemon=True)
    t_err = threading.Thread(target=_drain, args=(proc.stderr, stderr_chunks), daemon=True)
    t_out.start()
    t_err.start()

    timed_out = False

    def _kill_on_timeout() -> None:
        nonlocal timed_out
        timed_out = True
        try:
            os.killpg(proc.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass

    timer = threading.Timer(timeout_s, _kill_on_timeout)
    timer.start()
    try:
        _, wait_status, rusage = os.wait4(proc.pid, 0)
    finally:
        timer.cancel()

    t1 = time.perf_counter()
    wall_s = max(1e-9, t1 - t0)

    exit_code = os.waitstatus_to_exitcode(wait_status)
    # Synchronize internal Popen state to prevent ChildProcessError during GC
    proc.returncode = exit_code

    t_out.join(timeout=2.0)
    t_err.join(timeout=2.0)

    stdout_str = b"".join(stdout_chunks).decode("utf-8", errors="replace")
    stderr_str = b"".join(stderr_chunks).decode("utf-8", errors="replace")

    user_s = float(rusage.ru_utime)
    sys_s = float(rusage.ru_stime)
    total_cpu_s = user_s + sys_s
    cpu_pct = (total_cpu_s / wall_s) * 100.0
    peak_rss_kb = int(rusage.ru_maxrss)
    if rss_tmp_file is not None:
        try:
            txt = rss_tmp_file.read_text(encoding="utf-8", errors="ignore").strip()
            if txt.isdigit():
                peak_rss_kb = int(txt)
        finally:
            rss_tmp_file.unlink(missing_ok=True)
    peak_rss_mb = peak_rss_kb / 1024.0

    killed_by_sig = False
    sig_num: Optional[int] = None
    sig_name: Optional[str] = None
    if exit_code < 0 and not timed_out:
        killed_by_sig = True
        sig_num = -exit_code
        sig_name = _signal_name(sig_num)

    has_san_err = (
        exit_code in (98, 99)
        or "ERROR: AddressSanitizer:" in stderr_str
        or "runtime error:" in stderr_str
        or "SUMMARY: UndefinedBehaviorSanitizer:" in stderr_str
        or "__glibcxx_assert_fail" in stderr_str
        or "Assertion '" in stderr_str
        or (killed_by_sig and sig_name == "SIGILL")
    )

    return ProcessResult(
        cmd=raw_cmd_list,
        returncode=exit_code,
        stdout=stdout_str,
        stderr=stderr_str,
        wall_time_s=wall_s,
        user_cpu_s=user_s,
        sys_cpu_s=sys_s,
        total_cpu_s=total_cpu_s,
        cpu_percent=cpu_pct,
        peak_rss_kb=peak_rss_kb,
        peak_rss_mb=peak_rss_mb,
        timed_out=timed_out,
        killed_by_signal=killed_by_sig,
        signal_num=sig_num,
        signal_name=sig_name,
        has_sanitizer_error=has_san_err,
    )


# ---------------------------------------------------------------------------
# WAV Handling and Bit-Exact PCM Comparison
# ---------------------------------------------------------------------------

@dataclasses.dataclass
class WavInfo:
    audio_format: int  # 1 = PCM, 3 = IEEE Float, 0xFFFE = Extensible
    num_channels: int
    sample_rate: int
    bits_per_sample: int
    data_size: int
    num_frames: int  # samples per channel

    @property
    def is_float(self) -> bool:
        return self.audio_format == 3

    @property
    def duration_s(self) -> float:
        return self.num_frames / self.sample_rate if self.sample_rate > 0 else 0.0


def pack_pcm_samples(
    samples: np.ndarray,
    bits_per_sample: int,
    is_float: bool = False,
) -> bytes:
    """
    Pack an interleaved 1D numpy array (or 2D [frames, channels]) into little-endian WAV bytes.
    - 8-bit: expects int16/int32 in [-128, 127] (offset to uint8 +128) or uint8 directly.
    - 16-bit: little-endian int16.
    - 24-bit: int32 in [-8388608, 8388607] packed as 3 little-endian bytes.
    - 32-bit int: little-endian int32.
    - 32-bit float: float32 or raw uint32 IEEE 754 bit patterns (preserves -0.0f / NaNs).
    """
    flat = np.ascontiguousarray(samples).reshape(-1)
    if is_float:
        if bits_per_sample != 32:
            raise ValueError("RLAC IEEE Float supports 32-bit samples only")
        if flat.dtype == np.uint32:
            return flat.astype("<u4").tobytes()
        return flat.astype("<f4").tobytes()

    if bits_per_sample == 8:
        if flat.dtype == np.uint8:
            return flat.tobytes()
        u8 = (flat.astype(np.int32) + 128).astype(np.uint8)
        return u8.tobytes()
    elif bits_per_sample == 16:
        return flat.astype("<i2").tobytes()
    elif bits_per_sample == 24:
        i32 = flat.astype("<i4")
        raw4 = np.frombuffer(i32.tobytes(), dtype=np.uint8).reshape(-1, 4)
        return np.ascontiguousarray(raw4[:, :3]).tobytes()
    elif bits_per_sample == 32:
        return flat.astype("<i4").tobytes()
    else:
        raise ValueError(f"Unsupported bits_per_sample: {bits_per_sample}")


def write_wav_bytes(
    path: Path,
    raw_pcm: bytes,
    *,
    num_channels: int,
    sample_rate: int,
    bits_per_sample: int,
    is_float: bool = False,
    use_extensible: bool = False,
    extra_chunks_before_data: Optional[Sequence[Tuple[bytes, bytes]]] = None,
    extra_chunks_after_data: Optional[Sequence[Tuple[bytes, bytes]]] = None,
) -> Path:
    """Write a complete RIFF/WAVE file (supporting extra chunks and WAVEFORMATEXTENSIBLE)."""
    bytes_per_sample = bits_per_sample // 8
    block_align = num_channels * bytes_per_sample
    byte_rate = sample_rate * block_align

    if use_extensible:
        audio_format = 0xFFFE
        subformat_guid = (
            b"\x03\x00\x00\x00\x00\x00\x10\x00\x80\x00\x00\xaa\x00\x38\x9b\x71"
            if is_float
            else b"\x01\x00\x00\x00\x00\x00\x10\x00\x80\x00\x00\xaa\x00\x38\x9b\x71"
        )
        ext_body = struct.pack("<HHHHI", 22, bits_per_sample, 0) if False else (
            struct.pack("<HHI", bits_per_sample, 0, 0)[:6]  # placeholder overwritten below
        )
        # cbSize=22, wValidBitsPerSample(2), dwChannelMask(4), SubFormat(16)
        ext_data = struct.pack("<HHI", 22, bits_per_sample, 0) + subformat_guid
        fmt_payload = (
            struct.pack(
                "<HHIIHH",
                audio_format,
                num_channels,
                sample_rate,
                byte_rate,
                block_align,
                bits_per_sample,
            )
            + ext_data
        )
    else:
        audio_format = 3 if is_float else 1
        fmt_payload = struct.pack(
            "<HHIIHH",
            audio_format,
            num_channels,
            sample_rate,
            byte_rate,
            block_align,
            bits_per_sample,
        )

    chunks: List[bytes] = []

    def _append_chunk(cid: bytes, payload: bytes) -> None:
        assert len(cid) == 4
        pad = b"\x00" if (len(payload) & 1) else b""
        chunks.append(cid + struct.pack("<I", len(payload)) + payload + pad)

    _append_chunk(b"fmt ", fmt_payload)
    if extra_chunks_before_data:
        for cid, cdata in extra_chunks_before_data:
            _append_chunk(cid, cdata)

    _append_chunk(b"data", raw_pcm)

    if extra_chunks_after_data:
        for cid, cdata in extra_chunks_after_data:
            _append_chunk(cid, cdata)

    body = b"WAVE" + b"".join(chunks)
    riff = b"RIFF" + struct.pack("<I", len(body) & 0xFFFFFFFF) + body
    path.write_bytes(riff)
    return path


def write_wav(
    path: Path,
    samples: np.ndarray,
    *,
    num_channels: int,
    sample_rate: int,
    bits_per_sample: int,
    is_float: bool = False,
    use_extensible: bool = False,
    extra_chunks_before_data: Optional[Sequence[Tuple[bytes, bytes]]] = None,
) -> Path:
    raw_pcm = pack_pcm_samples(samples, bits_per_sample, is_float=is_float)
    return write_wav_bytes(
        path,
        raw_pcm,
        num_channels=num_channels,
        sample_rate=sample_rate,
        bits_per_sample=bits_per_sample,
        is_float=is_float,
        use_extensible=use_extensible,
        extra_chunks_before_data=extra_chunks_before_data,
    )


def read_wav_raw_pcm(path: Path) -> Tuple[WavInfo, bytes]:
    """Read technical metadata and exact raw bytes from the 'data' chunk of a WAV file."""
    blob = path.read_bytes()
    if len(blob) < 12 or blob[:4] != b"RIFF" or blob[8:12] != b"WAVE":
        raise ValueError(f"Invalid RIFF/WAVE header in {path}")

    pos = 12
    fmt_info = None
    raw_data = None

    while pos + 8 <= len(blob):
        cid = blob[pos : pos + 4]
        csize = struct.unpack_from("<I", blob, pos + 4)[0]
        pos += 8
        cend = pos + csize

        if cid == b"fmt ":
            if csize < 16 or pos + 16 > len(blob):
                raise ValueError("Invalid fmt chunk")
            afmt, nch, sr, _br, _ba, bps = struct.unpack_from("<HHIIHH", blob, pos)
            if afmt == 0xFFFE and csize >= 40 and pos + 40 <= len(blob):
                sub_afmt = struct.unpack_from("<H", blob, pos + 24)[0]
                if sub_afmt in (1, 3):
                    afmt = sub_afmt
            fmt_info = (afmt, nch, sr, bps)
        elif cid == b"data":
            raw_data = blob[pos : min(cend, len(blob))]

        pos = cend + (csize & 1)
        if fmt_info is not None and raw_data is not None:
            break

    if fmt_info is None or raw_data is None:
        raise ValueError(f"Incomplete WAV file (missing fmt or data chunk): {path}")

    afmt, nch, sr, bps = fmt_info
    bps_bytes = max(1, bps // 8)
    nframes = len(raw_data) // max(1, nch * bps_bytes)
    info = WavInfo(
        audio_format=afmt,
        num_channels=nch,
        sample_rate=sr,
        bits_per_sample=bps,
        data_size=len(raw_data),
        num_frames=nframes,
    )
    return info, raw_data


def compare_wav_bit_exact(orig_path: Path, dec_path: Path) -> Tuple[bool, str]:
    """
    Compare two WAV files for bit-exact PCM equality, verifying sample rate,
    channel count, bit depth, and sample type (int vs float, including -0.0f).
    """
    try:
        orig_info, orig_pcm = read_wav_raw_pcm(orig_path)
        dec_info, dec_pcm = read_wav_raw_pcm(dec_path)
    except Exception as exc:
        return False, f"Failed to read WAV for comparison: {exc}"

    orig_is_float = orig_info.audio_format == 3
    dec_is_float = dec_info.audio_format == 3
    if orig_is_float != dec_is_float:
        return False, f"Format mismatch: orig float={orig_is_float} vs dec float={dec_is_float}"
    if orig_info.num_channels != dec_info.num_channels:
        return False, f"Channel count mismatch: {orig_info.num_channels} vs {dec_info.num_channels}"
    if orig_info.sample_rate != dec_info.sample_rate:
        return False, f"Sample rate mismatch: {orig_info.sample_rate} vs {dec_info.sample_rate}"
    if orig_info.bits_per_sample != dec_info.bits_per_sample:
        return (
            False,
            f"Bit depth mismatch: {orig_info.bits_per_sample} vs {dec_info.bits_per_sample}",
        )
    if len(orig_pcm) != len(dec_pcm):
        return False, f"PCM size mismatch: {len(orig_pcm)} B vs {len(dec_pcm)} B"

    if orig_pcm == dec_pcm:
        return True, "OK (100% bit-exact)"

    # Locate the first differing byte/sample for precise diagnostics
    arr_a = np.frombuffer(orig_pcm, dtype=np.uint8)
    arr_b = np.frombuffer(dec_pcm, dtype=np.uint8)
    diff_Indices = np.flatnonzero(arr_a != arr_b)
    first_byte = int(diff_Indices[0])
    bps_bytes = orig_info.bits_per_sample // 8
    sample_idx = first_byte // bps_bytes
    frame_idx = sample_idx // orig_info.num_channels
    ch_idx = sample_idx % orig_info.num_channels
    return (
        False,
        f"Bit mismatch at byte {first_byte} (frame {frame_idx}, channel {ch_idx}): "
        f"expected 0x{orig_pcm[first_byte]:02X}, got 0x{dec_pcm[first_byte]:02X} "
        f"({len(diff_Indices)} differing bytes out of {len(orig_pcm)})",
    )


def pcm_sha256(path: Path) -> str:
    _, pcm = read_wav_raw_pcm(path)
    return hashlib.sha256(pcm).hexdigest()


# ---------------------------------------------------------------------------
# Synthetic Signal Generators for Tests and Benchmarks
# ---------------------------------------------------------------------------

def _scale_to_int_range(norm_signal: np.ndarray, bits_per_sample: int) -> np.ndarray:
    """Convert a float64 signal in [-1.0, 1.0] to integer PCM at the target bit depth."""
    clipped = np.clip(norm_signal, -1.0, 1.0)
    if bits_per_sample == 8:
        return np.round(clipped * 127.0).astype(np.int16)
    elif bits_per_sample == 16:
        return np.round(clipped * 32767.0).astype(np.int16)
    elif bits_per_sample == 24:
        return np.round(clipped * 8388607.0).astype(np.int32)
    elif bits_per_sample == 32:
        return np.round(clipped * 2147483647.0).astype(np.int32)
    raise ValueError(f"Invalid bits_per_sample: {bits_per_sample}")


def synth_music_mix(
    num_frames: int,
    sample_rate: int = 44100,
    num_channels: int = 2,
    bits_per_sample: int = 16,
    is_float: bool = False,
    seed: int = 42,
) -> np.ndarray:
    """
    Synthesize a realistic multi-component musical track (harmonic chords with
    vibrato, bass line, exponential percussive transients, subtle ambient noise,
    and correlated stereo imaging with dynamic sections).
    """
    rng = np.random.default_rng(seed)
    t = np.arange(num_frames, dtype=np.float64) / float(sample_rate)

    # Harmonic progression (4 root notes changing every 1.2 s)
    chord_roots = np.array([110.0, 146.83, 164.81, 130.81])
    section = (t / 1.2).astype(np.int64) % len(chord_roots)
    f0 = chord_roots[section]

    # Harmonics with natural roll-off and mild FM vibrato
    vibrato = 1.0 + 0.002 * np.sin(2.0 * np.pi * 5.2 * t)
    phase_base = 2.0 * np.pi * np.cumsum(f0 * vibrato) / float(sample_rate)

    harm_l = np.zeros(num_frames, dtype=np.float64)
    harm_r = np.zeros(num_frames, dtype=np.float64)
    for h in range(1, 9):
        amp = 0.28 / (h ** 1.15)
        pan = 0.5 + 0.35 * math.sin(h * 1.1)
        wave = amp * np.sin(h * phase_base + 0.3 * h)
        harm_l += wave * math.sqrt(1.0 - pan)
        harm_r += wave * math.sqrt(pan)

    # Centered sub-harmonic bass (strong Mid correlation)
    bass = 0.25 * np.sin(0.5 * phase_base) + 0.08 * np.sin(1.5 * phase_base)

    # Periodic percussive transients (kick + noisy hi-hat every 0.5 s)
    beat_phase = np.mod(t, 0.5)
    kick_env = np.exp(-beat_phase * 28.0)
    kick = 0.25 * kick_env * np.sin(2.0 * np.pi * (55.0 + 90.0 * kick_env) * beat_phase)

    hat_phase = np.mod(t + 0.25, 0.25)
    hat_env = np.exp(-hat_phase * 85.0)
    noise_l = rng.normal(0.0, 1.0, num_frames)
    noise_r = rng.normal(0.0, 1.0, num_frames)
    hat_l = 0.06 * hat_env * noise_l
    hat_r = 0.06 * hat_env * noise_r

    # Macroscopic dynamic envelope (includes a brief digital silence gap)
    macro_env = 0.75 + 0.20 * np.sin(2.0 * np.pi * 0.25 * t)
    silence_mask = ((t > 0.85) & (t < 0.95))
    macro_env[silence_mask] = 0.0

    ch_l = (harm_l + bass + kick + hat_l + 0.0004 * noise_l) * macro_env
    ch_r = (harm_r + bass + kick + hat_r + 0.0004 * noise_r) * macro_env
    ch_l[silence_mask] = 0.0
    ch_r[silence_mask] = 0.0

    channels = []
    for c in range(num_channels):
        if c == 0:
            sig = ch_l
        elif c == 1:
            sig = ch_r
        elif c == 2:  # Center
            sig = 0.5 * (ch_l + ch_r)
        elif c == 3:  # LFE
            sig = (bass + kick) * macro_env
        else:
            shift = (c * 137) % max(1, num_frames)
            sig = 0.6 * np.roll(ch_l if c % 2 == 0 else ch_r, shift)
        channels.append(sig)

    interleaved = np.column_stack(channels).reshape(-1)
    if is_float:
        return interleaved.astype(np.float32)
    return _scale_to_int_range(interleaved, bits_per_sample)


def synth_speech_bursts(
    num_frames: int,
    sample_rate: int = 44100,
    num_channels: int = 2,
    bits_per_sample: int = 16,
) -> np.ndarray:
    """Speech/podcast-like signal with formant syllables and ~60% silent pauses."""
    rng = np.random.default_rng(101)
    t = np.arange(num_frames, dtype=np.float64) / float(sample_rate)

    # Glottal pulse train + formants at ~500 Hz, 1500 Hz, 2500 Hz
    f0 = 135.0 + 25.0 * np.sin(2.0 * np.pi * 1.7 * t)
    phase = 2.0 * np.pi * np.cumsum(f0) / float(sample_rate)
    voiced = (
        0.35 * np.sin(phase)
        + 0.25 * np.sin(4.0 * phase)
        + 0.15 * np.sin(11.0 * phase)
        + 0.07 * np.sin(18.0 * phase)
    )
    fricative = 0.08 * rng.normal(0.0, 1.0, num_frames) * (np.sin(2.0 * np.pi * 4.3 * t) > 0.7)

    # Syllable gate (40% active, 60% exact silence -> exercises k=31)
    syllable_gate = (np.sin(2.0 * np.pi * 2.1 * t) > 0.22).astype(np.float64)
    mono = (voiced + fricative) * syllable_gate

    cols = [mono * (1.0 - 0.05 * (c % 2)) for c in range(num_channels)]
    interleaved = np.column_stack(cols).reshape(-1)
    return _scale_to_int_range(interleaved, bits_per_sample)


# ---------------------------------------------------------------------------
# CRC-8 (0x07), CRC-16 (0x8005), and RLAC Binary Builder
# ---------------------------------------------------------------------------

def _make_crc8_table() -> List[int]:
    table = []
    for i in range(256):
        c = i
        for _ in range(8):
            if c & 0x80:
                c = ((c << 1) ^ 0x07) & 0xFF
            else:
                c = (c << 1) & 0xFF
        table.append(c)
    return table


def _make_crc16_table() -> List[int]:
    table = []
    for i in range(256):
        c = (i << 8) & 0xFFFF
        for _ in range(8):
            if c & 0x8000:
                c = ((c << 1) ^ 0x8005) & 0xFFFF
            else:
                c = (c << 1) & 0xFFFF
        table.append(c)
    return table


CRC8_TABLE = _make_crc8_table()
CRC16_TABLE = _make_crc16_table()


def crc8_rlac(data: bytes) -> int:
    crc = 0
    for b in data:
        crc = CRC8_TABLE[(crc ^ b) & 0xFF]
    return crc


def crc16_rlac(data: bytes) -> int:
    crc = 0
    for b in data:
        crc = ((crc << 8) & 0xFFFF) ^ CRC16_TABLE[((crc >> 8) ^ b) & 0xFF]
    return crc


def zigzag_in(n: int) -> int:
    return (n << 1) if n >= 0 else (-(n << 1) - 1)


class RLACBitBuilder:
    """Exact Python replica of C++ RLAC_BitWriter for crafting frames and headers."""

    def __init__(self) -> None:
        self.buf = bytearray()
        self.cur_byte = 0
        self.bit_pos = 0

    def write_bit(self, bit: int) -> None:
        self.cur_byte = ((self.cur_byte << 1) | (1 if bit else 0)) & 0xFF
        self.bit_pos += 1
        if self.bit_pos == 8:
            self.buf.append(self.cur_byte)
            self.cur_byte = 0
            self.bit_pos = 0

    def write_bits(self, value: int, num_bits: int) -> None:
        for i in range(num_bits):
            shift = num_bits - 1 - i
            self.write_bit((value >> shift) & 1)

    def fill_byte(self) -> None:
        if self.bit_pos > 0:
            self.cur_byte = (self.cur_byte << (8 - self.bit_pos)) & 0xFF
            self.buf.append(self.cur_byte)
            self.cur_byte = 0
            self.bit_pos = 0

    def write_bytes(self, raw: bytes) -> None:
        self.fill_byte()
        self.buf.extend(raw)

    def to_bytes(self) -> bytes:
        self.fill_byte()
        return bytes(self.buf)


def build_rlac_global_header(
    *,
    signature: bytes = b"RLAC",
    format_version: int = 1,
    num_channels: int = 1,
    bits_per_sample: int = 16,
    is_float: bool = False,
    sample_rate_code: Optional[int] = None,
    sample_rate: int = 44100,
    num_frames: int = 1,
    pcm_md5: bytes = b"\x00" * 16,
    metadata_total_size: Optional[int] = None,
    metadata_payload: bytes = b"",
) -> bytes:
    """Build an RLAC global header with full bit-level control over every field."""
    bw = RLACBitBuilder()
    bw.write_bytes(signature)
    bw.write_bits(format_version, 8)
    bw.write_bits(num_channels, 8)
    bw.write_bits(bits_per_sample, 6)
    bw.write_bit(1 if is_float else 0)

    if sample_rate_code is None:
        sr_map = {44100: 0, 48000: 1, 96000: 2, 192000: 3}
        if sample_rate in sr_map:
            code = sr_map[sample_rate]
            bw.write_bits(code, 3)
        elif sample_rate <= 65535:
            bw.write_bits(4, 3)
            bw.write_bits(sample_rate, 16)
        else:
            bw.write_bits(5, 3)
            bw.write_bits(sample_rate, 32)
    else:
        bw.write_bits(sample_rate_code, 3)
        if sample_rate_code == 4:
            bw.write_bits(sample_rate & 0xFFFF, 16)
        elif sample_rate_code == 5:
            bw.write_bits(sample_rate & 0xFFFFFFFF, 32)

    bw.fill_byte()
    bw.write_bits(num_frames & 0xFFFFFFFF, 32)
    bw.write_bytes(pcm_md5)

    meta_sz = len(metadata_payload) if metadata_total_size is None else metadata_total_size
    bw.write_bits(meta_sz & 0xFFFFFFFF, 32)
    if metadata_payload:
        bw.write_bytes(metadata_payload)
    return bw.to_bytes()


def build_rlac_frame(
    payload: bytes,
    *,
    num_samples: int,
    num_channels: int = 1,
    stereo_modes: Optional[Sequence[int]] = None,
    sync_code: int = 0xFFF8,
    override_payload_size: Optional[int] = None,
    override_crc8: Optional[int] = None,
    override_crc16: Optional[int] = None,
) -> bytes:
    """
    Pack an RLAC frame payload, automatically computing valid CRC-8 (header)
    and CRC-16 (payload) checksums, or overriding them for corruption testing.
    """
    hdr = RLACBitBuilder()
    hdr.write_bits(sync_code & 0xFFFF, 16)
    p_size = len(payload) if override_payload_size is None else override_payload_size
    hdr.write_bits(p_size & 0xFFFFFFFF, 32)
    hdr.write_bits(num_samples & 0xFFFFFFFF, 32)

    pairs = num_channels // 2
    modes = list(stereo_modes) if stereo_modes is not None else [3] * pairs
    for m in modes[:pairs]:
        hdr.write_bits(m & 0x3, 2)
    hdr.fill_byte()

    hdr_bytes = hdr.to_bytes()
    c8 = crc8_rlac(hdr_bytes) if override_crc8 is None else (override_crc8 & 0xFF)
    c16 = crc16_rlac(payload) if override_crc16 is None else (override_crc16 & 0xFFFF)

    return hdr_bytes + bytes([c8]) + payload + struct.pack(">H", c16)
