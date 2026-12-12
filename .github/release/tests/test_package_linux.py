"""Runs package-linux.sh against fake Qt/vcpkg trees and a stub cmake, so it works on any OS with bash."""
import os
import subprocess
import tarfile
from pathlib import Path

import pytest

from test_package_macos import _find_bash

RELEASE = Path(__file__).resolve().parents[1]
BASH = _find_bash()
pytestmark = pytest.mark.skipif(BASH is None, reason="no usable bash (Git Bash on Windows, bash elsewhere)")


def _touch(p: Path, data: bytes = b"x") -> None:
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_bytes(data)


def _run(tmp_path: Path, with_stdlib: bool):
    src = tmp_path / "src"
    (src / "build").mkdir(parents=True)
    qt = tmp_path / "qt" / "6.8.3" / "gcc_64"
    _touch(qt / "lib" / "libQt6Core.so.6")
    _touch(qt / "qml" / "QtQuick" / "qmldir")
    for kind in ["platforms", "xcbglintegrations", "imageformats", "iconengines",
                 "platforminputcontexts", "tls", "sqldrivers"]:
        _touch(qt / "plugins" / kind / f"lib{kind}.so")
    deps = src / "vcpkg_installed" / "x64-xstudio-linux-rocky9" / "lib"
    _touch(deps / "libpython3.13.so.1.0")
    _touch(deps / "libfoo.a")
    if with_stdlib:
        _touch(deps / "python3.13" / "os.py")

    stub = tmp_path / "stubs"
    _touch(stub / "cmake", b'#!/usr/bin/env bash\n'
           b'echo "cmake $*"; mkdir -p "$4/bin" "$4/lib/python/xstudio"; '
           b'echo upstream > "$4/bin/xstudio"; echo elf > "$4/bin/xstudio.bin"; '
           b'echo dneg > "$4/bin/xstudio_desktop_integration"\n')
    (stub / "cmake").chmod(0o755)

    env = dict(os.environ, PATH=f"{stub}{os.pathsep}{os.environ['PATH']}", XSTUDIO_SRC=src.as_posix(),
               QT_ROOT=(tmp_path / "qt").as_posix(), QT_VERSION="6.8.3")
    out = tmp_path / "out dir"
    res = subprocess.run([BASH, (RELEASE / "package-linux.sh").as_posix(), "v1.0.0-1", out.as_posix()],
                         capture_output=True, text=True, env=env)
    return res, out / "xSTUDIO-v1.0.0-1-linux-x86_64-rocky9.tar.gz"


def test_package_layout(tmp_path):
    res, tarball = _run(tmp_path, with_stdlib=True)
    assert res.returncode == 0, res.stderr
    assert res.stdout.strip().endswith("out dir/xSTUDIO-v1.0.0-1-linux-x86_64-rocky9.tar.gz")
    assert "cmake --install" in res.stderr
    with tarfile.open(tarball) as t:
        names = set(t.getnames())
        launcher = t.extractfile("xSTUDIO-v1.0.0-1/bin/xstudio").read()
    r = "xSTUDIO-v1.0.0-1/"
    for want in ["bin/xstudio.bin", "lib/python/xstudio", "qt/lib/libQt6Core.so.6", "qt/qml/QtQuick/qmldir",
                 "qt/plugins/platforms/libplatforms.so", "qt/plugins/tls/libtls.so",
                 "lib/libpython3.13.so.1.0", "lib/python3.13/os.py"]:
        assert r + want in names
    assert r + "qt/plugins/sqldrivers" not in names
    assert r + "lib/libfoo.a" not in names
    assert r + "bin/xstudio_desktop_integration" not in names
    assert launcher == (RELEASE / "linux-launcher.sh").read_bytes()


def test_missing_stdlib_warns_but_packages(tmp_path):
    res, tarball = _run(tmp_path, with_stdlib=False)
    assert res.returncode == 0, res.stderr
    assert "::warning::no Python stdlib" in res.stderr
    assert tarball.exists()
