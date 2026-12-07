// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <string>

#include "xstudio/media_reader/media_reader.hpp"
#include "xstudio/utility/helpers.hpp"

namespace xstudio::media_reader {
class SyncTestImageReader : public MediaReader {

  public:

    // Our plugin requires its own static UUID.
    inline static const utility::Uuid PLUGIN_UUID =
        utility::Uuid("66022caa-3540-4007-875f-293f80b6125f");

    SyncTestImageReader(const utility::JsonStore &prefs = utility::JsonStore());
    virtual ~SyncTestImageReader() = default;

    MRCertainty
    supported(const caf::uri &uri, const std::array<uint8_t, 16> &signature) override;

    ImageBufPtr image(const media::AVFrameID &mptr) override;
    AudioBufPtr audio(const media::AVFrameID &mptr) override;
    [[nodiscard]] media::MediaDetail detail(const caf::uri &uri) const override;
    [[nodiscard]] bool can_decode_audio() const override { return true; }

    [[nodiscard]] utility::Uuid plugin_uuid() const override;

    [[nodiscard]] std::vector<std::string> supported_extensions() const override;

    thumbnail::ThumbnailBufferPtr
    thumbnail(const media::AVFrameID &mptr, const size_t thumb_size) override;
    
  private:

    utility::JsonStore supported_;
    ImageBufPtr bg_exr_60_fps_;
    ImageBufPtr bg_exr_24_fps_;
};
} // namespace xstudio::media_reader
