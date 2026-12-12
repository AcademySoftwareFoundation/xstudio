#!/usr/bin/env python3
"""Release gate for the macOS app bundle.

Checks every Mach-O file in the app:
- the minimum macOS it declares (LC_BUILD_VERSION minos / LC_VERSION_MIN_MACOSX) is <= --max-minos
  (optional; without it the highest minos is only reported);
- every linked library is @rpath/@loader_path/@executable_path-relative or a system library;
- no LC_RPATH points at Homebrew, /usr/local, a home directory or the build workspace;
- it contains the target architecture.

Every offense is written to the report in one pass. Exit codes: 0 clean (or --report-only),
1 offenses found, 2 no app bundle found.
"""
from __future__ import annotations

import argparse
import os
import re
import struct
import subprocess
import sys
from dataclasses import dataclass, field
from pathlib import Path
from typing import Iterator

ALLOWED_DYLIB_PREFIXES = ("@rpath/", "@loader_path/", "@executable_path/", "/usr/lib/", "/System/")
_LOAD_CMDS = ("LC_LOAD_DYLIB", "LC_LOAD_WEAK_DYLIB", "LC_REEXPORT_DYLIB", "LC_LOAD_UPWARD_DYLIB")
_MACHO_MAGICS = {
    bytes.fromhex("feedface"), bytes.fromhex("feedfacf"),
    bytes.fromhex("cefaedfe"), bytes.fromhex("cffaedfe"),
}
_FAT_MAGIC = bytes.fromhex("cafebabe")
_FAT64_MAGIC = bytes.fromhex("cafebabf")


@dataclass
class MachOInfo:
    minos: list[str] = field(default_factory=list)
    dylibs: list[str] = field(default_factory=list)
    rpaths: list[str] = field(default_factory=list)


def _field(line: str, key: str) -> str | None:
    parts = line.split(None, 1)
    if len(parts) == 2 and parts[0] == key:
        return parts[1].strip()
    return None


def _strip_offset(value: str) -> str:
    return re.sub(r"\s+\(offset \d+\)$", "", value)


def parse_otool_l(text: str) -> MachOInfo:
    info = MachOInfo()
    cmd = None
    for raw in text.splitlines():
        line = raw.strip()
        if line.startswith("Load command") or raw.endswith(":") and not raw.startswith(" "):
            cmd = None
            continue
        value = _field(line, "cmd")
        if value is not None:
            cmd = value
            continue
        if cmd == "LC_BUILD_VERSION":
            v = _field(line, "minos")
            if v is not None:
                info.minos.append(v)
        elif cmd == "LC_VERSION_MIN_MACOSX":
            v = _field(line, "version")
            if v is not None:
                info.minos.append(v)
        elif cmd in _LOAD_CMDS:
            v = _field(line, "name")
            if v is not None:
                info.dylibs.append(_strip_offset(v))
        elif cmd == "LC_RPATH":
            v = _field(line, "path")
            if v is not None:
                info.rpaths.append(_strip_offset(v))
    return info


def version_tuple(v: str) -> tuple[int, ...]:
    parts = [int(p) for p in v.strip().split(".")]
    while len(parts) < 2:
        parts.append(0)
    return tuple(parts)


def check_info(rel: str, info: MachOInfo, max_minos: str | None, forbidden: list[str]) -> list[str]:
    errs = []
    if not info.minos:
        errs.append(f"{rel}: no minimum macOS version load command found")
    for v in info.minos:
        if max_minos and version_tuple(v) > version_tuple(max_minos):
            errs.append(f"{rel}: requires macOS {v} (max allowed {max_minos})")
    for d in info.dylibs:
        if not d.startswith(ALLOWED_DYLIB_PREFIXES):
            errs.append(f"{rel}: links non-relocatable library {d}")
    for r in info.rpaths:
        if any(r.startswith(f) for f in forbidden if f):
            errs.append(f"{rel}: rpath points at build machine path {r}")
    return errs


def is_macho(path: Path) -> bool:
    try:
        with open(path, "rb") as f:
            head = f.read(8)
    except OSError:
        return False
    if len(head) < 4:
        return False
    if head[:4] in _MACHO_MAGICS or head[:4] == _FAT64_MAGIC:
        return True
    if head[:4] == _FAT_MAGIC and len(head) == 8:
        # Java class files share this magic; their next word (version) is >= 45.
        return struct.unpack(">I", head[4:8])[0] < 45
    return False


def iter_macho(app: Path) -> Iterator[Path]:
    for root, dirs, files in os.walk(app, followlinks=False):
        dirs.sort()
        for name in sorted(files):
            p = Path(root) / name
            if p.is_symlink() or not p.is_file():
                continue
            if is_macho(p):
                yield p


def archs_ok(lipo_archs_output: str, arch: str) -> bool:
    return arch in lipo_archs_output.split()


def _run(cmd: list[str], env: dict | None = None) -> subprocess.CompletedProcess:
    try:
        return subprocess.run(cmd, capture_output=True, text=True, errors="replace", env=env)
    except OSError as e:
        return subprocess.CompletedProcess(cmd, 127, "", f"{type(e).__name__}: {e}")


def scan(app: Path, arch: str, max_minos: str | None, forbidden: list[str]) -> tuple[int, str, list[str]]:
    errs: list[str] = []
    count = 0
    highest: tuple[int, ...] = ()
    highest_s = "none"
    for p in iter_macho(app):
        count += 1
        rel = str(p.relative_to(app.parent))
        otool = _run(["otool", "-arch", "all", "-l", str(p)])
        if otool.returncode != 0:
            errs.append(f"{rel}: otool failed: {otool.stderr.strip()}")
            continue
        info = parse_otool_l(otool.stdout)
        for v in info.minos:
            if version_tuple(v) > highest:
                highest, highest_s = version_tuple(v), v
        errs.extend(check_info(rel, info, max_minos, forbidden))
        lipo = _run(["lipo", "-archs", str(p)])
        if lipo.returncode == 0 and not archs_ok(lipo.stdout, arch):
            errs.append(f"{rel}: missing architecture {arch} (has: {lipo.stdout.strip()})")
    return count, highest_s, errs


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--app", required=True, type=Path)
    parser.add_argument("--arch", required=True, choices=["arm64", "x86_64"])
    parser.add_argument("--max-minos", default=None)
    parser.add_argument("--report", required=True, type=Path)
    parser.add_argument("--report-only", action="store_true")
    args = parser.parse_args(argv)

    app = args.app
    if not app.is_dir():
        msg = f"No app bundle found at {app}"
        args.report.write_text(msg + "\n", encoding="utf-8")
        print(f"::error::{msg}")
        return 2

    forbidden = ["/opt/homebrew", "/usr/local", "/Users/", os.environ.get("GITHUB_WORKSPACE", "")]
    highest = "unknown"
    try:
        count, highest, errs = scan(app, args.arch, args.max_minos, forbidden)
    except Exception as e:  # keep the report: it is the point of a failed multi-hour run
        count, errs = 0, [f"verify crashed: {type(e).__name__}: {e}"]
    level = "warning" if args.report_only else "error"
    header = (f"App: {app}\nMach-O files checked: {count}, offenses: {len(errs)}\n"
              f"max minos: {highest}\n")
    args.report.write_text(header + "".join(e + "\n" for e in errs), encoding="utf-8")
    print(header, end="")
    for e in errs:
        print(f"::{level}::{e.splitlines()[0]}")
    crashed = any(e.startswith("verify crashed") for e in errs)
    if errs and (crashed or not args.report_only):
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
