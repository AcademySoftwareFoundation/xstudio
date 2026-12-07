// SPDX-License-Identifier: Apache-2.0
//
// Tests for the Media Foundation decode backend (Windows only).
//
// The parity tests need H.264/HEVC clips; see media_foundation_media/README.md.
// They look in XSTUDIO_MF_TEST_MEDIA_DIR if set, else in MF_TEST_MEDIA_DIR, and
// are skipped when a clip isn't there.

#include <gtest/gtest.h>

#include <array>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include "ffmpeg_decoder.hpp"
#include "media_foundation_mode.hpp"
#include "mf_decoder.hpp"

extern "C" {
#include <libavutil/pixdesc.h>
}

using namespace xstudio;
using namespace xstudio::media_reader;
using namespace xstudio::media_reader::ffmpeg;

namespace {

// Where clips are looked for: XSTUDIO_MF_TEST_MEDIA_DIR (e.g. EncodingGuidelines'
// tests/codec_web_tests), then MF_TEST_MEDIA_DIR (generate.ps1's output).
std::string media_dir() {
    std::string dirs;
    if (const char *env = std::getenv("XSTUDIO_MF_TEST_MEDIA_DIR"))
        dirs = std::string(env) + "; ";
    return dirs + MF_TEST_MEDIA_DIR;
}

std::string clip_path(const std::string &name) {
    std::vector<std::filesystem::path> dirs;
    if (const char *env = std::getenv("XSTUDIO_MF_TEST_MEDIA_DIR"))
        dirs.emplace_back(env);
    dirs.emplace_back(MF_TEST_MEDIA_DIR);
    for (const auto &dir : dirs) {
        const auto path = dir / name;
        if (std::filesystem::exists(path))
            return path.string();
    }
    return {};
}

// Encodes of a real clip from encode_variants.ps1: XSTUDIO_MF_VARIANTS_DIR, else
// MF_VARIANTS_DIR.
std::string variants_dir() {
    if (const char *env = std::getenv("XSTUDIO_MF_VARIANTS_DIR"))
        return env;
    return MF_VARIANTS_DIR;
}

std::string variant_path(const std::string &name) {
    const auto path = std::filesystem::path(variants_dir()) / name;
    return std::filesystem::exists(path) ? path.string() : std::string();
}

#define MF_MEDIA_OR_SKIP(var, name)                                                            \
    const std::string var = clip_path(name);                                                   \
    if (var.empty())                                                                           \
    GTEST_SKIP() << name << " not found in " << media_dir()

// Sets an environment variable for the life of the object.
struct ScopedEnv {
    std::string name;
    explicit ScopedEnv(std::string n) : name(std::move(n)) { _putenv_s(name.c_str(), "1"); }
    ~ScopedEnv() { _putenv_s(name.c_str(), ""); }
};

struct Demuxer {
    AVFormatContext *ctx = nullptr;
    int video            = -1;

