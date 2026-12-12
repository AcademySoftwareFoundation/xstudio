import os

from verify_macos import (
    MachOInfo, archs_ok, check_info, is_macho, iter_macho, main, parse_otool_l, version_tuple,
)

F = ["/opt/homebrew", "/usr/local", "/Users/", "/ws"]


def test_thin_ok(fixtures_dir):
    i = parse_otool_l((fixtures_dir / "otool_thin_ok.txt").read_text())
    assert i.minos == ["11.0"]  # the tool "version 1115.7.3" line is not a minos
    assert i.dylibs == ["@rpath/QtCore.framework/Versions/A/QtCore", "/usr/lib/libSystem.B.dylib"]
    assert "/Users/runner/work/x/libfoo.dylib" not in i.dylibs  # LC_ID_DYLIB excluded
    assert i.rpaths == ["@loader_path/../lib"]
    assert check_info("xSTUDIO", i, "11.0", F) == []


def test_fat_reports_newer_slice(fixtures_dir):
    i = parse_otool_l((fixtures_dir / "otool_fat_mixed.txt").read_text())
    assert sorted(i.minos) == ["10.13", "15.0"]
    assert i.dylibs == ["@rpath/libweak.dylib", "@rpath/libweak.dylib"]
    errs = check_info("lib", i, "11.0", F)
    assert len(errs) == 1 and "15.0" in errs[0] and errs[0].startswith("lib")


def test_homebrew_offenses(fixtures_dir):
    errs = check_info("m.so", parse_otool_l((fixtures_dir / "otool_homebrew.txt").read_text()), "11.0", F)
    assert len(errs) == 2
    assert any("/opt/homebrew/opt/xz" in e for e in errs) and any("/usr/local/lib" in e for e in errs)


def test_minos_skipped_without_max(tmp_path, monkeypatch, fixtures_dir):
    import verify_macos
    app = tmp_path / "xSTUDIO.app"
    (app / "Contents").mkdir(parents=True)
    (app / "Contents" / "bin").write_bytes(bytes.fromhex("cffaedfe07000001"))

    def fake_run(cmd, env=None):
        if cmd[0] == "otool":
            out = (fixtures_dir / "otool_fat_mixed.txt").read_text()
        else:
            out = "arm64\n"
        return verify_macos.subprocess.CompletedProcess(cmd, 0, out, "")

    monkeypatch.setattr(verify_macos, "_run", fake_run)
    report = tmp_path / "r.txt"
    rc = main(["--app", str(app), "--arch", "arm64", "--report", str(report)])
    assert rc == 0
    assert "max minos: 15.0" in report.read_text()


def test_minos_enforced_with_max(tmp_path, monkeypatch, fixtures_dir):
    import verify_macos
    app = tmp_path / "xSTUDIO.app"
    (app / "Contents").mkdir(parents=True)
    (app / "Contents" / "bin").write_bytes(bytes.fromhex("cffaedfe07000001"))
    monkeypatch.setattr(verify_macos, "_run", lambda cmd, env=None: verify_macos.subprocess.CompletedProcess(
        cmd, 0, (fixtures_dir / "otool_fat_mixed.txt").read_text() if cmd[0] == "otool" else "arm64\n", ""))
    assert main(["--app", str(app), "--arch", "arm64", "--max-minos", "11.0", "--report", str(tmp_path / "r")]) == 1


def test_missing_minos_is_reported():
    errs = check_info("x", MachOInfo(minos=[], dylibs=[], rpaths=[]), "11.0", F)
    assert len(errs) == 1 and "minimum" in errs[0].lower()


def test_version_tuple():
    assert version_tuple("11") == version_tuple("11.0") < version_tuple("11.0.1") < version_tuple("12")
    assert version_tuple("10.15") < version_tuple("11.0")


def test_java_class_is_not_macho(tmp_path):
    p = tmp_path / "A.class"
    p.write_bytes(bytes.fromhex("cafebabe00000034"))
    assert not is_macho(p)


def test_fat_and_thin_magic(tmp_path):
    for hx in ("cafebabe00000002", "cffaedfe07000001", "cefaedfe07000000", "feedfacf01000007"):
        p = tmp_path / hx
        p.write_bytes(bytes.fromhex(hx))
        assert is_macho(p), hx


def test_short_or_empty_file_is_not_macho(tmp_path):
    p = tmp_path / "e"
    p.write_bytes(b"")
    assert not is_macho(p)
    p.write_bytes(bytes.fromhex("cafebabe"))
    assert not is_macho(p)


def test_iter_skips_symlinks_and_handles_spaces(tmp_path):
    d = tmp_path / "xSTUDIO.app/Contents/Frameworks/Qt WebEngine Helper.app"
    d.mkdir(parents=True)
    real = d / "helper bin"
    real.write_bytes(bytes.fromhex("cffaedfe07000001"))
    (d / "script.so").write_text("#!/bin/sh\n")
    if hasattr(os, "symlink"):
        try:
            os.symlink(real, d / "link")
        except OSError:
            pass  # Windows without symlink privilege
    assert list(iter_macho(tmp_path / "xSTUDIO.app")) == [real]


def test_archs_ok():
    assert archs_ok("x86_64 arm64\n", "arm64")
    assert not archs_ok("x86_64\n", "arm64")
    assert not archs_ok("arm64e\n", "arm64")


def test_cli_no_app_exits_2_even_report_only(tmp_path):
    rc = main(["--app", str(tmp_path / "x"), "--arch", "arm64",
               "--report", str(tmp_path / "r.txt"), "--report-only"])
    assert rc == 2


def test_run_missing_executable_does_not_raise(tmp_path):
    import verify_macos
    res = verify_macos._run([str(tmp_path / "no-such-tool")])
    assert res.returncode != 0 and res.stderr


def test_cli_scan_crash_still_writes_report(tmp_path, monkeypatch):
    import verify_macos

    def boom(*a, **k):
        raise RuntimeError("kaboom")

    monkeypatch.setattr(verify_macos, "scan", boom)
    app = tmp_path / "xSTUDIO.app"
    app.mkdir()
    report = tmp_path / "r.txt"
    rc = main(["--app", str(app), "--arch", "arm64", "--report", str(report)])
    assert rc == 1
    assert "verify crashed" in report.read_text() and "kaboom" in report.read_text()


def test_fat64_magic(tmp_path):
    p = tmp_path / "fat64"
    p.write_bytes(bytes.fromhex("cafebabf00000002"))
    assert is_macho(p)
