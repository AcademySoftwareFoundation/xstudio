# Release builds

The `Release Builds` workflow (`.github/workflows/release-builds.yml`) builds xSTUDIO and
produces five packages:

| Package | Runner | Runs on |
|---|---|---|
| `xSTUDIO-<version>-windows-x86_64-setup.exe` | `windows-2022` | Windows 10+ |
| `xSTUDIO-<version>-windows-x86_64-portable.zip` | `windows-2022` | Windows 10+ |
| `xSTUDIO-<version>-macos-arm64.dmg` | `macos-15` | see Known limits |
| `xSTUDIO-<version>-macos-x86_64.dmg` | `macos-15-intel` | see Known limits |
| `xSTUDIO-<version>-linux-x86_64-rocky9.tar.gz` | `ubuntu-latest` + the `rocky9` toolchain image | glibc 2.34+ (Rocky/RHEL 9, Ubuntu 22.04+) |

It builds with the same `ci/{windows,macos,linux}/scripts/*` and composite actions
(`bootstrap-vcpkg`, `setup-nuget-credentials`) as `build.yml`. It then runs the install and
packaging steps that `build.yml` does not run, and checks each bundle for libraries that would
only resolve on the build machine.

## Cutting a release

1. Start a manual run (Actions › Release Builds › Run workflow). It builds all five packages as
   workflow artifacts (`pkg-*`) and publishes nothing. It also fills the NuGet dependency cache
   that the tag build reuses.
2. When it's green, tag and push:

   ```sh
   git tag v<X.Y.Z>            # or v<X.Y.Z>-<suffix>, e.g. v1.4.1-rc1
   git push origin v<X.Y.Z>
   ```

   `X.Y.Z` must equal `XSTUDIO_GLOBAL_VERSION` in the tagged `CMakeLists.txt`. Any tag starting
   with `v` starts the workflow; the `prepare` job rejects it within minutes if it's malformed
   (e.g. `v1.4`) or its version doesn't match `CMakeLists.txt`.
3. The tag run creates a **draft** GitHub Release with the five packages, `SHA256SUMS.txt` and
   generated notes. Check the packages, then publish the draft by hand. Re-running the tag run
   replaces the assets.

Anyone with write access can push a `v*` tag. A tag ruleset (Settings › Rules › Rulesets) can
restrict who creates them.

## Caches

- **vcpkg (NuGet on GitHub Packages).** The feed is the repository owner's GitHub Packages
  NuGet feed, as in `build.yml`, so the build jobs need `packages: write`. Each port is stored
  under its vcpkg ABI hash, which covers the port version, features, triplet, compiler and
  dependencies, so the feed never goes stale. A new feed starts empty and the first run builds
  every port from source. A job that hits the 6 h limit can be re-run: each finished port has
  already been pushed.
- **Qt SDK (`actions/cache`).** Keys are `qt-<version>-win-msvc2022_64-imageformats-pdf` and
  `qt-<version>-mac-clang64-imageformats-pdf-<arch>`; the version comes from
  `ci/<os>/versions.env`. On Linux, Qt lives in the toolchain image, tagged by a hash of its
  inputs.
- **No sccache.** Release builds compile from scratch. On Linux the sccache binary is installed
  only because `run-build-container.sh build` requires it.

Typical durations with a warm NuGet feed: Windows ~30 min, Linux ~30 min, macOS arm64 ~50 min,
macOS Intel ~60 min. A cold Intel dependency build took about 3 h.

## Installing

**Windows:** run `xSTUDIO-<version>-windows-x86_64-setup.exe`, or unzip the portable zip
anywhere and run `xstudio.bat` (or `bin\xstudio.exe`). Neither is code-signed: if SmartScreen
warns, click More info › Run anyway.

**macOS:** open the `.dmg` and drag xSTUDIO to Applications. The app is only ad-hoc signed, so the
first launch needs right-click › Open (then Open again), or:

```sh
xattr -dr com.apple.quarantine /Applications/xSTUDIO.app
```

**Linux:** install the system libraries, extract the tarball anywhere (paths with spaces work),
and run `bin/xstudio`:

```sh
sudo dnf install -y python3 mesa-libGL mesa-libEGL libglvnd-glx libxkbcommon libxkbcommon-x11 fontconfig freetype alsa-lib pulseaudio-libs libX11 libxcb xcb-util-wm xcb-util-image xcb-util-keysyms xcb-util-renderutil xcb-util-cursor libglvnd-opengl libatomic libwayland-cursor libwayland-egl
tar -xzf xSTUDIO-<version>-linux-x86_64-rocky9.tar.gz
./xSTUDIO-<version>/bin/xstudio
```

This list is `LINUX_RUNTIME_PACKAGES` in `verify_linux.py`; the verify container installs exactly
this list on a stock Rocky 9 image. On Ubuntu and Debian, install the equivalent packages with
`apt`. The launcher sets every path from its own location, so a symlink to it also works.

The tarball does not register xSTUDIO with the desktop: `xstudio_desktop_integration` is left
out because it points the menu entry at a DNEG path. To add a menu entry by hand:

```sh
mkdir -p ~/.local/share/applications
cat > ~/.local/share/applications/xstudio.desktop <<EOF
[Desktop Entry]
Type=Application
Name=xSTUDIO
Exec="$PWD/xSTUDIO-<version>/bin/xstudio" %U
Terminal=false
Categories=AudioVideo;Player;
EOF
```

## Known limits

- The `verify-linux-x86_64` and `verify-macos-<arch>` checks fail the build on any offense; their
  reports are uploaded as artifacts either way.
- macOS: no deployment-target floor is set, so binaries carry the runner SDK's `minos` (15.8 on
  the current runners). `verify_macos.py --max-minos` can enforce a floor once one is chosen.
  Apps are ad-hoc signed and not notarized. Qt's unused `mimer`, `odbc` and `psql` SQL drivers
  are removed from the bundle because they link libraries the app does not ship.
- `macos-15-intel` is GitHub's last Intel runner, supported until about August 2027.
- Linux: one baseline, Rocky 9 (glibc 2.34). There is no distro-specific package.
- Windows packages are not code-signed.
- The packages use vcpkg's ffmpeg as `vcpkg.json` configures it, including the GPL features
  (x264, x265).

## Local development

```sh
python -m venv .venv && .venv/bin/pip install -r .github/release/requirements-test.txt
.venv/bin/python -m pytest .github/release/tests -q
.venv/bin/actionlint .github/workflows/release-builds.yml
.venv/bin/shellcheck .github/release/*.sh
```

Put the venv's `bin` (`Scripts` on Windows) on `PATH` before running `actionlint`, otherwise it
skips the shellcheck pass over the workflow's `run:` blocks, which the `prepare` job does run.