    explicit Demuxer(const std::string &path) {
        if (avformat_open_input(&ctx, path.c_str(), nullptr, nullptr) < 0)
            return;
        avformat_find_stream_info(ctx, nullptr);
        video = av_find_best_stream(ctx, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    }
    ~Demuxer() {
        if (ctx)
            avformat_close_input(&ctx);
    }
    [[nodiscard]] AVStream *stream() const {
        return video >= 0 ? ctx->streams[video] : nullptr;
    }
};

// A decoded picture as code values at the stream's own bit depth, planes in
// Y Cb Cr order (G B R for RGB coded streams), each at its own resolution.
struct Picture {
    int64_t pts = AV_NOPTS_VALUE;
    int width = 0, height = 0;
    std::array<int, 3> plane_width{}, plane_height{};
    std::array<std::vector<int>, 3> planes;
};

// From FFmpeg's planar output (yuv4xxp, yuv4xxp10/12, gbrp...).
Picture picture_from_avframe(const AVFrame *f) {
    const AVPixFmtDescriptor *d = av_pix_fmt_desc_get(AVPixelFormat(f->format));
    Picture p;
    p.pts          = f->pts != AV_NOPTS_VALUE ? f->pts : f->best_effort_timestamp;
    p.width        = f->width;
    p.height       = f->height;
    const bool rgb = d->flags & AV_PIX_FMT_FLAG_RGB;
    for (int c = 0; c < 3; ++c) {
        // gbrp stores G, B, R in planes 0, 1, 2, which is the order we want (its
        // descriptor lists the components as R, G, B, so go by plane).
        const int plane      = rgb ? c : d->comp[c].plane;
        const bool is_chroma = !rgb && c > 0;
        const int w       = is_chroma ? AV_CEIL_RSHIFT(f->width, d->log2_chroma_w) : f->width;
        const int h       = is_chroma ? AV_CEIL_RSHIFT(f->height, d->log2_chroma_h) : f->height;
        const int bytes   = d->comp[c].depth > 8 ? 2 : 1;
        p.plane_width[c]  = w;
        p.plane_height[c] = h;
        p.planes[c].resize(size_t(w) * h);
        for (int y = 0; y < h; ++y) {
            const uint8_t *row = f->data[plane] + ptrdiff_t(y) * f->linesize[plane];
            for (int x = 0; x < w; ++x)
                p.planes[c][size_t(y) * w + x] =
                    bytes == 1 ? row[x] : reinterpret_cast<const uint16_t *>(row)[x];
        }
    }
    return p;
}

// From MfDecoder's biplanar output.
Picture picture_from_mf(const ImageBufPtr &img) {
    const auto &params   = img->shader_params();
    const auto &metadata = img->metadata();
    Picture p;
    p.pts               = metadata.value("pts", int64_t(AV_NOPTS_VALUE));
    p.width             = img->image_size_in_pixels().x;
    p.height            = img->image_size_in_pixels().y;
    const int bits      = params.value("sample_bits", 8);
    const int bytes     = bits == 8 ? 1 : 2;
    const bool half_x   = params.value("half_scale_uvx", false);
    const bool half_y   = params.value("half_scale_uvy", false);
    const auto *base    = reinterpret_cast<const uint8_t *>(img->buffer());
    const auto *y_plane = base + params.value("y_plane_bytes_offset", size_t(0));
    const auto *c_plane = base + params.value("crcb_plane_bytes_offset", size_t(0));
    const int ys        = params.value("y_linesize", 0);
    const int cs        = params.value("crcb_linesize", 0);
    auto read           = [&](const uint8_t *q) {
        if (bytes == 1)
            return int(*q);
        const int v = *reinterpret_cast<const uint16_t *>(q);
        return bits == 10 ? v >> 6 : v;
    };

    const int cw   = half_x ? (p.width + 1) / 2 : p.width;
    const int ch   = half_y ? (p.height + 1) / 2 : p.height;
    p.plane_width  = {p.width, cw, cw};
    p.plane_height = {p.height, ch, ch};
    p.planes[0].resize(size_t(p.width) * p.height);
    p.planes[1].resize(size_t(cw) * ch);
    p.planes[2].resize(size_t(cw) * ch);
    for (int y = 0; y < p.height; ++y)
        for (int x = 0; x < p.width; ++x)
            p.planes[0][size_t(y) * p.width + x] = read(y_plane + size_t(y) * ys + x * bytes);
    for (int y = 0; y < ch; ++y)
        for (int x = 0; x < cw; ++x) {
            const uint8_t *q                = c_plane + size_t(y) * cs + x * 2 * bytes;
            p.planes[1][size_t(y) * cw + x] = read(q);
            p.planes[2][size_t(y) * cw + x] = read(q + bytes);
        }
    return p;
}

// From an image the reader decoded with FFmpeg's decoder (planar Y, U, V, as
// set up for the FFmpeg shader), when that format is one the shader reads directly.
Picture picture_from_planar(const ImageBufPtr &img) {
    const auto &params = img->shader_params();
    Picture p;
    p.width               = img->image_size_in_pixels().x;
    p.height              = img->image_size_in_pixels().y;
    const int bits        = params.value("bits_per_channel", 8);
    const int bytes       = bits > 8 ? 2 : 1;
    const int cw          = params.value("half_scale_uvx", 0) ? (p.width + 1) / 2 : p.width;
    const int ch          = params.value("half_scale_uvy", 0) ? (p.height + 1) / 2 : p.height;
    const auto *base      = reinterpret_cast<const uint8_t *>(img->buffer());
    const char *offsets[] = {
        "y_plane_bytes_offset", "u_plane_bytes_offset", "v_plane_bytes_offset"};
    const char *strides[] = {"y_linesize", "u_linesize", "v_linesize"};
    p.plane_width         = {p.width, cw, cw};
    p.plane_height        = {p.height, ch, ch};
    for (int c = 0; c < 3; ++c) {
        const auto *plane = base + params.value(offsets[c], size_t(0));
        const int stride  = params.value(strides[c], 0);
        p.planes[c].resize(size_t(p.plane_width[c]) * p.plane_height[c]);
        for (int y = 0; y < p.plane_height[c]; ++y) {
            const uint8_t *row = plane + size_t(y) * stride;
            for (int x = 0; x < p.plane_width[c]; ++x)
                p.planes[c][size_t(y) * p.plane_width[c] + x] =
                    bytes == 1 ? row[x] : reinterpret_cast<const uint16_t *>(row)[x];
        }
    }
    return p;
}

// Largest code value difference, or -1 if the layouts differ.
int max_difference(const Picture &a, const Picture &b) {
    if (a.width != b.width || a.height != b.height || a.plane_width != b.plane_width ||
        a.plane_height != b.plane_height)
        return -1;
    int worst = 0;
    for (int c = 0; c < 3; ++c)
        for (size_t i = 0; i < a.planes[c].size(); ++i)
            worst = std::max(worst, std::abs(a.planes[c][i] - b.planes[c][i]));
    return worst;
}

// Every frame, decoded by FFmpeg's own decoder, by pts.
std::map<int64_t, Picture> ffmpeg_decode_all(const std::string &path) {
    std::map<int64_t, Picture> out;
    Demuxer dmx(path);
    if (!dmx.stream())
        return out;
    const AVCodec *codec = avcodec_find_decoder(dmx.stream()->codecpar->codec_id);
    AVCodecContext *ctx  = avcodec_alloc_context3(codec);
    avcodec_parameters_to_context(ctx, dmx.stream()->codecpar);
    ctx->pkt_timebase = dmx.stream()->time_base;
    if (avcodec_open2(ctx, codec, nullptr) < 0) {
        avcodec_free_context(&ctx);
        return out;
    }
    AVPacket *pkt = av_packet_alloc();
    AVFrame *frm  = av_frame_alloc();
    auto drain    = [&] {
        while (avcodec_receive_frame(ctx, frm) == 0) {
            auto p = picture_from_avframe(frm);
            out.emplace(p.pts, std::move(p));
        }
    };
    while (av_read_frame(dmx.ctx, pkt) >= 0) {
        if (pkt->stream_index == dmx.video) {
            avcodec_send_packet(ctx, pkt);
            drain();
        }
        av_packet_unref(pkt);
    }
    avcodec_send_packet(ctx, nullptr);
    drain();
    av_frame_free(&frm);
    av_packet_free(&pkt);
    avcodec_free_context(&ctx);
    return out;
}

struct MfResult {
    std::vector<Picture> pictures; // in output order
    std::string format;
    bool hardware = false;
    std::string error;
};

// Decodes 'path' with MfDecoder. If 'seek_to' is set, decodes 'first' packets,
// then flushes and seeks back to the keyframe at or before 'seek_to' seconds,
// and keeps only the frames decoded after the seek.
MfResult mf_decode_all(const std::string &path, double seek_to = -1.0, int first = 0) {
    MfResult r;
    Demuxer dmx(path);
    if (!dmx.stream()) {
        r.error = "could not open";
        return r;
    }
    auto dec = MfDecoder::create(dmx.stream(), r.error);
    if (!dec)
        return r;

    AVPacket *pkt = av_packet_alloc();
    ImageBufPtr img;
    auto drain = [&] {
        int ret;
        while ((ret = dec->receive_frame(img)) == 0)
            r.pictures.push_back(picture_from_mf(img));
        return ret;
    };

    int sent = 0;
    while (av_read_frame(dmx.ctx, pkt) >= 0) {
        if (pkt->stream_index == dmx.video) {
            const int ret = dec->send_packet(pkt);
            if (ret < 0) {
                r.error = "send_packet failed: " + std::to_string(ret) + " " +
                          dec->unsupported_reason();
                av_packet_unref(pkt);
                break;
            }
            drain();
            if (seek_to >= 0.0 && ++sent == first) {
                dec->flush();
                r.pictures.clear();
                const auto ts = int64_t(seek_to / av_q2d(dmx.stream()->time_base));
                av_seek_frame(dmx.ctx, dmx.video, ts, AVSEEK_FLAG_BACKWARD);
                seek_to = -1.0;
            }
        }
        av_packet_unref(pkt);
    }
    dec->send_packet(nullptr);
    if (drain() != AVERROR_EOF && r.error.empty())
        r.error = "drain didn't end with EOF";
    av_packet_free(&pkt);
    r.format   = dec->output_format_name();
    r.hardware = dec->using_hardware();
    return r;
}

// Frames in presentation order, one at a time, from FFmpeg's own decoder.
class FFmpegSource {
  public:
    explicit FFmpegSource(const std::string &path) : dmx_(path) {
        if (!dmx_.stream())
            return;
        const AVCodec *codec = avcodec_find_decoder(dmx_.stream()->codecpar->codec_id);
        ctx_                 = avcodec_alloc_context3(codec);
        avcodec_parameters_to_context(ctx_, dmx_.stream()->codecpar);
        ctx_->pkt_timebase = dmx_.stream()->time_base;
        ctx_->thread_count = 0; // as many as there are cores
        if (avcodec_open2(ctx_, codec, nullptr) < 0)
            avcodec_free_context(&ctx_);
        pkt_ = av_packet_alloc();
        frm_ = av_frame_alloc();
    }
    ~FFmpegSource() {
        av_frame_free(&frm_);
        av_packet_free(&pkt_);
        avcodec_free_context(&ctx_);
    }
    [[nodiscard]] bool ok() const { return ctx_ != nullptr; }

