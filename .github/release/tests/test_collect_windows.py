import zipfile

import pytest

import collect_windows as cw

V = "v1.4.0-1"


def make_zip(path, names):
    with zipfile.ZipFile(path, "w") as z:
        for n in names:
            z.writestr(n, b"x")


def test_collect_renames_both(tmp_path):
    b, out = tmp_path / "build", tmp_path / "dist"
    b.mkdir()
    (b / "xSTUDIO-1.4.0-win64.exe").write_bytes(b"exe")
    make_zip(b / "xSTUDIO-1.4.0-win64-portable.zip", ["p/bin/a.dll"])
    res = cw.collect(b, V, out)
    assert [p.name for p in res] == [
        f"xSTUDIO-{V}-windows-x86_64-setup.exe",
        f"xSTUDIO-{V}-windows-x86_64-portable.zip",
    ]
    assert all(p.parent == out and p.exists() for p in res)


@pytest.mark.parametrize("n", [0, 2])
def test_zero_or_many_matches_fail(tmp_path, n):
    b = tmp_path / "build"
    b.mkdir()
    for i in range(n):
        (b / f"xSTUDIO-1.{i}.0-win64.exe").write_bytes(b"exe")
    make_zip(b / "xSTUDIO-1.4.0-win64-portable.zip", [])
    with pytest.raises(ValueError, match="win64.exe"):
        cw.collect(b, V, tmp_path / "dist")


def test_crt_missing_reported(tmp_path):
    z = tmp_path / "p.zip"
    make_zip(z, ["p/bin/vcruntime140.dll"])
    assert cw.check_portable_crt(z) == ["vcruntime140_1.dll", "msvcp140.dll"]


def test_crt_present_ok(tmp_path):
    z = tmp_path / "p.zip"
    make_zip(z, [f"p/bin/{n}" for n in cw.CRT_DLLS])
    assert cw.check_portable_crt(z) == []
