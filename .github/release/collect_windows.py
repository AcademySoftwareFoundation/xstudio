"""Collect the CPack NSIS installer and portable zip under release names."""
from __future__ import annotations

import argparse
import shutil
import sys
import zipfile
from pathlib import Path

CRT_DLLS = ["vcruntime140.dll", "vcruntime140_1.dll", "msvcp140.dll"]


def _one(build_dir: Path, pattern: str) -> Path:
    found = sorted(build_dir.glob(pattern))
    if len(found) != 1:
        raise ValueError(f"expected exactly one match for {build_dir / pattern}, got {[str(p) for p in found]}")
    return found[0]


def collect(build_dir: Path, version: str, out_dir: Path) -> list[Path]:
    # Resolve both before copying anything so a failure leaves out_dir untouched.
    pairs = [
        (_one(build_dir, "xSTUDIO-*-win64.exe"), f"xSTUDIO-{version}-windows-x86_64-setup.exe"),
        (_one(build_dir, "xSTUDIO-*-win64-portable.zip"), f"xSTUDIO-{version}-windows-x86_64-portable.zip"),
    ]
    out_dir.mkdir(parents=True, exist_ok=True)
    return [Path(shutil.copy2(src, out_dir / name)) for src, name in pairs]


def check_portable_crt(zip_path: Path) -> list[str]:
    with zipfile.ZipFile(zip_path) as z:
        have = {n.lower() for n in z.namelist() if "/bin/" in n}
    return [d for d in CRT_DLLS if not any(h.endswith("/" + d) for h in have)]


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--build-dir", type=Path, required=True)
    ap.add_argument("--version", required=True)
    ap.add_argument("--out", type=Path, required=True)
    a = ap.parse_args(argv)
    try:
        outs = collect(a.build_dir, a.version, a.out)
    except ValueError as e:
        print(f"::error::{e}")
        return 1
    missing = check_portable_crt(outs[1])
    if missing:
        print(f"::warning::portable zip lacks CRT DLLs under bin/: {', '.join(missing)}")
    for p in outs:
        print(p)
    return 0


if __name__ == "__main__":
    sys.exit(main())
