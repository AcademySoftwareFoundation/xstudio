#!/usr/bin/env bash
# Wrap xSTUDIO.app in xSTUDIO-<version>-macos-<arch>.dmg.
# Usage: package-macos.sh <app> <version> <arch> <out_dir>
# macos_finalise_bundle.py already ad-hoc signs the bundle as its last install step, so we
# only re-sign if verification fails (arm64 macOS kills unsigned or invalidly signed code).
set -euo pipefail

if [[ $# -ne 4 ]]; then
  echo "usage: $0 <app> <version> <arch> <out_dir>" >&2
  exit 2
fi
app="$1"
version="$2"
arch="$3"
out_dir="$4"

if [[ ! -d "$app" ]]; then
  echo "::error::App bundle not found: $app" >&2
  exit 1
fi

if ! codesign --verify --deep --strict --verbose=2 "$app" >&2; then
  echo "codesign verification failed; re-signing ad hoc once" >&2
  codesign --force --deep --sign - "$app" >&2
  codesign --verify --deep --strict --verbose=2 "$app" >&2
fi

mkdir -p "$out_dir"
staging="$(mktemp -d)"
trap 'rm -rf "$staging"' EXIT
ditto "$app" "$staging/$(basename "$app")" >&2
ln -s /Applications "$staging/Applications"

dmg="$out_dir/xSTUDIO-$version-macos-$arch.dmg"
# hdiutil intermittently fails on CI runners ("Resource busy"); retry before giving up.
delay="${HDIUTIL_RETRY_DELAY:-10}"
for attempt in 1 2 3 4 5; do
  if hdiutil create -volname "xSTUDIO $version" -srcfolder "$staging" -format UDZO -ov "$dmg" >&2; then
    break
  fi
  if [[ $attempt -eq 5 ]]; then
    echo "::error::hdiutil create failed after $attempt attempts" >&2
    exit 1
  fi
  echo "hdiutil create failed (attempt $attempt); retrying in ${delay}s" >&2
  sleep "$delay"
done
echo "$dmg"
