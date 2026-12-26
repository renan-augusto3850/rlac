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
Unified Pre-Release Validation Suite Orchestrator for the RLAC Codec.

Executes in sequence:
1. Edge Cases & Bit-Exact Roundtrip (+ C++ API Seek & TLV Metadata)
2. Failure Handling, Corruption Detection, Truncation, and I/O Resilience
3. Security Audit, Valid-CRC Structural Fuzzing, and Sanitizer Verification
4. Comparative Benchmark (RLAC vs FLAC, WavPack, ALAC, TTA)

Generates a consolidated executive report in `tests/reports/consolidated_summary.md`.
"""

from __future__ import annotations

import argparse
import sys
import time
from pathlib import Path
from typing import List

from benchmark_codecs import (
    BenchmarkRow,
    benchmark_single_codec_on_track,
    discover_codecs,
    format_size,
    prepare_benchmark_tracks,
    print_and_export_reports,
)
from common import (
    REPORTS_DIR,
    TMP_DIR,
    ensure_dirs,
    ensure_release_binaries,
    read_wav_raw_pcm,
)
from test_edge_cases import EdgeCaseRunner, EdgeTestResult
from test_edge_cases import print_summary as print_edge_summary
from test_failures import FailureSuiteRunner, FailureTestResult
from test_failures import print_summary as print_failure_summary
from test_security import SecurityAuditRunner, SecurityFinding
from test_security import print_summary as print_security_summary


def write_consolidated_markdown(
    edge_results: List[EdgeTestResult],
    failure_results: List[FailureTestResult],
    sec_findings: List[SecurityFinding],
    bench_rows: List[BenchmarkRow],
    total_elapsed_s: float,
) -> Path:
    edge_ok = sum(1 for r in edge_results if r.passed)
    fail_ok = sum(1 for r in failure_results if r.passed)
    sec_ok = sum(1 for f in sec_findings if f.passed)

    lines: List[str] = [
        "# RLAC Consolidated Validation Report",
        "",
        f"**Total suite execution time:** `{total_elapsed_s:.2f}s`",
        "",
        "## 1. Suite Overview",
        "",
        "| Suite | Passed | Total | Status |",
        "|---|---:|---:|:---:|",
        f"| **1. Edge Cases, Bit-Exact & C++ API** | {edge_ok} | {len(edge_results)} | {'PASS' if edge_ok == len(edge_results) else 'FAILURES DETECTED'} |",
        f"| **2. Failure Handling, Corruption & I/O Resilience** | {fail_ok} | {len(failure_results)} | {'PASS' if fail_ok == len(failure_results) else 'FAILURES DETECTED'} |",
        f"| **3. Security Audit & Structural Fuzzing** | {sec_ok} | {len(sec_findings)} | {'PASS' if sec_ok == len(sec_findings) else 'VULNERABILITIES DETECTED'} |",
    ]

    if bench_rows:
        rlac_bench = [r for r in bench_rows if r.family == "RLAC" and r.supported]
        rlac_exact = sum(1 for r in rlac_bench if r.bit_exact and not r.error_msg)
        lines.append(
            f"| **4. Comparative Benchmark (RLAC Integrity)** | {rlac_exact} | {len(rlac_bench)} | {'100% BIT-EXACT' if rlac_exact == len(rlac_bench) else 'ERROR'} |"
        )

    lines.append("")

    edge_fails = [r for r in edge_results if not r.passed]
    if edge_fails:
        lines.extend(["## 2. Edge Case Findings", ""])
        for r in edge_fails:
            lines.append(f"- **[FAIL] `{r.name}`** (*{r.category}*): {r.detail}")
        lines.append("")

    io_fails = [r for r in failure_results if not r.passed]
    if io_fails:
        lines.extend(["## 3. Failure Handling & Corruption Findings", ""])
        for r in io_fails:
            lines.append(f"- **[FAIL] `{r.name}`** [`{r.severity}`] (*{r.category}*): {r.detail}")
        lines.append("")

    sec_fails = [f for f in sec_findings if not f.passed]
    if sec_fails:
        lines.extend(["## 4. Security Audit Findings", ""])
        for f in sec_fails:
            lines.append(
                f"- **[VULNERABLE] `{f.name}`** [`{f.finding_type}` | {f.cwe}]: {f.detail}"
            )
        lines.append("")

    if bench_rows:
        lines.extend(
            [
                "## 5. Detailed Comparative Benchmark",
                "",
                "See complete per-track tables in `benchmark_report.md` (and raw data in `benchmark_results.csv` / `benchmark_results.json`).",
                "",
            ]
        )

    summary_path = REPORTS_DIR / "consolidated_summary.md"
    summary_path.write_text("\n".join(lines), encoding="utf-8")
    return summary_path


def main() -> int:
    parser = argparse.ArgumentParser(description="Execute the full RLAC validation and benchmark suite")
    parser.add_argument(
        "--skip-benchmark",
        action="store_true",
        help="Run functional, failure, and security suites only",
    )
    parser.add_argument(
        "--quick",
        action="store_true",
        help="Use fast benchmark settings and reduced fuzzing iterations",
    )
    parser.add_argument(
        "--input",
        "-i",
        action="append",
        default=[],
        help="Additional .wav file or directory of .wav files for benchmarking",
    )
    parser.add_argument(
        "--runs",
        type=int,
        default=2,
        help="Number of repeated runs per codec for median telemetry (default: 2)",
    )
    parser.add_argument(
        "--sanitizers-everywhere",
        action="store_true",
        help="Enable sanitizers in test_edge_cases and test_failures as well (enabled by default in test_security)",
    )
    args = parser.parse_args()

    ensure_dirs()
    t_all = time.perf_counter()

    # 1. Edge Cases
    edge_runner = EdgeCaseRunner(sanitized=args.sanitizers_everywhere)
    edge_res = edge_runner.run_all()
    rc_edge = print_edge_summary(edge_res)

    # 2. Failure Handling & Corruption
    fail_runner = FailureSuiteRunner(sanitized=args.sanitizers_everywhere)
    fail_res = fail_runner.run_all()
    rc_fail = print_failure_summary(fail_res)

    # 3. Security Audit & Fuzzing
    sec_runner = SecurityAuditRunner(
        use_sanitizers=True,
        fuzz_iters=20 if args.quick else 40,
    )
    sec_res = sec_runner.run_all()
    rc_sec = print_security_summary(sec_res, sanitized=True, mode_label=sec_runner.san_label)

    # 4. Comparative Benchmark
    bench_rows: List[BenchmarkRow] = []
    rc_bench = 0
    if not args.skip_benchmark:
        enc_bin, dec_bin = ensure_release_binaries()
        b_dir = TMP_DIR / "benchmark"
        b_dir.mkdir(parents=True, exist_ok=True)
        runs = 1 if args.quick else max(1, args.runs)
        codecs = discover_codecs(enc_bin, dec_bin, fast_suite=args.quick)
        tracks = prepare_benchmark_tracks(
            custom_inputs=args.input,
            include_synthetic=True,
            quick=args.quick,
            dec_bin=dec_bin,
            work_dir=b_dir,
        )
        for track in tracks:
            info, _ = read_wav_raw_pcm(track.path)
            wav_sz = track.path.stat().st_size
            print(f"  -> Benchmarking track: {track.name} ({format_size(wav_sz)})...")
            for codec in codecs:
                bench_rows.append(
                    benchmark_single_codec_on_track(track, info, wav_sz, codec, runs, b_dir)
                )
            if track.is_temporary:
                track.path.unlink(missing_ok=True)
        print_and_export_reports(bench_rows, runs=runs)
        if any(r.family == "RLAC" and (r.error_msg or not r.bit_exact) for r in bench_rows):
            rc_bench = 1

    elapsed = time.perf_counter() - t_all
    summary_md = write_consolidated_markdown(edge_res, fail_res, sec_res, bench_rows, elapsed)

    print("\n" + "=" * 88)
    print(" RLAC VALIDATION SUITE — FINAL EXECUTIVE SUMMARY")
    print("=" * 88)
    print(f"  1. Edge Cases & C++ API  : {sum(r.passed for r in edge_res)}/{len(edge_res)} passed")
    print(f"  2. Failures & Corruption : {sum(r.passed for r in fail_res)}/{len(fail_res)} passed")
    print(f"  3. Security & Fuzzing    : {sum(f.passed for f in sec_res)}/{len(sec_res)} safe")
    if not args.skip_benchmark:
        rlac_b = [r for r in bench_rows if r.family == "RLAC" and r.supported]
        print(
            f"  4. Codec Benchmark       : {sum(r.bit_exact for r in rlac_b)}/{len(rlac_b)} RLAC runs 100% bit-exact"
        )
    print(f"\n  Consolidated report saved to: {summary_md}")
    print(f"  Total elapsed time          : {elapsed:.2f}s")
    print("=" * 88)

    return 0 if (rc_edge == 0 and rc_fail == 0 and rc_sec == 0 and rc_bench == 0) else 1


if __name__ == "__main__":
    sys.exit(main())