    // With 'convert' false only the pts is filled in, which is much cheaper.
    bool next(Picture &out, const bool convert = true) {
        while (ctx_) {
            if (avcodec_receive_frame(ctx_, frm_) == 0) {
                if (convert) {
                    out = picture_from_avframe(frm_);
                } else {
                    out = Picture();
                    out.pts =
                        frm_->pts != AV_NOPTS_VALUE ? frm_->pts : frm_->best_effort_timestamp;
                }
                return true;
            }
            if (flushed_)
                return false;
            if (av_read_frame(dmx_.ctx, pkt_) < 0) {
                avcodec_send_packet(ctx_, nullptr);
                flushed_ = true;
                continue;
            }
            if (pkt_->stream_index == dmx_.video)
                avcodec_send_packet(ctx_, pkt_);
            av_packet_unref(pkt_);
        }
        return false;
    }

  private:
    Demuxer dmx_;
    AVCodecContext *ctx_ = nullptr;
    AVPacket *pkt_       = nullptr;
    AVFrame *frm_        = nullptr;
    bool flushed_        = false;
};

// Frames in presentation order, one at a time, from MfDecoder.
class MfSource {
  public:
    explicit MfSource(const std::string &path) : dmx_(path) {
        if (!dmx_.stream()) {
            error = "could not open";
            return;
        }
        dec_ = MfDecoder::create(dmx_.stream(), error);
        pkt_ = av_packet_alloc();
    }
    ~MfSource() { av_packet_free(&pkt_); }
    [[nodiscard]] bool ok() const { return bool(dec_); }
    [[nodiscard]] MfDecoder &decoder() { return *dec_; }

