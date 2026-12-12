import re
import sys
from pathlib import Path

import yaml

ROOT = Path(__file__).resolve().parents[3]
WF_PATH = ROOT / ".github/workflows/release-builds.yml"
WF = yaml.safe_load(WF_PATH.read_text(encoding="utf-8"))
ON = WF.get("on", WF.get(True))
BUILD_JOBS = ("windows", "macos", "linux")


def _steps(job):
    return WF["jobs"][job]["steps"]


def _step_running(job, needle):
    return next(s for s in _steps(job) if needle in s.get("run", ""))


def test_triggers():
    # v* (not a strict pattern) so a malformed tag like v1.4 reaches prepare and fails loudly.
    assert ON["push"] == {"tags": ["v*"]}
    assert "workflow_dispatch" in ON and ON["workflow_dispatch"] is None
    assert WF["concurrency"] == {"group": "release-builds-${{ github.ref }}", "cancel-in-progress": False}


def test_least_privilege():
    assert WF["permissions"] == {"contents": "read"}
    for job in BUILD_JOBS:
        assert WF["jobs"][job]["permissions"] == {"contents": "read", "packages": "write"}, job
    assert WF["jobs"]["publish"]["permissions"] == {"contents": "write"}
    for name, job in WF["jobs"].items():
        if name not in (*BUILD_JOBS, "publish"):
            assert "permissions" not in job, name


def test_publish_overwrites_and_is_tag_only():
    p = WF["jobs"]["publish"]
    assert p["if"] == "github.event_name == 'push' && startsWith(github.ref, 'refs/tags/v')"
    assert set(p["needs"]) == {"prepare", "windows", "macos", "linux"}
    dl = next(s for s in p["steps"] if s.get("uses", "").startswith("actions/download-artifact@"))
    assert dl["with"]["pattern"] == "pkg-*" and dl["with"]["merge-multiple"] is True
    assert "sha256sum -- * > SHA256SUMS.txt" in next(s for s in p["steps"] if "sha256sum" in s.get("run", ""))["run"]
    notes = next(s for s in p["steps"] if "release_meta.py notes" in s.get("run", ""))
    assert "--qt-version" in notes["run"]
    rel = next(s for s in p["steps"] if s.get("uses", "").startswith("softprops/action-gh-release@"))
    assert rel["with"]["overwrite_files"] is True
    assert rel["with"]["fail_on_unmatched_files"] is True
    assert rel["with"]["draft"] is True and rel["with"]["prerelease"] is False
    assert rel["with"]["tag_name"] == "${{ github.ref_name }}"


def test_all_actions_pinned():
    for j in WF["jobs"].values():
        for s in j.get("steps", []):
            u = s.get("uses", "")
            if u and not u.startswith("./"):
                assert re.fullmatch(r"[\w.-]+/[\w.-]+(/[\w.-]+)*@[0-9a-f]{40}", u), u


def test_runners_and_timeouts():
    assert WF["jobs"]["windows"]["runs-on"] == "windows-2022"
    assert WF["jobs"]["linux"]["runs-on"] == "ubuntu-latest"
    assert WF["jobs"]["macos"]["runs-on"] == "${{ matrix.os }}"
    assert {i["os"] for i in WF["jobs"]["macos"]["strategy"]["matrix"]["include"]} == {"macos-15", "macos-15-intel"}
    assert all(WF["jobs"][j]["timeout-minutes"] == 360 for j in BUILD_JOBS)
    assert WF["jobs"]["prepare"]["timeout-minutes"] == 15


def test_macos_matrix_triplets():
    strategy = WF["jobs"]["macos"]["strategy"]
    assert strategy["fail-fast"] is False
    assert {(i["os"], i["arch"], i["triplet"], i["preset"]) for i in strategy["matrix"]["include"]} == {
        ("macos-15", "arm64", "arm-osx", "MacOSNinjaRelease"),
        ("macos-15-intel", "x86_64", "x64-osx", "MacOSIntelNinjaRelease"),
    }
    for script in ("ci/macos/scripts/build-deps.sh", "ci/macos/scripts/build-xstudio.sh"):
        env = _step_running("macos", script)["env"]
        assert env["VCPKG_TARGET_TRIPLET"] == "${{ matrix.triplet }}", script
        assert env["CMAKE_PRESET"] == "${{ matrix.preset }}", script
    qt = next(s for s in _steps("macos") if s.get("uses", "").startswith("actions/cache@"))
    assert qt["with"]["key"] == "qt-${{ steps.pins.outputs.qt_version }}-mac-clang64-imageformats-pdf-${{ matrix.arch }}"


