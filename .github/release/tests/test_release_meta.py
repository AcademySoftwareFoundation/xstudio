import pytest

from release_meta import compute_version, main, render_notes, xstudio_version

CMAKE = 'set(XSTUDIO_GLOBAL_VERSION "1.4.0" CACHE STRING "Version string")\n'


def test_xstudio_version():
    assert xstudio_version(CMAKE) == "1.4.0"


def test_missing_version_raises():
    with pytest.raises(ValueError):
        xstudio_version("project(x)")


@pytest.mark.parametrize("tag", ["v1.4.0", "v1.4.0-rc1", "v1.4.0-1", "v1.4.0-beta.2"])
def test_tag_version(tag):
    assert compute_version("tag", tag, "a" * 40, "1.4.0") == tag


def test_dispatch_version():
    sha = "1a2b3c4d5e" + "0" * 30
    assert compute_version("branch", "develop", sha, "1.4.0") == "1.4.0-dev-1a2b3c4"


def test_tag_version_mismatch_fails():
    with pytest.raises(ValueError, match=r"1\.4\.1.*1\.4\.0"):
        compute_version("tag", "v1.4.1", "a" * 40, "1.4.0")


@pytest.mark.parametrize("tag", ["1.4.0", "v1.4", "v1.4.0-", "v1.4.0 rc1", "version-1.4.0", "v1.4.0\n"])
def test_malformed_tag_fails(tag):
    with pytest.raises(ValueError):
        compute_version("tag", tag, "a" * 40, "1.4.0")


def test_notes_contents():
    n = render_notes("v1.4.0", "1.4.0", "f" * 40, "6.8.3")
    for s in [
        "v1.4.0", "1.4.0", "f" * 40, "Qt 6.8.3",
        "xattr -dr com.apple.quarantine", "More info", "Run anyway", "Rocky", "glibc 2.34",
        "ad-hoc signed", "xSTUDIO-v1.4.0-linux-x86_64-rocky9.tar.gz",
    ]:
        assert s in n
    assert "patch" not in n.lower()


def test_cli_version_writes_github_output(tmp_path, monkeypatch):
    out = tmp_path / "out"
    cm = tmp_path / "CMakeLists.txt"
    cm.write_text(CMAKE)
    monkeypatch.setenv("GITHUB_OUTPUT", str(out))
    rc = main(["version", "--ref-type", "tag", "--ref-name", "v1.4.0-rc2",
               "--sha", "a" * 40, "--cmakelists", str(cm)])
    assert rc == 0
    text = out.read_text()
    assert "version=v1.4.0-rc2\n" in text and "upstream_version=1.4.0\n" in text


def test_cli_version_bad_tag_exits_1(tmp_path, capsys):
    cm = tmp_path / "CMakeLists.txt"
    cm.write_text(CMAKE)
    rc = main(["version", "--ref-type", "tag", "--ref-name", "v9.9.9",
               "--sha", "a" * 40, "--cmakelists", str(cm)])
    assert rc == 1 and "9.9.9" in capsys.readouterr().out


def test_cli_notes(tmp_path):
    out = tmp_path / "notes.md"
    rc = main(["notes", "--version", "v1.4.0", "--upstream-version", "1.4.0", "--sha", "f" * 40,
               "--qt-version", "6.8.3", "--out", str(out)])
    assert rc == 0 and "Qt 6.8.3" in out.read_text()
