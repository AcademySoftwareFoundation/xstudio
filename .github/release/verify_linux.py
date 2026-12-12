#!/usr/bin/env python3
"""Release gate for the relocatable Linux tarball.

Runs ldd on every ELF file in the extracted bundle, with the launcher's LD_LIBRARY_PATH, and flags:
- every dependency ldd reports as "not found";
- every dependency that resolves on the build machine (/opt/qt, /src/, vcpkg_installed);
- every dependency outside the bundle and outside /lib64, /usr/lib64, /lib and /usr/lib;
- every "=>" line it cannot parse;
- a bundle without the Python stdlib (lib/python3.*/os.py), which ldd cannot see.

Run it in a plain rockylinux:9 container with LINUX_RUNTIME_PACKAGES installed: a "not found"
that persists there is a library missing from the bundle.

Every offense is written to the report in one pass. Exit codes: 0 clean (or --report-only),
1 offenses found, 2 no bundle found.
"""
from __future__ import annotations

import argparse
import os
import subprocess
import sys
from pathlib import Path
from typing import Iterator

# What the host must provide. The workflow installs exactly this list in the verify container and
# the README repeats it for artists. Add a package only after checking a stock desktop has it.
LINUX_RUNTIME_PACKAGES = [
    "python3", "mesa-libGL", "mesa-libEGL", "libglvnd-glx", "libxkbcommon", "libxkbcommon-x11",
    "fontconfig", "freetype", "alsa-lib", "pulseaudio-libs", "libX11", "libxcb", "xcb-util-wm",
    "xcb-util-image", "xcb-util-keysyms", "xcb-util-renderutil", "xcb-util-cursor",
    "libglvnd-opengl", "libatomic", "libwayland-cursor", "libwayland-egl",
]
SYSTEM_DIRS = ("/lib64", "/usr/lib64", "/lib", "/usr/lib")
HOST_MARKERS = ("/opt/qt/", "/src/", "vcpkg_installed")
_NON_DYNAMIC = ("not a dynamic executable", "statically linked")


def ld_library_path(bundle: Path) -> str:
    """The LD_LIBRARY_PATH linux-launcher.sh exports for a bundle rooted at `bundle`."""
    b = bundle.as_posix()
    return f"{b}/share/xstudio/lib:{b}/lib:{b}/qt/lib"


def parse_ldd(text: str) -> list[tuple[str, str | None]]:
    """(soname, resolved path) per dependency; the path is None for "not found". vdso is skipped."""
    deps: list[tuple[str, str | None]] = []
    for raw in text.splitlines():
        line = raw.strip()
        if " => " in line:
            name, _, rest = line.partition(" => ")
            rest = rest.strip()
            if rest == "not found":
                deps.append((name.strip(), None))
            elif not rest.startswith("(0x"):  # "(0x..)" alone is the old-glibc vdso form
                # anything not absolute is kept, so offenses() reports it rather than dropping it
                deps.append((name.strip(), rest.split(" (0x")[0].strip()))
        elif " not found" in line:  # "<elf>: /lib64/libc.so.6: version `GLIBC_2.38' not found (required by ...)"
            deps.append((line.split(" not found")[0], None))
        elif line.startswith("/"):  # the dynamic loader: "/lib64/ld-linux-x86-64.so.2 (0x...)"
            path = line.split(" (0x")[0].strip()
            deps.append((path, path))
    return deps


def _under(path: str, prefix: str) -> bool:
    prefix = prefix.rstrip("/")
    return path == prefix or path.startswith(prefix + "/")


def offenses(elf: str, deps: list[tuple[str, str | None]], bundle: Path) -> list[str]:
    errs = []
    root = bundle.as_posix()
    for name, path in deps:
        if path is None:
            errs.append(f"{elf}: {name} not found")
        elif not path.startswith("/"):
            errs.append(f"{elf}: unparsed ldd line for {name}: {path}")
        elif _under(path, root):  # checked first: the bundle itself may sit under /src/
            continue
        elif any(m in path for m in HOST_MARKERS):
            errs.append(f"{elf}: {name} resolves on the build machine: {path}")
        elif not any(_under(path, d) for d in SYSTEM_DIRS):
            errs.append(f"{elf}: {name} resolves outside the bundle and system dirs: {path}")
    return errs


def is_elf(path: Path) -> bool:
    try:
        with open(path, "rb") as f:
            return f.read(4) == b"\x7fELF"
    except OSError:
        return False


def iter_elf(bundle: Path) -> Iterator[Path]:
    for root, dirs, files in os.walk(bundle, followlinks=False):
        dirs.sort()
        for name in sorted(files):
            p = Path(root) / name
            if p.is_symlink() or not p.is_file():
                continue
            if is_elf(p):
                yield p


def _run(cmd: list[str], env: dict | None = None) -> subprocess.CompletedProcess:
    try:
        return subprocess.run(cmd, capture_output=True, text=True, errors="replace", env=env)
    except OSError as e:
        return subprocess.CompletedProcess(cmd, 127, "", f"{type(e).__name__}: {e}")


def scan(bundle: Path) -> tuple[int, list[str]]:
    env = dict(os.environ, LD_LIBRARY_PATH=ld_library_path(bundle))
    errs: list[str] = []
    count = 0
    for p in iter_elf(bundle):
        count += 1
        rel = p.relative_to(bundle).as_posix()
        res = _run(["ldd", str(p)], env=env)
        out = res.stdout + res.stderr
        if res.returncode != 0:
            if not any(s in out for s in _NON_DYNAMIC):  # object files, static binaries
                errs.append(f"{rel}: ldd failed: {out.strip()}")
            continue
        # symbol-version failures may land on stderr even when ldd exits 0
        errs.extend(offenses(rel, parse_ldd(res.stdout + "\n" + res.stderr), bundle))
    # ldd cannot see it, but the embedded interpreter dies without it (PYTHONHOME=<root>)
    if not any((bundle / "lib").glob("python3.*/os.py")):
        errs.append("lib/python3.*/os.py: Python stdlib missing from the bundle")
    return count, errs


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--bundle", required=True, type=Path)
    parser.add_argument("--report", required=True, type=Path)
    parser.add_argument("--report-only", action="store_true")
    args = parser.parse_args(argv)

    bundle = args.bundle
    if not bundle.is_dir():
        msg = f"No bundle found at {bundle}"
        args.report.write_text(msg + "\n", encoding="utf-8")
        print(f"::error::{msg}")
        return 2

    bundle = bundle.resolve()
    try:
        count, errs = scan(bundle)
    except Exception as e:  # keep the report: it is the point of a failed multi-hour run
        count, errs = 0, [f"verify crashed: {type(e).__name__}: {e}"]
    level = "warning" if args.report_only else "error"
    header = (f"Bundle: {bundle}\nELF files checked: {count}, offenses: {len(errs)}\n"
              f"Host packages assumed: {' '.join(LINUX_RUNTIME_PACKAGES)}\n")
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
