"""Guards the ci/ and cmake/ fixes the release workflow depends on.

Each one was found by a failing release run; build.yml exercises most of them too.
"""
import shutil
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
MACOS_SCRIPTS = ("ci/macos/scripts/build-deps.sh", "ci/macos/scripts/build-xstudio.sh")


def _read(rel):
    return (ROOT / rel).read_text(encoding="utf-8")


def test_shell_scripts_parse():
    bash = shutil.which("bash")
    for rel in (*MACOS_SCRIPTS, "ci/linux/scripts/build-tools.sh"):
        subprocess.run([bash, "-n", rel], cwd=ROOT, check=True)


def test_macos_arch_overrides_default_to_arm():
    deps, build = (_read(r) for r in MACOS_SCRIPTS)
    assert '--triplet "${VCPKG_TARGET_TRIPLET:-arm-osx}"' in deps
    assert '--preset "${CMAKE_PRESET:-MacOSNinjaRelease}"' in build
    assert "--triplet arm-osx" not in deps and "--preset MacOSNinjaRelease" not in build


def test_macos_empty_launcher_args():
    # bash 3.2 (macOS) treats "${a[@]}" on an empty array as unbound under set -u.
    build = _read(MACOS_SCRIPTS[1])
    assert '${cmake_launcher_args[@]+"${cmake_launcher_args[@]}"}' in build
    assert '  "${cmake_launcher_args[@]}"' not in build


def test_linux_qt_aqt_arch():
    assert 'install-qt linux desktop "${QT_VERSION}" linux_gcc_64' in _read("ci/linux/scripts/build-tools.sh")


def test_otio_windows_exports():
    assert "-DCMAKE_WINDOWS_EXPORT_ALL_SYMBOLS=ON" in _read("cmake/vcpkg_overlay_ports/opentimelineio/portfile.cmake")


def test_rocky9_python_and_autoconf_for_vcpkg():
    rocky = _read("ci/linux/dockerfiles/rocky9.toolchain.Dockerfile")
    assert "python3.12 python3.12-pip" in rocky
    assert "ln -s /usr/bin/python3.12 /opt/vcpkg-python/bin/python3" in rocky
    # The PATH shim must come after build-tools.sh, which runs on the system python3.
    assert rocky.index("build-tools.sh\n") < rocky.index("ENV PATH=/opt/vcpkg-python/bin")
    assert "ARG AUTOCONF_SHA256=afb181a76e1ee72832f6581c0eddf8df032b83e2e0239ef79ebedc4467d92d6e" in rocky
    assert "sha256sum -c -" in rocky and "./configure --prefix=/usr/local" in rocky


def test_windows_embedded_python_install_dir():
    py = _read("src/embedded_python/src/CMakeLists.txt")
    assert "install(DIRECTORY ${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/tools/python3 DESTINATION bin)" in py
    assert "../../../vcpkg_installed" not in py


def test_nuget_skips_brew_when_mono_present():
    nuget = _read(".github/actions/setup-nuget-credentials/action.yml")
    assert "if ! command -v mono >/dev/null 2>&1 && command -v brew >/dev/null 2>&1; then" in nuget


def test_x64_osx_openssl_no_asm():
    osx = _read("cmake/vcpkg_triplets/x64-osx.cmake")
    assert 'if(PORT STREQUAL "openssl")\n    set(VCPKG_CONFIGURE_MAKE_OPTIONS no-asm)\nendif()' in osx
