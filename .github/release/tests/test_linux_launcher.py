"""Runs linux-launcher.sh against a stub xstudio.bin, so it works on any OS with bash."""
import os
import shutil
import subprocess
from pathlib import Path

import pytest

from test_package_macos import _find_bash
from verify_linux import ld_library_path

LAUNCHER = Path(__file__).resolve().parents[1] / "linux-launcher.sh"
BASH = _find_bash()
pytestmark = pytest.mark.skipif(BASH is None, reason="no usable bash (Git Bash on Windows, bash elsewhere)")


def test_launcher_handles_spaces(tmp_path):
    bindir = tmp_path / "x studio" / "bin"
    bindir.mkdir(parents=True)
    launcher = bindir / "xstudio"
    shutil.copyfile(LAUNCHER, launcher)
    launcher.chmod(0o755)
    stub = bindir / "xstudio.bin"
    stub.write_bytes(b'#!/usr/bin/env bash\necho "$LD_LIBRARY_PATH|$XSTUDIO_ROOT|$1|$#|$PYTHONPATH"\n')
    stub.chmod(0o755)

    env = dict(os.environ, PYTHONPATH="/site/py", LD_LIBRARY_PATH="/host/lib")
    res = subprocess.run([BASH, launcher.as_posix(), "a b"], capture_output=True, text=True, env=env)
    assert res.returncode == 0, res.stderr
    ld, root, arg, argc, pypath = res.stdout.strip().split("|")
    assert "x studio" in ld
    assert root.endswith("x studio/share/xstudio")
    assert (arg, argc) == ("a b", "1")
    # the caller's PYTHONPATH follows the bundle's; the caller's LD_LIBRARY_PATH is dropped
    assert pypath == root[: -len("/share/xstudio")] + "/lib/python:/site/py"
    assert "/host/lib" not in ld
    # verify_linux runs ldd with the launcher's LD_LIBRARY_PATH; keep the two in step
    assert ld == ld_library_path(Path(root[: -len("/share/xstudio")]))