def test_no_sccache_cache_steps():
    for job in BUILD_JOBS:
        for s in _steps(job):
            if s.get("uses", "").startswith("actions/cache"):
                assert "sccache" not in str(s.get("with", {})), (job, s.get("name"))


def test_no_step_timeouts():
    envs = [WF.get("env", {})]
    for job in BUILD_JOBS:
        envs.append(WF["jobs"][job].get("env", {}))
        for s in _steps(job):
            assert "timeout-minutes" not in s, (job, s.get("name"))
            envs.append(s.get("env", {}))
    assert not [k for e in envs for k in e if re.fullmatch(r"TIMEOUT_\w*_MINUTES", k)]


def test_no_patch_steps():
    for job in BUILD_JOBS:
        assert not [s for s in _steps(job) if "apply_patches" in s.get("run", "")], job


def test_upload_names():
    want = {"windows": "pkg-windows-x86_64", "macos": "pkg-macos-${{ matrix.arch }}", "linux": "pkg-linux-x86_64"}
    for job, name in want.items():
        up = [s for s in _steps(job) if s.get("uses", "").startswith("actions/upload-artifact@")
              and s["with"]["name"].startswith("pkg-")]
        assert len(up) == 1 and up[0]["with"]["name"] == name, job
        assert up[0]["with"]["if-no-files-found"] == "error", job
    linux_pkg = next(s for s in _steps("linux") if s.get("with", {}).get("name") == "pkg-linux-x86_64")
    # package-linux.sh leaves the staged folder beside the tarball; ship only the tarball.
    assert linux_pkg["with"]["path"] == "dist/*.tar.gz"


def test_build_env_matches_upstream():
    env = WF["env"]
    assert env["BUILD_TESTING"] == "OFF" and env["JOBS"] == "4"
    assert env["FEED_URL"] == "https://nuget.pkg.github.com/${{ github.repository_owner }}/index.json"
    assert env["VCPKG_BINARY_SOURCES"] == \
        "clear;nuget,https://nuget.pkg.github.com/${{ github.repository_owner }}/index.json,readwrite"


def test_prepare_lints_tests_and_emits_versions():
    steps = _steps("prepare")
    setup = next(i for i, s in enumerate(steps) if s.get("uses", "").startswith("actions/setup-python@"))
    pip = next(i for i, s in enumerate(steps) if "pip install -r .github/release/requirements-test.txt" in s.get("run", ""))
    assert setup < pip  # ubuntu-latest's system Python is externally managed (PEP 668)
    runs = "\n".join(s.get("run", "") for s in steps)
    for cmd in ("pytest .github/release/tests", "actionlint .github/workflows/release-builds.yml",
                "shellcheck .github/release/*.sh", "release_meta.py version", "ci/windows/versions.env"):
        assert cmd in runs, cmd
    assert set(WF["jobs"]["prepare"]["outputs"]) == {"version", "upstream_version", "qt_version"}


def test_windows_order_and_packaging():
    steps = _steps("windows")
    uses = [s.get("uses", "") for s in steps]
    runs = [s.get("run", "") for s in steps]
    boot = uses.index("./.github/actions/bootstrap-vcpkg")
    nuget = uses.index("./.github/actions/setup-nuget-credentials")
    msvc = next(i for i, u in enumerate(uses) if u.startswith("ilammy/msvc-dev-cmd@"))
    deps = next(i for i, r in enumerate(runs) if "build-deps.ps1" in r)
    build = next(i for i, r in enumerate(runs) if "build-xstudio.ps1" in r)
    nsis = next(i for i, r in enumerate(runs) if "makensis" in r)
    package = next(i for i, r in enumerate(runs) if "--target package" in r)
    portable = next(i for i, r in enumerate(runs) if "--target portable" in r)
    collect = next(i for i, r in enumerate(runs) if "collect_windows.py" in r)
    assert boot < nuget < msvc < deps < build < nsis < package < portable < collect
    # msvc-dev-cmd overwrites VCPKG_ROOT with the VS-bundled copy.
    for i in (deps, build, package, portable):
        assert steps[i]["env"]["VCPKG_ROOT"] == "${{ github.workspace }}/../vcpkg", runs[i]


