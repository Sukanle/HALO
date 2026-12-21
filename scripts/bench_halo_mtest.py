#!/usr/bin/env python3
"""Run HALO's mtest Bench programs and summarize their median metrics.

Benchmarks are measured in the release profile by default so the numbers are
comparable with the existing optimized C ABI benchmark:

    python3 scripts/bench_halo_mtest.py

Extra arguments are passed through to the mtest case/path selector after the
default `bench` pattern, for example `--case bench.halo.capi`.
"""

from __future__ import annotations

import json
import os
import subprocess
import sys


def main() -> int:
    profile = os.environ.get("HALO_BENCH_PROFILE", "release")
    pattern = "bench"
    extra = sys.argv[1:]
    command = [
        "mcpp",
        "test",
        "-p",
        "core",
        "-p",
        "capi",
        "-p",
        "plugin",
        "--profile",
        profile,
        "--message-format",
        "json",
        pattern,
        *extra,
    ]
    completed = subprocess.run(command, text=True, encoding="utf-8", errors="replace", capture_output=True)
    if completed.stderr:
        sys.stderr.write(completed.stderr)

    rows: list[tuple[str, str, str, float, int]] = []
    for line in completed.stdout.splitlines():
        line = line.strip()
        if not line.startswith("{"):
            continue
        try:
            record = json.loads(line)
        except json.JSONDecodeError:
            continue
        # The top-level per-program record carries the completed cases.
        if not isinstance(record, dict) or "member" not in record or "cases" not in record:
            continue
        for case in record.get("cases") or []:
            for metric in case.get("metrics") or []:
                if metric.get("unit") != "s":
                    continue
                rows.append(
                    (
                        str(record.get("member", "")),
                        str(record.get("test", "")),
                        str(metric.get("name", "")),
                        float(metric.get("value", 0.0)) * 1e9,
                        len(metric.get("samples") or []),
                    )
                )

    if rows:
        print(f"{'member':<10} {'program':<18} {'metric':<42} {'median':>12} {'samples':>7}")
        for member, test, name, ns, samples in rows:
            print(f"{member:<10} {test:<18} {name:<42} {ns:>9.1f} ns {samples:>7}")

    if completed.returncode != 0:
        sys.stderr.write(completed.stdout[-4000:])
    return completed.returncode


if __name__ == "__main__":
    raise SystemExit(main())
