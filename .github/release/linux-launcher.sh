#!/usr/bin/env bash
# bin/xstudio in the relocatable Linux tarball; package-linux.sh installs it over upstream's
# xstudio.sh.in wrapper, which hardcodes CMAKE_INSTALL_PREFIX and a developer's Qt path.
# Every path is relative to the bundle root, found through readlink -f so a symlink to this
# script (e.g. from /usr/local/bin) still works.
set -euo pipefail

root="$(dirname "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")")"

# Set unconditionally: on Linux xstudio_root() otherwise falls back to the compile-time
# build dir, and a stale XSTUDIO_ROOT from another install would load the wrong plugins.
export XSTUDIO_ROOT="$root/share/xstudio"
# Keep in step with verify_linux.ld_library_path (test_linux_launcher checks this).
export LD_LIBRARY_PATH="$root/share/xstudio/lib:$root/lib:$root/qt/lib"
export QT_PLUGIN_PATH="$root/qt/plugins"
export QML2_IMPORT_PATH="$root/qt/qml"
# The caller's PYTHONPATH (site pipeline modules) goes after the bundle's; their LD_LIBRARY_PATH does not.
export PYTHONPATH="$root/lib/python${PYTHONPATH:+:$PYTHONPATH}"
# The embedded interpreter's stdlib is at $root/lib/python3.X; pin PYTHONHOME rather than rely
# on embedded_python.cpp deriving it from where libpython was loaded.
export XSTUDIO_PYTHONHOME="$root"
# Carried over from upstream's wrapper (xstudio.sh.in:3-4); XsReleaseNotes.qml fetches its
# release-notes URL (a preference, possibly file://) with XMLHttpRequest.
export QML_IMPORT_TRACE=0
export QML_XHR_ALLOW_FILE_READ=1

exec "$root/bin/xstudio.bin" "$@"
