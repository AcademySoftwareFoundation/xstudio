#!/usr/bin/env python3
"""Release metadata for the release-builds workflow.

`version` computes the package version from the git ref and the tagged CMakeLists.txt.
`notes` renders the GitHub Release body.
"""
from __future__ import annotations

import argparse
import os
import re
import sys
from pathlib import Path

TAG_RE = re.compile(r"v(\d+\.\d+\.\d+)(?:-[0-9A-Za-z][0-9A-Za-z.]*)?")
_VERSION_RE = re.compile(r'set\(\s*XSTUDIO_GLOBAL_VERSION\s+"(\d+\.\d+\.\d+)"', re.IGNORECASE)


def xstudio_version(cmakelists_text: str) -> str:
    m = _VERSION_RE.search(cmakelists_text)
    if not m:
        raise ValueError("XSTUDIO_GLOBAL_VERSION not found in CMakeLists.txt")
    return m.group(1)


def compute_version(ref_type: str, ref_name: str, sha: str, upstream: str) -> str:
    if ref_type != "tag":
        return f"{upstream}-dev-{sha[:7]}"
    m = TAG_RE.fullmatch(ref_name)
    if not m:
        raise ValueError(
            f"Tag '{ref_name}' does not match v<X.Y.Z>[-<suffix>] (e.g. v{upstream} or v{upstream}-rc1)"
        )
    if m.group(1) != upstream:
        raise ValueError(
            f"Tag version {m.group(1)} does not match the tagged CMakeLists.txt version {upstream}"
        )
    return ref_name


def render_notes(version: str, upstream: str, sha: str, qt_version: str) -> str:
    return f"""# xSTUDIO {version}

## Build

- xSTUDIO version: {upstream}
- Commit: `{sha}`
- Qt {qt_version}
- macOS builds (Intel and Apple Silicon) are ad-hoc signed, not notarized

## Installing

**macOS:** open the `.dmg` and drag xSTUDIO to Applications. The app is ad-hoc signed, so the
first launch needs right-click › Open (then Open again). Alternatively run:

    xattr -dr com.apple.quarantine /Applications/xSTUDIO.app

**Windows:** run the setup exe, or unzip the portable zip anywhere. If SmartScreen warns, click
More info › Run anyway.

**Linux:** built on Rocky Linux 9 and needs glibc 2.34+ (Rocky/RHEL 9, Ubuntu 22.04+). Run:

    tar xzf xSTUDIO-{version}-linux-x86_64-rocky9.tar.gz
    ./xSTUDIO-{version}/bin/xstudio

Verify downloads against `SHA256SUMS.txt`.
"""


def _write_outputs(pairs: dict[str, str]) -> None:
    for k, v in pairs.items():
        print(f"{k}={v}")
    out = os.environ.get("GITHUB_OUTPUT")
    if out:
        with open(out, "a", encoding="utf-8") as f:
            for k, v in pairs.items():
                f.write(f"{k}={v}\n")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="cmd", required=True)

    pv = sub.add_parser("version")
    pv.add_argument("--ref-type", required=True)
    pv.add_argument("--ref-name", required=True)
    pv.add_argument("--sha", required=True)
    pv.add_argument("--cmakelists", required=True, type=Path)

    pn = sub.add_parser("notes")
    pn.add_argument("--version", required=True)
    pn.add_argument("--upstream-version", required=True)
    pn.add_argument("--sha", required=True)
    pn.add_argument("--qt-version", required=True)
    pn.add_argument("--out", required=True, type=Path)

    args = parser.parse_args(argv)
    try:
        if args.cmd == "version":
            upstream = xstudio_version(args.cmakelists.read_text(encoding="utf-8"))
            version = compute_version(args.ref_type, args.ref_name, args.sha, upstream)
            _write_outputs({"version": version, "upstream_version": upstream})
        else:
            notes = render_notes(args.version, args.upstream_version, args.sha, args.qt_version)
            args.out.write_text(notes, encoding="utf-8")
    except ValueError as e:
        print(f"::error::{e}")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
