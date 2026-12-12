"""Runs package-macos.sh with stub macOS tools, so it works on any OS with bash."""
import os
import shutil
import subprocess
from pathlib import Path

import pytest

SCRIPT = Path(__file__).resolve().parents[1] / "package-macos.sh"


def _find_bash():
    # On Windows, PATH bash can be WSL's System32\bash.exe, which cannot see these paths.
    git_bash = Path("C:/Program Files/Git/bin/bash.exe")
    if os.name == "nt" and git_bash.exists():
        return str(git_bash)
    found = shutil.which("bash")
    if found and "system32" in found.lower().replace("\\", "/"):
        return None
    return found


BASH = _find_bash()
pytestmark = pytest.mark.skipif(BASH is None, reason="no usable bash (Git Bash on Windows, bash elsewhere)")


def _stubs(tmp_path: Path, hdiutil_failures: int, verify_failures: int) -> Path:
    stub = tmp_path / "stubs"
    stub.mkdir()
    (tmp_path / "hdiutil-count").write_text("0")
    cs_log = (tmp_path / "codesign.log").as_posix()
    cs_count = (tmp_path / "codesign-verify-count").as_posix()
    (tmp_path / "codesign-verify-count").write_text("0")
    scripts = {
        "codesign": (
            f'echo "$*" >> "{cs_log}"; '
            'if [ "$1" = "--verify" ]; then '
            f'n=$(( $(cat "{cs_count}") + 1 )); echo "$n" > "{cs_count}"; '
            f'if [ "$n" -le {verify_failures} ]; then exit 1; fi; fi; exit 0'
        ),
        "ditto": 'mkdir -p "$2" && cp -R "$1"/. "$2"/',
        "ln": "exit 0",
        "hdiutil": (
            f'n=$(( $(cat "{(tmp_path / "hdiutil-count").as_posix()}") + 1 )); '
            f'echo "$n" > "{(tmp_path / "hdiutil-count").as_posix()}"; '
            f'if [ "$n" -le {hdiutil_failures} ]; then echo "hdiutil: create failed - Resource busy" >&2; exit 1; fi; '
            'echo "created: fake"; for last; do :; done; touch "$last"'
        ),
    }
    for name, body in scripts.items():
        p = stub / name
        p.write_bytes(("#!/usr/bin/env bash\n" + body + "\n").encode())
        p.chmod(0o755)
    return stub


def _run(tmp_path: Path, failures: int = 0, verify_failures: int = 0):
    app = tmp_path / "xSTUDIO.app"
    (app / "Contents").mkdir(parents=True)
    stub = _stubs(tmp_path, failures, verify_failures)
    env = dict(os.environ, PATH=f"{stub}{os.pathsep}{os.environ['PATH']}", HDIUTIL_RETRY_DELAY="0",
               MSYS="winsymlinks:lnk")  # Git Bash keeps /usr/bin ahead of PATH, so the ln stub is bypassed; .lnk needs no privilege
    res = subprocess.run([BASH, SCRIPT.as_posix(), app.as_posix(), "v1", "arm64", (tmp_path / "out").as_posix()],
                         capture_output=True, text=True, env=env)
    return res, int((tmp_path / "hdiutil-count").read_text())


def _codesign_calls(tmp_path: Path):
    return (tmp_path / "codesign.log").read_text().splitlines()


def test_hdiutil_busy_is_retried(tmp_path):
    res, calls = _run(tmp_path, failures=2)
    assert res.returncode == 0, res.stderr
    assert calls == 3
    assert (tmp_path / "out/xSTUDIO-v1-macos-arm64.dmg").exists()
    assert res.stdout.strip() == (tmp_path / "out").as_posix() + "/xSTUDIO-v1-macos-arm64.dmg"


def test_hdiutil_gives_up_after_five_attempts(tmp_path):
    res, calls = _run(tmp_path, failures=99)
    assert res.returncode != 0
    assert calls == 5


def test_no_resign_when_verify_passes(tmp_path):
    res, _ = _run(tmp_path)
    assert res.returncode == 0, res.stderr
    assert not any("--force" in c for c in _codesign_calls(tmp_path))


def test_resign_only_when_verify_fails(tmp_path):
    res, _ = _run(tmp_path, verify_failures=1)
    assert res.returncode == 0, res.stderr
    calls = _codesign_calls(tmp_path)
    assert sum("--force" in c for c in calls) == 1
    assert sum(c.startswith("--verify") for c in calls) == 2


def test_fails_when_second_verify_fails(tmp_path):
    res, calls = _run(tmp_path, verify_failures=2)
    assert res.returncode != 0
    assert calls == 0
