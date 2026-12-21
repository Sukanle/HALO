#!/usr/bin/env python3
"""Check HALO stable C ABI exports and standalone dlopen.

Rules:
* every dynamically defined symbol of libhalo-capi must start with ``halo_``;
* every ``HALO_CAPI_API`` declaration in SKL/HALO/CABI/Halo.h is exported;
* ``packages/capi/abi/exports.txt`` lists exactly the symbols declared in the
  public header (mcpp uses that file for Unix export maps);
* exporting a symbol not declared in the public header fails the check;
* the shared library can be loaded standalone with RTLD_NOW and answers the
  version/domain probes.

Usage:
    python3 scripts/check_abi_surfaces.py [--lib <path-to-libhalo-capi.so>]
"""

from __future__ import annotations

import argparse
import ctypes
import os
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
HEADER = ROOT / "packages" / "capi" / "include" / "SKL" / "HALO" / "CABI" / "Halo.h"
EXPORTS = ROOT / "packages" / "capi" / "abi" / "exports.txt"

DECL_RE = re.compile(r"HALO_CAPI_API\s+[\w\s\*]*?\b(halo_[A-Za-z0-9_]+)\s*\(")
SYMBOL_PREFIX = "halo_"
EXPECTED_ABI_VERSION = 1
EXPECTED_DOMAIN = 0x1004000000000001


def find_library(explicit: str | None) -> Path:
    if explicit:
        path = Path(explicit)
        if not path.is_file():
            raise SystemExit(f"library not found: {path}")
        return path

    candidates = [p for p in (ROOT / "target").rglob("libhalo-capi.so") if p.is_file()]
    if not candidates:
        raise SystemExit("libhalo-capi.so not found under target/; run `mcpp build` first")
    candidates.sort(key=lambda p: p.stat().st_mtime, reverse=True)
    return candidates[0]


def declared_symbols() -> set[str]:
    if not HEADER.is_file():
        raise SystemExit(f"missing public header: {HEADER}")
    text = HEADER.read_text(encoding="utf-8")
    return set(DECL_RE.findall(text))


def listed_export_symbols() -> set[str]:
    if not EXPORTS.is_file():
        raise SystemExit(f"missing C ABI exports file: {EXPORTS}")
    names: list[str] = []
    for raw in EXPORTS.read_text(encoding="utf-8").splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        names.append(line)
    duplicates = sorted({name for name in names if names.count(name) > 1})
    if duplicates:
        raise SystemExit(f"duplicate symbols in {EXPORTS}: {duplicates}")
    return set(names)


def exported_symbols(library: Path) -> set[str]:
    result = subprocess.run(
        ["nm", "-D", "--defined-only", "--format=posix", str(library)],
        check=True,
        capture_output=True,
        text=True,
    )
    symbols: set[str] = set()
    for line in result.stdout.splitlines():
        line = line.strip()
        if not line:
            continue
        name = line.split()[0]
        symbols.add(name)
    return symbols


def check_library(library: Path) -> None:
    declared = declared_symbols()
    listed = listed_export_symbols()
    if listed != declared:
        missing = sorted(declared - listed)
        extra = sorted(listed - declared)
        raise SystemExit(f"{EXPORTS} does not match Halo.h (missing={missing}, extra={extra})")
    exported = exported_symbols(library)

    bad = sorted(symbol for symbol in exported if not symbol.startswith(SYMBOL_PREFIX))
    if bad:
        raise SystemExit(f"non-halo symbols exported from {library}: {bad}")

    missing = sorted(declared - exported)
    if missing:
        raise SystemExit(f"declared HALO ABI symbols are not exported: {missing}")

    extra = sorted(exported - declared)
    if extra:
        raise SystemExit(f"exported symbols are not declared in Halo.h: {extra}")

    mode = getattr(os, "RTLD_NOW", 2)
    library_handle = ctypes.CDLL(str(library), mode=mode)
    version = library_handle.halo_abi_version
    version.restype = ctypes.c_uint32
    domain = library_handle.halo_error_domain
    domain.restype = ctypes.c_uint64

    actual_version = int(version())
    actual_domain = int(domain())
    if actual_version != EXPECTED_ABI_VERSION:
        raise SystemExit(f"unexpected HALO C ABI version: {actual_version}")
    if actual_domain != EXPECTED_DOMAIN:
        raise SystemExit(f"unexpected HALO error domain: 0x{actual_domain:x}")

    print(f"ok: {library}")
    print(f"ok: {len(exported)} halo_* symbols, declared surface matches abi/exports.txt")
    print(f"ok: standalone dlopen, abi_version={actual_version}, error_domain=0x{actual_domain:x}")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--lib", help="path to libhalo-capi.so")
    args = parser.parse_args()
    check_library(find_library(args.lib))
    return 0


if __name__ == "__main__":
    sys.exit(main())
