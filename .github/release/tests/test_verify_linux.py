import subprocess
from pathlib import Path

import verify_linux
from verify_linux import offenses, parse_ldd

BUNDLE = Path("/bundle/xSTUDIO-v1.0.0-1")


def test_parse_ldd_variants(fixtures_dir):
    deps = parse_ldd((fixtures_dir / "ldd_variants.txt").read_text())
    assert deps == [
        ("libxstudio_utility.so", "/bundle/xSTUDIO-v1.0.0-1/share/xstudio/lib/libxstudio_utility.so"),
        ("libQt6Core.so.6", "/opt/qt/6.8.3/gcc_64/lib/libQt6Core.so.6"),
        ("libmissing.so.3", None),
        ("libc.so.6", "/lib64/libc.so.6"),
        ("/lib64/ld-linux-x86-64.so.2", "/lib64/ld-linux-x86-64.so.2"),
    ]


def test_parse_ldd_ignores_non_dependency_lines():
    assert parse_ldd("\tnot a dynamic executable\r\n") == []
    assert parse_ldd("\tstatically linked\n") == []


def test_flags_symbol_version_not_found():
    text = ("/b/bin/xstudio.bin: /lib64/libc.so.6: version `GLIBC_2.38' not found (required by /b/bin/xstudio.bin)\n"
            "\tlibc.so.6 => /lib64/libc.so.6 (0x00007f3b2b600000)\n")
    deps = parse_ldd(text)
    assert deps[0] == ("/b/bin/xstudio.bin: /lib64/libc.so.6: version `GLIBC_2.38'", None)
    assert offenses("bin/xstudio.bin", deps, BUNDLE) == [
        "bin/xstudio.bin: /b/bin/xstudio.bin: /lib64/libc.so.6: version `GLIBC_2.38' not found"]


def test_unparsed_arrow_line_fails_closed():
    text = ("\tlinux-vdso.so.1 =>  (0x00007ffc8a9f4000)\n"
            "\tlibfoo.so => ../lib/libfoo.so (0x00007f3b2c000000)\n")
    errs = offenses("x", parse_ldd(text), BUNDLE)
    assert errs == ["x: unparsed ldd line for libfoo.so: ../lib/libfoo.so"]


def test_flags_host_paths(fixtures_dir):
    deps = parse_ldd((fixtures_dir / "ldd_host_paths.txt").read_text())
    errs = offenses("bin/xstudio.bin", deps, BUNDLE)
    assert len(errs) == 4
    joined = "\n".join(errs)
    assert "/opt/qt/6.8.3/gcc_64/lib/libQt6Gui.so.6" in joined
    assert "/src/xstudio/vcpkg_installed/" in joined
    assert "libcaf_core.so.0.18.7 not found" in joined
    assert "/usr/local/lib/libfoo.so.1" in joined
    assert all(e.startswith("bin/xstudio.bin: ") for e in errs)


def test_bundle_and_system_ok(fixtures_dir):
    deps = parse_ldd((fixtures_dir / "ldd_bundle_ok.txt").read_text())
    assert offenses("bin/xstudio.bin", deps, BUNDLE) == []


def test_bundle_under_src_is_not_a_host_path():
    bundle = Path("/src/xstudio/dist/xSTUDIO-v1")
    deps = [("libfoo.so", "/src/xstudio/dist/xSTUDIO-v1/lib/libfoo.so")]
    assert offenses("x", deps, bundle) == []


def test_system_prefix_needs_a_path_boundary():
    deps = [("libfoo.so", "/usr/libexec/libfoo.so"), ("libbar.so", "/bundle/xSTUDIO-v1.0.0-1-old/lib/libbar.so")]
    assert len(offenses("x", deps, BUNDLE)) == 2


def test_runtime_packages_verbatim():
    assert verify_linux.LINUX_RUNTIME_PACKAGES == [
        "python3", "mesa-libGL", "mesa-libEGL", "libglvnd-glx", "libxkbcommon", "libxkbcommon-x11",
        "fontconfig", "freetype", "alsa-lib", "pulseaudio-libs", "libX11", "libxcb", "xcb-util-wm",
        "xcb-util-image", "xcb-util-keysyms", "xcb-util-renderutil", "xcb-util-cursor",
        # Added after the first Rocky 9 verify report (run 48847229305).
        "libglvnd-opengl", "libatomic", "libwayland-cursor", "libwayland-egl",
    ]


def _bundle_with_elfs(tmp_path: Path, stdlib: bool = True) -> Path:
    bundle = tmp_path / "xSTUDIO-v1"
    (bundle / "bin").mkdir(parents=True)
    (bundle / "bin" / "xstudio.bin").write_bytes(b"\x7fELF\x02\x01\x01" + b"\0" * 16)
    (bundle / "lib").mkdir()
    if stdlib:
        (bundle / "lib" / "python3.13").mkdir()
        (bundle / "lib" / "python3.13" / "os.py").write_bytes(b"")
    (bundle / "lib" / "config.o").write_bytes(b"\x7fELF\x02\x01\x01" + b"\0" * 16)
    (bundle / "bin" / "xstudio").write_bytes(b"#!/usr/bin/env bash\n")
    return bundle


def _fake_ldd(host_paths: str):
    def run(cmd, env=None):
        assert env["LD_LIBRARY_PATH"].endswith("/qt/lib")
        if cmd[-1].endswith(".o"):
            return subprocess.CompletedProcess(cmd, 1, "\tnot a dynamic executable\n", "")
        return subprocess.CompletedProcess(cmd, 0, host_paths, "")
    return run


def test_scan_reports_every_offender_and_skips_non_dynamic(tmp_path, fixtures_dir, monkeypatch):
    bundle = _bundle_with_elfs(tmp_path)
    monkeypatch.setattr(verify_linux, "_run", _fake_ldd((fixtures_dir / "ldd_host_paths.txt").read_text()))
    count, errs = verify_linux.scan(bundle)
    assert count == 2
    assert len(errs) == 4
    assert all(e.startswith("bin/xstudio.bin: ") for e in errs)


def test_main_exit_codes(tmp_path, fixtures_dir, monkeypatch):
    report = tmp_path / "report.txt"
    assert verify_linux.main(["--bundle", str(tmp_path / "nope"), "--report", str(report)]) == 2
    assert "No bundle" in report.read_text()

    bundle = _bundle_with_elfs(tmp_path)
    monkeypatch.setattr(verify_linux, "_run", _fake_ldd((fixtures_dir / "ldd_host_paths.txt").read_text()))
    assert verify_linux.main(["--bundle", str(bundle), "--report", str(report)]) == 1
    assert "offenses: 4" in report.read_text()
    assert verify_linux.main(["--bundle", str(bundle), "--report", str(report), "--report-only"]) == 0

    monkeypatch.setattr(verify_linux, "_run", _fake_ldd(""))
    assert verify_linux.main(["--bundle", str(bundle), "--report", str(report)]) == 0


def test_missing_stdlib_is_an_offense(tmp_path, monkeypatch):
    bundle = _bundle_with_elfs(tmp_path, stdlib=False)
    report = tmp_path / "report.txt"
    monkeypatch.setattr(verify_linux, "_run", _fake_ldd(""))
    assert verify_linux.main(["--bundle", str(bundle), "--report", str(report)]) == 1
    assert "lib/python3.*/os.py" in report.read_text()
    assert verify_linux.main(["--bundle", str(bundle), "--report", str(report), "--report-only"]) == 0
