// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <stdexcept>
#include <string>

namespace xstudio::media_reader::ffmpeg {

enum class MediaFoundationMode { Off, Prefer, Only };

inline MediaFoundationMode media_foundation_mode_from_string(const std::string &value) {
    if (value == "off")
        return MediaFoundationMode::Off;
    if (value == "only")
        return MediaFoundationMode::Only;
    return MediaFoundationMode::Prefer;
}

inline const char *to_string(const MediaFoundationMode mode) {
    switch (mode) {
    case MediaFoundationMode::Off:
        return "off";
    case MediaFoundationMode::Only:
        return "only";
    default:
        return "prefer";
    }
}

class media_foundation_unavailable_error : public std::runtime_error {
  public:
    using std::runtime_error::runtime_error;
};

class media_foundation_fallback_error : public std::runtime_error {
  public:
    using std::runtime_error::runtime_error;
};

} // namespace xstudio::media_reader::ffmpeg
