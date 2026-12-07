// SPDX-License-Identifier: Apache-2.0
#pragma once

// Media Foundation decode backend for the FFmpeg reader (Windows only).
//
// This header deliberately includes no Windows headers, so that it can sit
// alongside caf and xstudio headers without windows.h macros leaking into them.

#include <cstdint>
#include <memory>
#include <string>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
}

#include "xstudio/media_reader/image_buffer.hpp"

namespace xstudio::media_reader::ffmpeg {

/* Decodes one H.264 or HEVC video stream with the Media Foundation decoder
Windows provides for it: the Microsoft H.264 decoder that ships with Windows,
and the decoder installed by the "HEVC Video Extensions" package.

When a D3D11 device can be created it is handed to the decoder, which then
decodes on the GPU through DXVA; the decoded picture is copied back to system
memory. Otherwise the same decoder runs on the CPU.

The send_packet / receive_frame / flush methods follow the same rules as
avcodec_send_packet / avcodec_receive_frame / avcodec_flush_buffers, return codes
included, so it can stand in for an AVCodecContext.

Frames come out in presentation order as a biplanar image: a Y plane followed
by an interleaved CbCr plane, 8 bits or 16 bits (MSB aligned) per sample, at
4:2:0, 4:2:2 or 4:4:4. The shader params and metadata needed to display it are
set on the ImageBufPtr. */
class MfDecoder {
  public:
    /* Whether the stream's codec and format can go to Media Foundation at all.
    If not, 'reason' says why. */
    static bool eligible(const AVStream *stream, std::string &reason);

    /* Creates a decoder for the stream. Returns null and sets 'error' if no
    Media Foundation decoder can be created for it (e.g. the HEVC Video
    Extensions are not installed). Setting the environment variable
    XSTUDIO_MEDIA_FOUNDATION_FORCE_FAILURE makes it always fail, for testing the
    fallback paths; XSTUDIO_MEDIA_FOUNDATION_NO_GPU keeps decoding on the CPU. */
    static std::unique_ptr<MfDecoder> create(const AVStream *stream, std::string &error);

    ~MfDecoder();

    MfDecoder(const MfDecoder &) = delete;
    MfDecoder &operator=(const MfDecoder &) = delete;

    /* A null packet starts draining, as with avcodec_send_packet. Returns 0 or a
    negative AVERROR. The packet isn't unreferenced.

    Returns AVERROR(ENOTSUP) if the stream turns out to be something the decoder
    can't handle (packets without timestamps, or a profile the Windows decoder
    rejects on its first packet); unsupported_reason() then says why. */
    int send_packet(const AVPacket *packet);

    /* Returns 0 with 'image' filled, AVERROR(EAGAIN) if more packets are needed,
    or AVERROR_EOF once fully drained. */
    int receive_frame(ImageBufPtr &image);

    /* Drops every frame in flight, e.g. before a seek. */
    void flush();

    /* The decoder's output layout (NV12, P010...), for logging. */
    [[nodiscard]] std::string output_format_name() const;

    /* Whether frames are decoded on the GPU. Known once a frame is decoded. */
    [[nodiscard]] bool using_hardware() const;

    /* The GPU the decoder was given, if any. */
    [[nodiscard]] std::string adapter_name() const;

    [[nodiscard]] const std::string &unsupported_reason() const;

  private:
    struct Impl;
    explicit MfDecoder(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

} // namespace xstudio::media_reader::ffmpeg