    bool next(Picture &out, const bool convert = true) {
        while (dec_) {
            ImageBufPtr img;
            const int ret = dec_->receive_frame(img);
            if (ret == 0) {
                if (first_metadata.empty())
                    first_metadata = img->metadata();
                if (convert) {
                    out = picture_from_mf(img);
                } else {
                    out     = Picture();
                    out.pts = img->metadata().value("pts", int64_t(AV_NOPTS_VALUE));
                }
                return true;
            }
            if (ret == AVERROR_EOF)
                return false;
            if (ret != AVERROR(EAGAIN)) {
                error = "receive_frame failed: " + std::to_string(ret);
                return false;
            }
            if (av_read_frame(dmx_.ctx, pkt_) < 0) {
                dec_->send_packet(nullptr);
                continue;
            }
            if (pkt_->stream_index == dmx_.video) {
                const int sent = dec_->send_packet(pkt_);
                if (sent < 0) {
                    error = "send_packet failed: " + std::to_string(sent) + " " +
                            dec_->unsupported_reason();
                    av_packet_unref(pkt_);
                    return false;
                }
            }
            av_packet_unref(pkt_);
        }
        return false;
    }

    std::string error;
    utility::JsonStore first_metadata;

  private:
    Demuxer dmx_;
    std::unique_ptr<MfDecoder> dec_;
    AVPacket *pkt_ = nullptr;
};

// Every frame decoded by Media Foundation matches FFmpeg's decoder exactly, in
// the same (presentation) order. Decodes both side by side, so memory stays flat
// however long the clip. Every frame is decoded and its timestamp checked; the
// pixels of every 'compare_every'th one are compared. Returns the first frame's
// metadata.
utility::JsonStore
expect_parity(const std::string &path, const bool gpu, const int compare_every = 1) {
    std::unique_ptr<ScopedEnv> no_gpu;
    if (!gpu)
        no_gpu = std::make_unique<ScopedEnv>("XSTUDIO_MEDIA_FOUNDATION_NO_GPU");

    FFmpegSource reference(path);
    MfSource mf(path);
    EXPECT_TRUE(reference.ok());
    EXPECT_TRUE(mf.ok()) << mf.error;
    if (!reference.ok() || !mf.ok())
        return {};

    int frames = 0;
    Picture a, b;
    int64_t last_pts = INT64_MIN;
    for (;;) {
        const bool compare  = frames % compare_every == 0;
        const bool have_mf  = mf.next(a, compare);
        const bool have_ref = reference.next(b, compare);
        if (!have_mf || !have_ref) {
            EXPECT_TRUE(mf.error.empty()) << mf.error;
            EXPECT_EQ(have_mf, have_ref)
                << "Media Foundation gave " << (have_mf ? "more" : "fewer")
                << " frames than FFmpeg (" << frames << " matched)";
            break;
        }
        EXPECT_GT(a.pts, last_pts) << "frames out of presentation order";
        last_pts = a.pts;
        EXPECT_EQ(a.pts, b.pts) << "at frame " << frames;
        const int diff = compare ? max_difference(a, b) : 0;
        EXPECT_EQ(diff, 0) << "at frame " << frames << ", pts " << a.pts;
        if (diff != 0 || a.pts != b.pts)
            break;
        ++frames;
    }
    if (!gpu)
        EXPECT_FALSE(mf.decoder().using_hardware());
    std::cout << "    " << std::filesystem::path(path).filename().string() << ": "
              << mf.decoder().output_format_name() << " on the "
              << (mf.decoder().using_hardware() ? "GPU" : "CPU") << ", " << frames
              << " frames\n";
    return mf.first_metadata;
}

const char *k_parity_clips[] = {
    // Multi-frame, with B-frames (generate.ps1)
    "mf_h264_bframes.mp4",
    "mf_hevc_opengop.mp4",
    "mf_hevc_422_bframes.mp4",
    "mf_hevc_main10.mp4",
    // Single frames covering every format (EncodingGuidelines codec_web_tests)
    "test420-test_8_420-libx264.mp4",
    "test420-test_8_420-libx265.mp4",
    "test420-test_10_420-libx265.mp4",
    "test422-test_8_422-libx265.mp4",
    "test422-test_10_422-libx265.mp4",
    "test444-test_8_444-libx265.mp4",
    "test444-test_10_444-libx265.mp4",
    "testrgb-test_8_rgb-libx265.mp4",
    "testrgb-test_10_rgb-libx265.mp4",
};

} // namespace

TEST(MediaFoundationMode, ParsesPreferenceValues) {
    EXPECT_EQ(media_foundation_mode_from_string("off"), MediaFoundationMode::Off);
    EXPECT_EQ(media_foundation_mode_from_string("prefer"), MediaFoundationMode::Prefer);
    EXPECT_EQ(media_foundation_mode_from_string("only"), MediaFoundationMode::Only);
    EXPECT_EQ(media_foundation_mode_from_string(""), MediaFoundationMode::Prefer);
    for (auto mode :
         {MediaFoundationMode::Off, MediaFoundationMode::Prefer, MediaFoundationMode::Only})
        EXPECT_EQ(media_foundation_mode_from_string(to_string(mode)), mode);
}

TEST(MfDecoder, Eligibility) {
    const std::pair<const char *, bool> cases[] = {
        {"test420-test_8_420-libx264.mp4", true},
        {"test420-test_10_420-libx264.mp4", false}, // H.264 is 8 bit 4:2:0 only
        {"test422-test_8_422-libx264.mp4", false},
        {"test444-test_8_444-libx264.mp4", false},
        {"test420-test_8_420-libx265.mp4", true},
        {"test422-test_10_422-libx265.mp4", true},
        {"test444-test_10_444-libx265.mp4", true},
        {"test420-test_12_420-libx265.mp4", false}, // HEVC up to 10 bits
        {"test420-test_8_420-vp9.mp4", false},
    };
    int checked = 0;
    for (const auto &[name, expected] : cases) {
        const auto path = clip_path(name);
        if (path.empty())
            continue;
        Demuxer dmx(path);
        ASSERT_TRUE(dmx.stream()) << name;
        std::string reason;
        EXPECT_EQ(MfDecoder::eligible(dmx.stream(), reason), expected)
            << name << ": " << reason;
        ++checked;
    }
    if (!checked)
        GTEST_SKIP() << "no test media in " << media_dir();
}

TEST(MfDecoder, MatchesFFmpegOnGpu) {
    int checked = 0;
    for (const char *name : k_parity_clips) {
        const auto path = clip_path(name);
        if (path.empty())
            continue;
        SCOPED_TRACE(name);
        expect_parity(path, true);
        ++checked;
    }
    if (!checked)
        GTEST_SKIP() << "no test media in " << media_dir();
}

// Every decoder uses one shared D3D11 device. xstudio decodes on several
// reader threads, so decode the multi-frame clips on several threads at once
// (two decoders per clip) and check every picture still matches FFmpeg.
TEST(MfDecoder, ConcurrentDecodersShareTheGpu) {
    std::vector<std::string> paths;
    for (const char *name :
         {"mf_h264_bframes.mp4",
          "mf_hevc_opengop.mp4",
          "mf_hevc_422_bframes.mp4",
          "mf_hevc_main10.mp4"}) {
        const auto path = clip_path(name);
        if (!path.empty())
            paths.push_back(path);
    }
    if (paths.empty())
        GTEST_SKIP() << "no multi-frame test media in " << media_dir();

    std::vector<std::map<int64_t, Picture>> references;
    for (const auto &path : paths)
        references.push_back(ffmpeg_decode_all(path));

    constexpr int per_clip = 2;
    std::vector<MfResult> results(paths.size() * per_clip);
    std::vector<std::thread> threads;
    for (size_t i = 0; i < results.size(); ++i)
        threads.emplace_back(
            [&results, &paths, i] { results[i] = mf_decode_all(paths[i / per_clip]); });
    for (auto &t : threads)
        t.join();

    for (size_t i = 0; i < results.size(); ++i) {
        const auto &r   = results[i];
        const auto &ref = references[i / per_clip];
        SCOPED_TRACE(
            std::filesystem::path(paths[i / per_clip]).filename().string() + " decoder " +
            std::to_string(i % per_clip));
        ASSERT_TRUE(r.error.empty()) << r.error;
        EXPECT_TRUE(r.hardware);
        ASSERT_EQ(r.pictures.size(), ref.size());
        for (const auto &picture : r.pictures) {
            const auto it = ref.find(picture.pts);
            ASSERT_NE(it, ref.end()) << "pts " << picture.pts;
            EXPECT_EQ(max_difference(picture, it->second), 0) << "pts " << picture.pts;
        }
    }
}

TEST(MfDecoder, MatchesFFmpegOnCpu) {
    int checked = 0;
    for (const char *name : k_parity_clips) {
        const auto path = clip_path(name);
        if (path.empty())
            continue;
        SCOPED_TRACE(name);
        expect_parity(path, false);
        ++checked;
    }
    if (!checked)
        GTEST_SKIP() << "no test media in " << media_dir();
}

// After a flush and a seek, decoding picks up again and matches FFmpeg.
TEST(MfDecoder, FlushAndSeek) {
    int checked = 0;
    for (const char *name :
         {"mf_h264_bframes.mp4", "mf_hevc_opengop.mp4", "mf_hevc_main10.mp4"}) {
        const auto path = clip_path(name);
        if (path.empty())
            continue;
        SCOPED_TRACE(name);
        const auto reference = ffmpeg_decode_all(path);
        ASSERT_FALSE(reference.empty());
        const double duration =
            double(std::prev(reference.end())->first - reference.begin()->first);
        Demuxer dmx(path);
        const double seconds = duration * av_q2d(dmx.stream()->time_base) / 2.0;

        const auto mf = mf_decode_all(path, seconds, 10);
        ASSERT_TRUE(mf.error.empty()) << mf.error;
        ASSERT_FALSE(mf.pictures.empty());
        for (const auto &p : mf.pictures) {
            auto it = reference.find(p.pts);
            ASSERT_NE(it, reference.end()) << "no reference frame with pts " << p.pts;
            ASSERT_EQ(max_difference(p, it->second), 0) << "at pts " << p.pts;
        }
        ++checked;
    }
    if (!checked)
        GTEST_SKIP() << "no multi-frame test media in " << media_dir();
}

TEST(MfDecoder, ForcedFailure) {
    MF_MEDIA_OR_SKIP(path, "test420-test_8_420-libx264.mp4");
    ScopedEnv fail("XSTUDIO_MEDIA_FOUNDATION_FORCE_FAILURE");
    Demuxer dmx(path);
    std::string error;
    EXPECT_FALSE(MfDecoder::create(dmx.stream(), error));
    EXPECT_NE(error.find("FORCE_FAILURE"), std::string::npos) << error;
}

// ---------------------------------------------------------------------------
// Through the reader's FFMpegDecoder, as the application uses it.

namespace {

utility::JsonStore prefs_for(const char *mode) {
    utility::JsonStore prefs;
    prefs["media_foundation"] = mode;
    return prefs;
}

ImageBufPtr reader_frame(FFMpegDecoder &decoder, const int frame) {
    ImageBufPtr buf;
    decoder.decode_video_frame(frame, buf);
    return buf;
}

bool is_media_foundation_image(const ImageBufPtr &buf) {
    return buf && buf->shader_params().contains("crcb_linesize");
}

} // namespace

TEST(MfStream, ReaderUsesMediaFoundationAndMatchesFFmpegOnRandomAccess) {
    MF_MEDIA_OR_SKIP(path, "mf_h264_bframes.mp4");
    const auto reference = ffmpeg_decode_all(path);
    ASSERT_FALSE(reference.empty());
    std::vector<int64_t> pts_in_order;
    for (const auto &r : reference)
        pts_in_order.push_back(r.first);

    FFMpegDecoder decoder(
        path,
        48000,
        utility::FrameRate(timebase::k_flicks_24fps),
        "stream 0",
        prefs_for("only"));
    const int frames = int(decoder.duration_frames());
    ASSERT_EQ(frames, int(reference.size()));

    // Forwards, backwards, jumps across GOPs and repeats.
    for (const int f :
         {0, 1, 2, frames - 1, frames / 2, 3, frames / 2 + 1, frames / 2 - 1, 0}) {
        SCOPED_TRACE(f);
        auto buf = reader_frame(decoder, f);
        ASSERT_TRUE(is_media_foundation_image(buf));
        const auto p = picture_from_mf(buf);
        EXPECT_EQ(p.pts, pts_in_order[f]);
        EXPECT_EQ(max_difference(p, reference.at(pts_in_order[f])), 0);
    }

    auto thumb = decoder.decode_thumbnail_frame(frames / 2, 128);
    ASSERT_TRUE(thumb);
    EXPECT_EQ(thumb->width(), size_t(128));
}

TEST(MfStream, IneligibleStreamsUseFFmpeg) {
    MF_MEDIA_OR_SKIP(path, "test420-test_12_420-libx265.mp4");
    FFMpegDecoder decoder(
        path,
        48000,
        utility::FrameRate(timebase::k_flicks_24fps),
        "stream 0",
        prefs_for("prefer"));
    auto buf = reader_frame(decoder, 0);
    ASSERT_TRUE(buf);
    EXPECT_FALSE(is_media_foundation_image(buf));
}

TEST(MfStream, OffUsesFFmpeg) {
    MF_MEDIA_OR_SKIP(path, "test420-test_8_420-libx264.mp4");
    FFMpegDecoder decoder(
        path,
        48000,
        utility::FrameRate(timebase::k_flicks_24fps),
        "stream 0",
        prefs_for("off"));
    auto buf = reader_frame(decoder, 0);
    ASSERT_TRUE(buf);
    EXPECT_FALSE(is_media_foundation_image(buf));
}

TEST(MfStream, CreationFailureFallsBackOrFails) {
    MF_MEDIA_OR_SKIP(path, "test420-test_8_420-libx264.mp4");
    ScopedEnv fail("XSTUDIO_MEDIA_FOUNDATION_FORCE_FAILURE");
    {
        FFMpegDecoder decoder(
            path,
            48000,
            utility::FrameRate(timebase::k_flicks_24fps),
            "stream 0",
            prefs_for("prefer"));
        auto buf = reader_frame(decoder, 0);
        ASSERT_TRUE(buf);
        EXPECT_FALSE(is_media_foundation_image(buf));
    }
    {
        FFMpegDecoder decoder(
            path,
            48000,
            utility::FrameRate(timebase::k_flicks_24fps),
            "stream 0",
            prefs_for("only"));
        ImageBufPtr buf;
        EXPECT_ANY_THROW(decoder.decode_video_frame(0, buf));
    }
}

// Raw Annex B streams have no timestamps, which Media Foundation output is
// matched on: 'prefer' hands them to FFmpeg on the first packet, 'only' fails.
TEST(MfStream, StreamWithoutTimestampsFallsBackOrFails) {
    MF_MEDIA_OR_SKIP(path, "mf_h264_annexb.h264");
    {
        FFMpegDecoder decoder(
            path,
            48000,
            utility::FrameRate(timebase::k_flicks_24fps),
            "stream 0",
            prefs_for("prefer"));
        auto buf = reader_frame(decoder, 5);
        ASSERT_TRUE(buf);
        EXPECT_FALSE(is_media_foundation_image(buf));
    }
    {
        FFMpegDecoder decoder(
            path,
            48000,
            utility::FrameRate(timebase::k_flicks_24fps),
            "stream 0",
            prefs_for("only"));
        ImageBufPtr buf;
        EXPECT_ANY_THROW(decoder.decode_video_frame(5, buf));
    }
}

// ---------------------------------------------------------------------------
// Real content: encode_variants.ps1's H.264 and HEVC encodes of an HDR10 master
// (BT.2020, PQ).

TEST(MfVariants, MatchFFmpegAndCarryHdrColour) {
    // GPU and CPU for the most common delivery format; GPU for the rest, which
    // are long at UHD.
    // Pixels of every 8th frame on the full length clips; all are still decoded.
    const std::tuple<const char *, bool, int> clips[] = {
        {"sl_hevc_main10_uhd.mp4", true, 1},
        {"sl_hevc_main10_uhd.mov", false, 1},
        {"sl_hevc_main10_uhd_nvenc.mp4", false, 1},
        {"sl_hevc_main_uhd.mp4", false, 1},
        {"sl_hevc_422_10bit_uhd.mp4", false, 1},
        {"sl_hevc_444_10bit_uhd.mp4", false, 1},
        {"sl_h264_uhd.mp4", false, 1},
        {"sl_h264_hd_full.mp4", false, 8},
        {"sl_hevc_main10_hd_full.mp4", false, 8},
    };
    int checked = 0;
    for (const auto &[name, also_cpu, compare_every] : clips) {
        const auto path = variant_path(name);
        if (path.empty())
            continue;
        SCOPED_TRACE(name);
        for (const bool gpu : {true, false}) {
            if (!gpu && !also_cpu)
                continue;
            const auto metadata = expect_parity(path, gpu, compare_every);
            if (metadata.is_null() || metadata.empty())
                continue; // decoding failed, already reported
            EXPECT_EQ(metadata.value("color_space", ""), "bt2020");
            EXPECT_EQ(metadata.value("color_trc", 0), int(AVCOL_TRC_SMPTE2084));
            EXPECT_EQ(metadata.value("color_primaries", 0), int(AVCOL_PRI_BT2020));
            EXPECT_FALSE(metadata.value("full_range", true));
        }
        ++checked;
    }
    if (!checked)
        GTEST_SKIP() << "no variants in " << variants_dir() << " - run encode_variants.ps1";
}

TEST(MfVariants, UndecodableVariantsUseFFmpeg) {
    int checked = 0;
    for (const char *name : {"sl_hevc_main12_uhd.mp4", "sl_h264_10bit_uhd.mp4"}) {
        const auto path = variant_path(name);
        if (path.empty())
            continue;
        SCOPED_TRACE(name);
        Demuxer dmx(path);
        std::string reason;
        EXPECT_FALSE(MfDecoder::eligible(dmx.stream(), reason));
        FFMpegDecoder decoder(
            path,
            48000,
            utility::FrameRate(timebase::k_flicks_24fps),
            "stream 0",
            prefs_for("prefer"));
        auto buf = reader_frame(decoder, 30);
        ASSERT_TRUE(buf);
        EXPECT_FALSE(is_media_foundation_image(buf));
        ++checked;
    }
    if (!checked)
        GTEST_SKIP() << "no variants in " << variants_dir() << " - run encode_variants.ps1";
}

// Random access through the reader on a long clip: jumps across the whole clip,
// compared with FFmpeg reading the same frames.
TEST(MfVariants, ReaderRandomAccessOnLongClip) {
    const auto path = variant_path("sl_hevc_main10_hd_full.mp4");
    if (path.empty())
        GTEST_SKIP() << "sl_hevc_main10_hd_full.mp4 not in " << variants_dir();

    FFMpegDecoder mf(
        path,
        48000,
        utility::FrameRate(timebase::k_flicks_24fps),
        "stream 0",
        prefs_for("only"));
    FFMpegDecoder ff(
        path,
        48000,
        utility::FrameRate(timebase::k_flicks_24fps),
        "stream 0",
        prefs_for("off"));
    const int frames = int(mf.duration_frames());
    ASSERT_GT(frames, 1000);
    ASSERT_EQ(frames, int(ff.duration_frames()));

    for (const int f :
         {0,
          frames - 1,
          frames / 2,
          1,
          frames / 3,
          frames / 3 + 1,
          frames / 3 + 47,
          frames / 3 - 1,
          2 * frames / 3,
          100,
          101,
          102,
          99,
          frames - 2}) {
        SCOPED_TRACE(f);
        auto a = reader_frame(mf, f);
        auto b = reader_frame(ff, f);
        ASSERT_TRUE(is_media_foundation_image(a));
        ASSERT_TRUE(b && !is_media_foundation_image(b));
        EXPECT_EQ(a->decoder_frame_number(), b->decoder_frame_number());
        EXPECT_NEAR(a->display_timestamp_seconds(), b->display_timestamp_seconds(), 1e-6);
        EXPECT_EQ(max_difference(picture_from_mf(a), picture_from_planar(b)), 0);
    }
}
