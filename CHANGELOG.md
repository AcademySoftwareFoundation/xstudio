# Changelog

All notable changes to xSTUDIO are documented in this file. User-facing release notes are in `docs/user_docs/release_notes/index.rst`.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/).

## [Unreleased] - v1.5.x

Covers changes after commit `bb05faa3a57ac9fd8854e1b9a62c2c657f859498`.

### Added

- Optional embedded web browser panel and WebBridge API.
- Export/import of interface layouts from the File menu.
- Media renaming and a "Media Name" media-list field.
- 24 fps and 60 fps audio-sync reference media in Help > Audio Sync Reference.
- On-screen audio/video source information and an improved viewport audio-status display.
- Exposure as a pixel-probe option and embedded-thumbnail support for OIIO media.
- macOS: hardware-assisted H.264, HEVC and ProRes decoding via VideoToolbox.
- Global media-selection and flag-colour hotkeys.
- The Wipe compare mode can be rotated to any angle with an on-screen handle. Its size is a preference, and it can be locked to the image.

### Changed

- Improved audio playback with mixed-rate video and audio sources in timelines.
- Shift+Up/Down extends or contracts the current selection globally and scrolls it into view.
- Compare modes can be assigned hotkeys.

### Fixed

- Audio can go out of sync in string mode when audio and video come from different files.
- Audio-buffer recycling after sample-rate conversion.
- 4:2:2 chroma interpolation across the full image width.
- Timeline: dropping a clip just ahead of the next clip with a leftward overwrite move no longer deletes intervening clips.
- Trackpad scrolling and tablet-pen viewport zoom/pan.
- HUD checkbox backgrounds.
- Wipe compare mode: wipe line is aligned with the handle for images with overscan, and images are on the correct side when the viewport is mirrored.
- Annotation-export filenames, progress, macOS dialogs, and graded-media crashes.
- Python media creation from URIs, timeline undo state, and Shift+6 hotkey assignment.

## v1.4.x

Covers changes from commit `eb3d235e` through `bb05faa3a57ac9fd8854e1b9a62c2c657f859498`.

### Added

- Compare multiple timelines at once with a shared playhead.
- "Manual" frame align mode for compare modes, with per-source offsets that persist in the session.
- Hotkey to split a timeline clip at the current frame (default `Meta+S`).
- Independent numeric-keypad hotkeys and an Escape workflow reset.
- Media panel scrolling and additional hotkeys.
- Filesystem browser feature additions and improvements.
- EXIF metadata support.
- Automatic crash reports and per-session log files.
- macOS: "Open With" support in the Finder context menu.
- Apple modifier key names are displayed in the UI.
- Portable Windows packaging target and a Windows build automation script (`scripts/build_windows.ps1`).
- GTest enabled on Windows; docs for running the unit tests on Windows.
- Python API: viewport scale and pan atoms.
- Python API: annotation event group and a subscription mechanism on the plugin base class.
- Python API: `BookmarkDetail.subject` is now exposed.

### Changed

- **Breaking (Python API):** `Vec2f` renamed to `V2f` to align with conventions.
- Python connection returns a response that arrived instead of reporting a timeout.
- Embedded Python interpreter connects to the API actor directly rather than over TCP.
- "Create new note" hotkey does nothing if an empty note already exists on the current frame.
- Metadata overlays are not rendered when the output resolution is small (e.g. thumbnails).
- OTIO import maps `ImageSequenceReference` clip trims into media frame space.
- macOS: Python and QML files relocated to allow codesigning.
- macOS: `install_name` and rpath are set at link time; GLEW dependencies removed; XQuartz prefixes ignored in `find_package()`.
- Several message handlers updated to modern syntax to avoid warnings; no-op handlers added to avoid error messages.
- Documentation: Read the Docs build configuration fixed; Windows and macOS build guides updated.

### Fixed

- Python: typo in `subset.py` prevented `parent_playlist()` from working.
- Python: event group callback routing in the Python actor.
- Pixel probes for OIIO media and probes outside image bounds.
- Blender multilayer EXR decoding.
- PDF reader producing garbled black results.
- Grading mask not shown with a core-profile OpenGL context.
- OCIO: shader and thumbnail views were discarded when the display was empty (offscreen renders, client-look double grade).
- OTIO reader: replaced `clip_if()`, which was removed from OpenTimelineIO, with `find_clips`.
- Windows: UNC paths handled with both separator styles; UNC path only built from a file URI.
- Linux leading-slash path fixup now applied on all platforms.
- Windows drive-letter handling in path resolution.
- macOS: app-level snippets were missing.
- `Attribute::uuid()` defined out-of-line so its `any_cast` cannot mismatch.
- Error message when the number of columns is small (array length check).
