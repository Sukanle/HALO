#!/usr/bin/env python3
"""Build and run the HALO C ABI benchmark against the latest libhalo-capi.so."""

from __future__ import annotations

import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SOURCE = ROOT / "benchmarks" / "halo_abi_bench.c"
OUT = Path("/tmp/opencode/halo_abi_bench")


def latest_library() -> Path:
    candidates = [p for p in (ROOT / "target").rglob("libhalo-capi.so") if p.is_file()]
    if not candidates:
        raise SystemExit("libhalo-capi.so not found; run `mcpp build` first")
    candidates.sort(key=lambda p: p.stat().st_mtime, reverse=True)
    return candidates[0]


def main() -> int:
    compiler = shutil.which("gcc") or shutil.which("cc")
    if compiler is None:
        raise SystemExit("no C compiler found")
    library = latest_library()
    directory = library.parent
    OUT.parent.mkdir(parents=True, exist_ok=True)
    command = [
        compiler,
        "-std=c23",
        "-O2",
        "-I",
        str(ROOT / "packages" / "capi" / "include"),
        str(SOURCE),
        "-L",
        str(directory),
        "-lhalo-capi",
        "-Wl,-rpath," + str(directory),
        "-o",
        str(OUT),
    ]
    subprocess.run(command, check=True)
    result = subprocess.run([str(OUT), *sys.argv[1:]], check=True)
    return result.returncode


if __name__ == "__main__":
    sys.exit(main())
