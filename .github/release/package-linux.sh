#!/usr/bin/env bash
# Stage the installed xSTUDIO build as a relocatable bundle and tar it as
# xSTUDIO-<version>-linux-x86_64-rocky9.tar.gz. Runs inside the rocky9 toolchain container.
# Usage: package-linux.sh <version> <out_dir>
# stdout carries only the tarball path; everything else goes to stderr.
#
# Layout findings, from reading the sources. The workflow's verify step checks the result on a
# stock Rocky 9 image: every ELF file must resolve inside the bundle and the stdlib must exist.
#  1. bin/xstudio.bin is the real executable; upstream installs xstudio.sh.in as bin/xstudio
#     (src/launch/xstudio/src/CMakeLists.txt:198-213). That wrapper hardcodes
#     @CMAKE_INSTALL_PREFIX@ and /home/ted/Qt/5.15.2 (xstudio.sh.in:14-16), so step 4 replaces it.
#  2. xSTUDIO's own libraries install to share/xstudio/lib (cmake/macros.cmake:138-139, 333-334),
#     plugins to share/xstudio/plugin (macros.cmake:208-209), plugin QML to
#     share/xstudio/plugin/qml (macros.cmake:259). No Linux INSTALL_RPATH is set (macros.cmake:119-123),
#     so cmake strips the build RPATH at install and every lookup relies on LD_LIBRARY_PATH.
#  3. On Linux xstudio_root() falls back to the compile-time BINARY_DIR (src/utility/src/helpers.cpp:977),
#     so the launcher must always set XSTUDIO_ROOT=<root>/share/xstudio.
#  4. The xstudio python package installs to lib/python/xstudio (python/CMakeLists.txt:88-90), so
#     PYTHONPATH=<root>/lib/python.
#  5. The embedded interpreter is vcpkg's python3 3.13 (vcpkg.json:13,109; CMakeLists.txt:223-235 sets
#     Python_ROOT to vcpkg_installed), so libpython3.13.so is among the vcpkg lib/*.so* copied in step 3.
#     embedded_python.cpp:56-84 sets PYTHONHOME to the parent of libpython's dir when that dir is
#     lib or lib64, i.e. <root>; XSTUDIO_PYTHONHOME (embedded_python.cpp:57-60) overrides it and the
#     launcher pins it to <root>. CPython then wants the stdlib at <root>/lib/python3.13, so step 3
#     copies vcpkg's lib/python3.* (which also holds the pip-installed site-packages from
#     CMakeLists.txt:249).
#  6. Qt comes from aqt at ${QT_ROOT}/${QT_VERSION}/gcc_64 (ci/linux/scripts/build-xstudio.sh:36-37,
#     rocky9.toolchain.Dockerfile:14). Qt plugins carry RUNPATH $ORIGIN/../../lib, which matches
#     qt/plugins/<kind> -> qt/lib.
#  7. The vcpkg triplet is dynamic (cmake/vcpkg_triplets/x64-xstudio-linux-rocky9.cmake:5), so the
#     vcpkg .so files must ship; deps live in /src/xstudio/vcpkg_installed (build-xstudio.sh:88-91,104).
set -euo pipefail

if [[ $# -ne 2 ]]; then
  echo "usage: $0 <version> <out_dir>" >&2
  exit 2
fi
version="$1"
mkdir -p "$2"
out_dir="$(cd "$2" && pwd)"

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
src="${XSTUDIO_SRC:-/src/xstudio}"
QT_ROOT="${QT_ROOT:-/opt/qt}"
if [[ -z "${QT_VERSION:-}" ]]; then
  # shellcheck source=/dev/null
  source "$src/ci/linux/versions.env"
fi
qt="$QT_ROOT/$QT_VERSION/gcc_64"
deps="$src/vcpkg_installed/x64-xstudio-linux-rocky9"
name="xSTUDIO-$version"
stage="$out_dir/$name"

rm -rf "$stage"
cmake --install "$src/build" --prefix "$stage" >&2

# Qt: libs, QML modules and only the plugin kinds xSTUDIO uses (sqldrivers and the like pull in
# libraries artists don't have).
mkdir -p "$stage/qt/lib" "$stage/qt/plugins" "$stage/lib"
cp -a "$qt"/lib/*.so* "$stage/qt/lib/"
cp -a "$qt/qml" "$stage/qt/"
for kind in platforms xcbglintegrations imageformats iconengines platforminputcontexts tls; do
  cp -a "$qt/plugins/$kind" "$stage/qt/plugins/"
done

# vcpkg runtime libraries (-a keeps the .so symlink chains instead of tripling the size).
cp -a "$deps"/lib/*.so* "$stage/lib/"
# Python stdlib for PYTHONHOME=<root> (finding 5). verify_linux.py fails the build if it is missing.
if compgen -G "$deps/lib/python3.*" > /dev/null; then
  cp -a "$deps"/lib/python3.* "$stage/lib/"
else
  echo "::warning::no Python stdlib at $deps/lib/python3.*; the embedded interpreter will not start" >&2
fi

install -m 755 "$here/linux-launcher.sh" "$stage/bin/xstudio"
# Upstream's wrapper called this; it writes a .desktop entry with a hardcoded DNEG path.
rm -f "$stage/bin/xstudio_desktop_integration"

tarball="$out_dir/$name-linux-x86_64-rocky9.tar.gz"
tar -C "$out_dir" -czf "$tarball" "$name"
echo "$tarball"