def test_verify_steps_are_enforcing_and_keep_reports():
    mac = next(s for s in _steps("macos") if "verify_macos.py" in s.get("run", ""))
    assert "continue-on-error" not in mac and "if" not in mac and "--report-only" not in mac["run"]
    lin = _step_running("linux", "verify_linux.py")
    assert "continue-on-error" not in lin and "--report-only" not in lin["run"]
    assert "rockylinux/rockylinux:9" in lin["run"] and "verify_linux.LINUX_RUNTIME_PACKAGES" in lin["run"]
    for job, name in (("macos", "verify-macos-${{ matrix.arch }}"), ("linux", "verify-linux-x86_64")):
        up = next(s for s in _steps(job) if s.get("with", {}).get("name") == name)
        assert up["if"] == "always()", job


def test_linux_package_returns_dist_to_runner_user():
    pkg = _step_running("linux", "package-linux.sh")
    assert "chown" in pkg["run"] and "HOST_UID" in pkg["run"]
    steps = _steps("linux")
    upload = next(i for i, s in enumerate(steps) if s.get("with", {}).get("name") == "pkg-linux-x86_64")
    # The tarball is uploaded before the verify container runs, so a dnf failure can't lose it.
    assert steps.index(pkg) < upload < steps.index(_step_running("linux", "verify_linux.py"))


def test_linux_verify_survives_runtime_package_install_failure():
    script = _step_running("linux", "verify_linux.py")["run"]
    line = next(l for l in script.splitlines() if "dnf install -y --setopt=strict=0 $pkgs" in l)
    assert "||" in line
    # python3 stays fatal: verify cannot run without it.
    assert "dnf install -y python3" in script and "||" not in next(
        l for l in script.splitlines() if "dnf install -y python3" in l)


def test_prepare_fails_on_empty_qt_version():
    run = next(s for s in _steps("prepare") if s.get("id") == "qt")["run"]
    assert "::error::" in run and "exit 1" in run


def test_readme_runtime_packages_match_verify_linux():
    sys.path.insert(0, str(ROOT / ".github/release"))
    import verify_linux
    readme = (ROOT / ".github/release/README.md").read_text(encoding="utf-8")
    assert " ".join(verify_linux.LINUX_RUNTIME_PACKAGES) in readme


def test_intel_mono_from_pinned_pkg_before_nuget():
    steps = _steps("macos")
    names = [s.get("name") for s in steps]
    mono = steps[names.index("Install Mono (Intel)")]
    assert mono["if"] == "matrix.arch == 'x86_64'"
    assert re.fullmatch(r"[0-9a-f]{64}", mono["env"]["MONO_PKG_SHA256"])
    assert mono["env"]["MONO_PKG_URL"].startswith("https://download.mono-project.com/")
    assert "shasum -a 256 -c" in mono["run"] and "pkgutil --check-signature" in mono["run"]
    assert names.index("Install Mono (Intel)") < names.index("Set up NuGet credentials")


def test_intel_build_tools_skip_brew():
    steps = _steps("macos")
    names = [s.get("name") for s in steps]
    tools = steps[names.index("Install build tools (Intel)")]
    assert tools["if"] == "matrix.arch == 'x86_64'"
    for key in ("AUTOMAKE_SHA256", "AUTOCONF_ARCHIVE_SHA256"):
        assert re.fullmatch(r"[0-9a-f]{64}", tools["env"][key])
    assert "shasum -a 256 -c" in tools["run"] and "https://mirrors.ocf.berkeley.edu/gnu" in tools["run"]
    deps = steps[names.index("Build deps")]
    assert deps["env"]["SKIP_BREW"] == "${{ matrix.arch == 'x86_64' && '1' || '0' }}"
    assert names.index("Install build tools (Intel)") < names.index("Build deps")
