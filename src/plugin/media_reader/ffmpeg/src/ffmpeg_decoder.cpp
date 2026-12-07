// SPDX-License-Identifier: Apache-2.0
#include <iostream>


#include "ffmpeg_decoder.hpp"
#include "xstudio/media/media_error.hpp"

#ifdef XSTUDIO_HAS_VIDEOTOOLBOX
#include "ffmpeg_stream_videotoolbox.hpp"
#include "videotoolbox_mode.hpp"
#endif

#ifdef XSTUDIO_HAS_MEDIA_FOUNDATION
#include "ffmpeg_stream_media_foundation.hpp"
#include "media_foundation_mode.hpp"
#endif

#ifdef __GNUC__ // Check if GCC compiler is being used
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#endif

#define MIN_SEEK_FORWARD_FRAMES 16

using namespace xstudio::media_reader::ffmpeg;
using namespace xstudio;

namespace {
std::string make_stream_id(const int stream_index) {
    return fmt::format("stream {}", stream_index);
}
} // namespace


// more than 16 decode threads feels excessive. We also want to have, say, 2 fewer threads than
// the hardware implementation can run concurrently so that there is some headroom for the rest
// of the application.
int FFMpegDecoder::ffmpeg_threads =
    std::min(std::max(4, int(std::thread::hardware_concurrency()) - 2), 16);

FFMpegDecoder::FFMpegDecoder(
    std::string path,
    const int soundcard_sample_rate,
    const utility::FrameRate default_rate,
    std::string stream_id,
    const utility::JsonStore &prefs,
    const bool force_default_rate
)
    : movie_file_path_(std::move(path)),
      last_requested_frame_(-100),
      last_decoded_frame_(-100),
      avc_packet_(nullptr),
      av_format_ctx_(nullptr),
      soundcard_sample_rate_(soundcard_sample_rate),
      stream_id_(std::move(stream_id)),
      default_rate_(default_rate),
      prefs_(prefs),
      force_default_rate_(force_default_rate)

{
    open_handles();
}

FFMpegDecoder::~FFMpegDecoder() { close_handles(); }

int FFMpegDecoder::get_best_video_stream(const int related_stream) {
    return av_find_best_stream(av_format_ctx_, AVMEDIA_TYPE_VIDEO, -1, related_stream, nullptr, 0);
}
int FFMpegDecoder::get_best_audio_stream(const int related_stream) {
    return av_find_best_stream(av_format_ctx_, AVMEDIA_TYPE_AUDIO, -1, related_stream, nullptr, 0);
}

void FFMpegDecoder::open_handles() {

    if (not avc_packet_) {
        avc_packet_ = av_packet_alloc();
    }

    AVC_CHECK_THROW(
        avformat_open_input(&av_format_ctx_, movie_file_path_.c_str(), nullptr, nullptr),
        "avformat_open_input");
    AVC_CHECK_THROW(
        avformat_find_stream_info(av_format_ctx_, nullptr), "avformat_find_stream_info");

    av_format_ctx_->flags |= AVFMT_FLAG_GENPTS;
    // Find all of the video / data streams inside the file
    for (int i = 0; i < (int)av_format_ctx_->nb_streams; i++) {
        try {
#ifdef XSTUDIO_HAS_VIDEOTOOLBOX
            auto vt_mode = videotoolbox_mode_from_string(prefs_.value("videotoolbox", "Off"));
            if (av_format_ctx_->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO &&
                vt_mode != VideoToolboxMode::Off) {
                auto videotoolbox_stream = std::make_shared<FFMpegStreamVideoToolbox>(
                    av_format_ctx_,
                    av_format_ctx_->streams[i],
                    i,
                    ffmpeg_threads,
                    movie_file_path_,
                    vt_mode);

                if (videotoolbox_stream->available() ||
                    (vt_mode == VideoToolboxMode::Only &&
                     videotoolbox_stream->eligible()) ||
                    !avcodec_find_decoder(
                        av_format_ctx_->streams[i]->codecpar->codec_id)) {
                    streams_[i] = videotoolbox_stream;
                    continue;
                }
            }
#endif
#ifdef XSTUDIO_HAS_MEDIA_FOUNDATION
            const auto mf_mode =
                media_foundation_mode_from_string(prefs_.value("media_foundation", "off"));
            if (av_format_ctx_->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO &&
                mf_mode != MediaFoundationMode::Off) {
                auto mf_stream = std::make_shared<FFMpegStreamMediaFoundation>(
                    av_format_ctx_,
                    av_format_ctx_->streams[i],
                    i,
                    ffmpeg_threads,
                    movie_file_path_,
                    mf_mode);

                if (mf_stream->available() ||
                    (mf_mode == MediaFoundationMode::Only && mf_stream->eligible()) ||
                    !avcodec_find_decoder(av_format_ctx_->streams[i]->codecpar->codec_id)) {
                    streams_[i] = mf_stream;
                    continue;
                }
            }
#endif

            streams_[i] = std::make_shared<FFMpegStream>(
                av_format_ctx_, av_format_ctx_->streams[i], i, ffmpeg_threads, movie_file_path_);
        } catch ([[maybe_unused]] const std::exception &e) {
        }
    }

    calc_duration_frames();

    // now remove streams that we aren't interested in
    exclude_unwanted_streams();
}

void FFMpegDecoder::calc_duration_frames() {

    // if we aren't loading a specific (known) stream, we load all streams to get
    // the details on the source. We also try and find out which video and/or
    // audio tracks are the 'best'
    int best_video_stream =
        stream_id_.empty()
            ? av_find_best_stream(av_format_ctx_, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0)
            : -1;

    int best_audio_stream =
        stream_id_.empty()
            ? av_find_best_stream(av_format_ctx_, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0)
            : -1;

    StreamPtr primary_video_stream;
    StreamPtr primary_audio_stream;

    for (auto &s : streams_) {
        auto &stream = s.second;
        if (stream->stream_type() == VIDEO_STREAM && !primary_video_stream) {
            if (best_video_stream == -1 || stream->stream_index() == best_video_stream) {
                primary_video_stream = stream;
            }
        } else if (stream->stream_type() == AUDIO_STREAM && !primary_audio_stream) {
            if (best_audio_stream == -1 || stream->stream_index() == best_audio_stream) {
                primary_audio_stream = stream;
            }

        } else if (stream->stream_type() == TIMECODE_STREAM && !timecode_stream_) {
            timecode_stream_ = stream;
        }
    }

    if (force_default_rate_) {
        
        for (auto &stream : streams_) {
            stream.second->set_virtual_frame_rate(default_rate_);
        }

    } else if (primary_video_stream && !primary_video_stream->is_single_frame()) {

        // xSTUDIO requires that streams within a given source have the same frame rate.
        // We force other streams to have a frame rate that matches the 'primary' video
        // stream. Particulary for audio streams, which typically deliver frames at a
        // different rate to video, we then re-parcel audio samples in a sort-of pull-down
        // to match the video rate. See the note immediately below for a bit more detail.
        for (auto &stream : streams_) {

            stream.second->set_virtual_frame_rate(primary_video_stream->frame_rate());
        }

    } else if (primary_audio_stream) {

        // What's happening here is for any audio only sources we enforce a frame rate of 60fps.
        // We do this because ffmpeg doesn't usually tell us the duration of audio frames (and
        // therefore the frame rate) until we start decoding. Audio is really a 'stream' and we
        // can't even be sure that the audio frame durations are constant. Thus, we force the
        // frame rate here. During decode we resolve xSTUDIO's virtual frame number into the
        // actual position in the audio stream. Audio frames coming from ffmpeg are assigned to
        // virtual frames as accurately as possible, but there will be a mismatch between the
        // PTS (presentation time stamp - when the samples should be played) of the ffmpeg audio
        // frame and the PTS of the xSTUDIO frame. We deal this by recording the offset between
        // the ffmpeg PTS and the xSTUDIO PTS. The audio playback engine will take this into
        // account as it streams audio frames to the soundcard.
        for (auto &stream : streams_) {
            stream.second->set_virtual_frame_rate(default_rate_);
        }
    }

    duration_frames_ = 0;
    if (primary_video_stream) {

        if (primary_audio_stream && primary_video_stream->is_single_frame()) {
            // this can be the case with audio files that have a single image
            // video stream (album cover art, for example) so we fall back on
            // the audio stream duration
            duration_frames_ = primary_audio_stream->duration_frames();
        } else {
            duration_frames_ = primary_video_stream->duration_frames();
        }

    } else if (primary_audio_stream) {
        duration_frames_ = primary_audio_stream->duration_frames();
    }
}

void FFMpegDecoder::exclude_unwanted_streams() {

    if (stream_id_ != "") {
        for (auto p = streams_.begin(); p != streams_.end();) {
            if (make_stream_id(p->first) == stream_id_) {
                decode_stream_ = p->second;
                p++;
            } else {
                p = streams_.erase(p);
            }
        }
    }
}

void FFMpegDecoder::close_handles() {

    streams_.clear();

    if (av_format_ctx_) {
        avformat_close_input(&av_format_ctx_);
        av_format_ctx_ = nullptr;
    }

    if (avc_packet_) {
        av_packet_unref(avc_packet_);
        av_packet_free(&avc_packet_);
        avc_packet_ = nullptr;
    }
    decode_stream_.reset();
    timecode_stream_.reset();
}

// returns 0 if a frame was decoded. Returns AVERROR_EOF if we're at the end
// of a file, returns AVERROR(EAGAIN) if it needs more data, throws an exception
// if there are any other errors
int64_t FFMpegDecoder::decode_and_store_next_frame() {

    // does video stream have more video frames it can decode from the last
    // packet that it received?
    if (decode_stream_ && decode_stream_->receive_frame() == 0) {
        pull_buffer_from_stream(decode_stream_);
        return 0;
    }

    // try and read a frame from the stream into a packet
    int read_code = av_read_frame(av_format_ctx_, avc_packet_);

    if (read_code == AVERROR_EOF) {

        // end of file! We need to send a 'flush' packet to the
        // streams and keep decoding frames until exhausted.

        if (decode_stream_) {
            decode_stream_->send_flush_packet();
            while (decode_stream_->receive_frame() == 0) {
                pull_buffer_from_stream(decode_stream_);
            }
        }

        av_packet_unref(avc_packet_);
        return AVERROR_EOF;

    } else if (!read_code) { // frame read ok!

        if (decode_stream_ && avc_packet_->stream_index == decode_stream_->stream_index()) {
            int rx = send_packet();
            if (rx)
                AVC_CHECK_THROW(rx, "avcodec_send_packet");
            if (decode_stream_->receive_frame() == 0) {
                pull_buffer_from_stream(decode_stream_);
            }
        } else {
            av_packet_unref(avc_packet_);
        }

    } else {

        av_packet_unref(avc_packet_);
        AVC_CHECK_THROW(read_code, "av_read_frame");
    }
    return 0;
}

// returns 0 if a frame was decoded. Returns AVERROR_EOF if we're at the end
// of a file, returns AVERROR(EAGAIN) if it needs more data, throws an exception
// if there are any other errors
int64_t FFMpegDecoder::decode_next_frame() {

    // does video stream have more video frames it can decode from the last
    // packet that it received?
    if (decode_stream_ && decode_stream_->receive_frame() == 0) {
        return 0;
    }

    // try and read a frame from the stream into a packet
    int read_code = av_read_frame(av_format_ctx_, avc_packet_);

    if (read_code == AVERROR_EOF) {

        // end of file! We need to send a 'flush' packet to the
        // streams and keep decoding frames until exhausted.

        if (decode_stream_) {
            decode_stream_->send_flush_packet();
            int64_t rt = decode_stream_->receive_frame();
            while (rt == AVERROR(EAGAIN)) {
                rt = decode_stream_->receive_frame();
            }
            if (!rt)
                return 0;
        }

        return AVERROR_EOF;

    } else if (!read_code) { // frame read ok!

        if (decode_stream_ && avc_packet_->stream_index == decode_stream_->stream_index()) {
            int rx = send_packet();
            if (rx)
                AVC_CHECK_THROW(rx, "avcodec_send_packet");
            return decode_stream_->receive_frame();
        }

    } else {

        av_packet_unref(avc_packet_);
        AVC_CHECK_THROW(read_code, "av_read_frame");
    }
    return 0;
}

int FFMpegDecoder::send_packet() {
#if defined(XSTUDIO_HAS_VIDEOTOOLBOX) || defined(XSTUDIO_HAS_MEDIA_FOUNDATION)
    try {
        return decode_stream_->send_packet(avc_packet_);
    }
#ifdef XSTUDIO_HAS_VIDEOTOOLBOX
    catch (const videotoolbox_fallback_error &e) {
        return fall_back_to_ffmpeg_decoder("VideoToolbox", e.what());
    }
#endif
#ifdef XSTUDIO_HAS_MEDIA_FOUNDATION
    catch (const media_foundation_fallback_error &e) {
        return fall_back_to_ffmpeg_decoder("Media Foundation", e.what());
    }
#endif
#else
    return decode_stream_->send_packet(avc_packet_);
#endif
}

// A platform decoder found, once packets arrived, that it can't decode the
// stream: swap in FFmpeg's decoder and send it the packet instead.
int FFMpegDecoder::fall_back_to_ffmpeg_decoder(const char *backend, const char *reason) {
    const int stream_index = decode_stream_->stream_index();
    const auto frame_rate  = decode_stream_->frame_rate();
    const auto stream      = av_format_ctx_->streams[stream_index];

    spdlog::warn(
        "{}: {} can't decode this {} video ({}); using FFmpeg's decoder",
        movie_file_path_,
        backend,
        avcodec_get_name(stream->codecpar->codec_id),
        reason);

    auto software_stream = std::make_shared<FFMpegStream>(
        av_format_ctx_, stream, stream_index, ffmpeg_threads, movie_file_path_);
    software_stream->set_virtual_frame_rate(frame_rate);
    streams_[stream_index] = software_stream;
    decode_stream_         = std::move(software_stream);
    return decode_stream_->send_packet(avc_packet_);
}

xstudio::utility::Timecode FFMpegDecoder::first_frame_timecode() {
    if (!timecode_stream_) {

        // try and sniff from metadata, possibly unreliable
        // dump tags..
        if (av_format_ctx_) {
            if (av_format_ctx_->metadata) {
                AVDictionaryEntry *tag = nullptr;
                while (
                    (tag = av_dict_get(
                         av_format_ctx_->metadata, "", tag, AV_DICT_IGNORE_SUFFIX))) {
                    if (utility::to_lower(std::string(tag->key)) == "timecode") {
                        // invalid timecode string will cause an exception, which
                        // we will silently skip
                        try {
                            return xstudio::utility::Timecode(
                                tag->value,
                                (frame_rate().to_fps() ? frame_rate().to_fps() : 24.0));
                        } catch (...) {
                        }
                    }
                }
            }

            // try streams.
            for (auto &i : streams_) {
                if (i.second and i.second->tags()) {
                    AVDictionaryEntry *tag = nullptr;
                    while (
                        (tag = av_dict_get(i.second->tags(), "", tag, AV_DICT_IGNORE_SUFFIX))) {

                        if (utility::to_lower(std::string(tag->key)) == "timecode") {
                            try {
                                return xstudio::utility::Timecode(
                                    tag->value,
                                    (frame_rate().to_fps() ? frame_rate().to_fps() : 24.0));
                            } catch (...) {
                            }
                        }
                    }
                }
            }
        }

        // give up
        return xstudio::utility::Timecode(
            "00:00:00:00", (frame_rate().to_fps() ? frame_rate().to_fps() : 24.0));
    } else {

        int64_t timestamp = timecode_stream_->frame_to_pts(0);

        // avcodec_flush_buffers(timecode_stream_->codec_context_);
        std::stringstream msg;
        msg << "av_seek_frame to frame " << 0 << ", timestamp " << timestamp;

        AVC_CHECK_THROW(
            av_seek_frame(
                av_format_ctx_,
                timecode_stream_->stream_index(),
                timestamp,
                AVSEEK_FLAG_BACKWARD),
            msg.str().c_str());

        AVPacket *newPacket = av_packet_alloc();
        av_init_packet(newPacket);

        uint32_t timecodeOffset = 0;
        while (!av_read_frame(av_format_ctx_, newPacket)) {

            if (newPacket->stream_index == timecode_stream_->stream_index()) {

                for (int i = 0; i < newPacket->size; i++) {
                    int shift = (newPacket->size - 1 - i) * 8;
                    timecodeOffset += uint32_t(newPacket->data[i]) << shift;
                }
                av_packet_unref(newPacket);
                break;
            }
            av_packet_unref(newPacket);
        }
        av_packet_free(&newPacket);
        return xstudio::utility::Timecode(
            timecodeOffset, frame_rate().to_fps(), timecode_stream_->is_drop_frame_timecode());
    }
}


void FFMpegDecoder::decode_audio_frame(
    const int64_t frame_num,
    AudioBufPtr &audio_buffer,
    std::vector<unsigned int> /*stream_indeces*/
) {

    try {

        requested_decode_frame_ = frame_num;

        decoding_backwards_ = (last_requested_frame_ - frame_num) == 1 ||
                              (last_requested_frame_ - frame_num) == 2;

        if (have_audio(frame_num)) {
            // we've already decoded this audio frame but not used it
            audio_buffer          = get_audio_frame_and_release_from_mini_cache(frame_num);
            last_requested_frame_ = frame_num;
            return;
        }

        if (decode_stream_->stream_type() != AUDIO_STREAM)
            throw std::runtime_error(
                fmt::format(
                    "Stream is not audio {} {} {}",
                    decode_stream_->stream_index(),
                    static_cast<int>(decode_stream_->stream_type()),
                    movie_file_path_));

        if (last_decoded_frame_ != (frame_num - 1)) {
            do_seek(frame_num);
        }

        // this is the decode loop, we keep going until we have decoded the frame
        // that we want.
        while (last_decoded_frame_ <= frame_num) {

            // decoding of any and all streams happens in this call, and if
            // we get a complete video or audio frame it is also stored within
            // this function
            if (decode_and_store_next_frame() == AVERROR_EOF) {
                break;
            }
        }

        // re-check if we have the frame we want
        if (have_audio(frame_num)) {
            audio_buffer = get_audio_frame_and_release_from_mini_cache(frame_num);
            empty_mini_caches(frame_num);
            last_requested_frame_ = frame_num;
        } else {
            last_requested_frame_ = -100;
        }

    } catch ([[maybe_unused]] std::exception &e) {

        // some error has occurred ... force a fresh seek on next try
        last_requested_frame_ = -100;
        fflush(stderr);
        throw;
    }
}

void FFMpegDecoder::decode_video_frame(
    const int64_t frame_num,
    ImageBufPtr &image_buffer,
    std::vector<unsigned int> /*stream_indeces*/
) {

    try {

        if (!decode_stream_) {
            throw std::runtime_error("No decode stream.");
        }

        if (decode_stream_ && decode_stream_->is_attached_pic()) {
            image_buffer = decode_stream_->attached_pic();
            return;
        }

        requested_decode_frame_ = frame_num;

        decoding_backwards_ = (last_requested_frame_ - frame_num) == 1 ||
                              (last_requested_frame_ - frame_num) == 2;

        if (have_video(frame_num)) {
            // we've already decoded this video frame but not used it
            image_buffer          = get_frame_and_release_from_mini_cache(frame_num);
            last_requested_frame_ = frame_num;
            return;
        }

        if (decode_stream_ && decode_stream_->is_single_frame()) {

            // single image source like a JPEG. xstudio might say frame_num = 100 but
            // ffmpeg thinks its frame zero (and video length = 1 frame). This is because
            // for frame based sources that are decoded by FFMPEG, we do not treat the
            // sequence of files as a single stream for ffmpeg to decode but instead
            // each individual file will create an FFMpegDecoder instance referencing
            // that one file.
            requested_decode_frame_ = 0;
            while (decode_next_frame() != AVERROR_EOF) {
            }
            image_buffer = decode_stream_->get_ffmpeg_frame_as_xstudio_image();
            return;
        }

        if (decode_stream_->stream_type() != VIDEO_STREAM)
            throw std::runtime_error(
                fmt::format(
                    "Stream is not video {} {} {}",
                    decode_stream_->stream_index(),
                    static_cast<int>(decode_stream_->stream_type()),
                    movie_file_path_));

        if (last_decoded_frame_ != (frame_num - 1)) {
            do_seek(frame_num);
        }

        // this is the decode loop, we keep going until we have decoded the frame
        // that we want.
        while (last_decoded_frame_ < frame_num) {

            // decoding of any and all streams happens in this call, and if
            // we get a complete video or audio frame it is also stored
            // within/hosts/hawley/user_data/QT_PIX_FORMATS_PROP/ this function
            if (decode_and_store_next_frame() == AVERROR_EOF) {
                break;
            }
        }

        // re-check if we have the frame we want
        if (have_video(frame_num)) {
            image_buffer = get_frame_and_release_from_mini_cache(frame_num);
        } else {
            throw media_corrupt_error(
                std::string("Failed to decode frame ") + std::to_string(frame_num) +
                " with AVERROR_EOF");
        }

        empty_mini_caches(frame_num);

        last_requested_frame_ = frame_num;

    } catch ([[maybe_unused]] std::exception &e) {

        // some error has occurred ... force a fresh seek on next try
        last_requested_frame_ = -100;
        fflush(stderr);
        throw;
    }
}

xstudio::utility::FrameRate FFMpegDecoder::frame_rate(unsigned int stream_idx) const {

    if (stream_idx == UINT_MAX && streams_.size()) {
        return streams_.begin()->second->frame_rate();
    }

    auto p = streams_.find(stream_idx);
    if (p == streams_.end()) {
        throw std::runtime_error("FFMpegDecoder::frame_rate, bad stream index");
    }

    return p->second->frame_rate();
}

std::shared_ptr<thumbnail::ThumbnailBuffer>
FFMpegDecoder::decode_thumbnail_frame(const int64_t frame_num, const size_t size_hint) {

    std::shared_ptr<thumbnail::ThumbnailBuffer> rt;
    if (!decode_stream_)
        return rt;
    try {

        if (decode_stream_->is_single_frame()) {

            while (decode_next_frame() != AVERROR_EOF) {
            }
            rt = decode_stream_->convert_av_frame_to_thumbnail(size_hint);

        } else {

            do_seek(frame_num, true);

            while (decode_stream_->current_frame() < frame_num &&
                   decode_next_frame() != AVERROR_EOF) {
            }
            rt = decode_stream_->convert_av_frame_to_thumbnail(size_hint);
        }

    } catch ([[maybe_unused]] std::exception &e) {

        // some error has occurred ... force a fresh seek on next try
        last_requested_frame_ = -100;
        fflush(stderr);
        throw;
    }
    return rt;
}

bool FFMpegDecoder::have_video(const int frame_num) const {
    auto p = video_frame_mini_cache_.find(frame_num);
    if (p != video_frame_mini_cache_.end()) {
        return true;
    }
    return false;
}

bool FFMpegDecoder::have_audio(const int frame_num) const {
    auto p = audio_frame_mini_cache_.find(frame_num);
    if (p != audio_frame_mini_cache_.end()) {
        return true;
    }
    return false;
}

media_reader::ImageBufPtr
FFMpegDecoder::get_frame_and_release_from_mini_cache(const int frame_num) {
    ImageBufPtr rt;
    auto p = video_frame_mini_cache_.find(frame_num);
    if (p != video_frame_mini_cache_.end()) {
        rt = p->second;
        video_frame_mini_cache_.erase(p);
    }
    return rt;
}

media_reader::AudioBufPtr
FFMpegDecoder::get_audio_frame_and_release_from_mini_cache(const int frame_num) {
    AudioBufPtr rt;
    auto p = audio_frame_mini_cache_.find(frame_num);
    if (p != audio_frame_mini_cache_.end()) {
        rt = p->second;
        audio_frame_mini_cache_.erase(p);
    }
    return rt;
}

void FFMpegDecoder::pull_buffer_from_stream(StreamPtr &stream) {

    if (stream->stream_type() == VIDEO_STREAM) {
        pull_video_buffer_from_stream(stream);
    } else if (stream->stream_type() == AUDIO_STREAM) {
        pull_audio_buffer_from_stream(stream);
    }
}

void FFMpegDecoder::pull_video_buffer_from_stream(StreamPtr &video_stream) {

    // Do we want the frame that was just decoded from video_stream ?
    // are we decoding forwards (after a seek) and haven't got to the frame we need?
    if (video_stream && video_stream->current_frame() < requested_decode_frame_ &&
        !decoding_backwards_)
        return;

    ImageBufPtr buf;
    if (video_stream) {

        buf = video_stream->get_ffmpeg_frame_as_xstudio_image();
    }

    if (!buf) {

        // If video_stream is null, we want to make a phoney video buffer with
        // an appropriate timestamp ... we can then attach audio frames to this
        // video buffer to send back to playback engine.
        buf.reset(new ImageBuffer("No Video"));
        buf->set_display_timestamp_seconds(requested_decode_frame_ * frame_rate().to_seconds());
        buf->set_decoder_frame_number(requested_decode_frame_);
    }

    video_frame_mini_cache_[buf->decoder_frame_number()] = buf;
    last_decoded_frame_                                  = buf->decoder_frame_number();
}

FFMpegDecoder::PartialAudioBufPtr &FFMpegDecoder::get_output_audio_buffer(
    const utility::FrameRate &output_frame_rate,
    const int64_t frame,
    const int64_t sample_rate) {

    if (!partially_filled_output_buffers_[frame]) {

        partially_filled_output_buffers_[frame] = std::make_shared<PartiallyFilledAudioBuf>();
        int64_t p0 =
            frame * output_frame_rate.to_flicks() * sample_rate / timebase::k_flicks_one_second;
        int64_t p1 = (frame + 1) * output_frame_rate.to_flicks() * sample_rate /
                     timebase::k_flicks_one_second;

        partially_filled_output_buffers_[frame]->the_buffer_.reset(new AudioBuffer());

        partially_filled_output_buffers_[frame]->the_buffer_->allocate(
            sample_rate,               // sample rate
            2,                         // num channels
            p1 - p0,                   // num samples
            audio::SampleFormat::INT16 // format
        );

        partially_filled_output_buffers_[frame]->the_buffer_->set_display_timestamp_flicks(
            output_frame_rate.to_flicks() * frame);
    }

    return partially_filled_output_buffers_[frame];
}


void FFMpegDecoder::print_ffmpeg_buf_into_output_audio_buf(
    const utility::FrameRate &output_frame_rate,
    const int64_t frame,
    AudioBufPtr &ffmpeg_audio_buf) {

    // ffmpeg audio buffers are duration and sample rate determined by ffmpeg and
    // effectively could be anything.
    // xSTUDIO audio buffers have to have the same duration as the video frames
    // (if the source has no video, we provide a default video rate). The sample
    // rate has to match the soundcard sample rate.

    // This method takes an ffmpeg audio buffer and copies the samples into a
    // set of xSTUDIO audio buffers, depending on how the ffmpeg buffer duration
    // overlaps with xSTUDIO audio buffers with their different durations.
    // For each xSTUDIO audio buffer, we keep track of which samples have been
    // filled by ffmpeg buffers. When all samples have been filled in a given
    // xSTUDIO audio buffer it is then 'complete'. At this point we can adjust
    // he sample rate if necessary and make it available to be returned by the
    // main 'FFMpeg::audio' method.

    // first, get an output buffer for frame
    PartialAudioBufPtr &output_buf =
        get_output_audio_buffer(output_frame_rate, frame, ffmpeg_audio_buf->sample_rate());

    // now we 'print' the samples coming in from FFMPEG into our output buffer.
    // If this returns true, our output buffer has had all its samples filled
    // and we can 'publish' it
    if (output_buf->copy_samples_from_other_buffer(ffmpeg_audio_buf)) {

        if (static_cast<int>(output_buf->the_buffer_->sample_rate()) !=
            soundcard_sample_rate_) {

            // this call will re-sample the audio to match the desired
            // soundcard rate
            output_buf->the_buffer_->set_new_sample_rate(
                soundcard_sample_rate_, output_frame_rate.to_flicks());
        }

        audio_frame_mini_cache_[frame] = output_buf->the_buffer_;
        partially_filled_output_buffers_.erase(partially_filled_output_buffers_.find(frame));
        last_decoded_frame_ = frame;
    }
}

bool FFMpegDecoder::PartiallyFilledAudioBuf::copy_samples_from_other_buffer(
    AudioBufPtr &other_buffer) {

    // N.B. other_buffer sample rate must match 'the_buffer_' sample rate

    int64_t output_buf_first_sample =
        (the_buffer_->display_timestamp_flicks() * the_buffer_->sample_rate()) /
        timebase::k_flicks_one_second;
    int64_t other_buf_first_sample =
        (other_buffer->display_timestamp_flicks() * other_buffer->sample_rate()) /
        timebase::k_flicks_one_second;

    int64_t first_samp_to_copy = std::max(output_buf_first_sample, other_buf_first_sample);
    int64_t last_samp_to_copy  = std::min(
        output_buf_first_sample + int64_t(the_buffer_->num_samples()),
        other_buf_first_sample + int64_t(other_buffer->num_samples()));

    if (last_samp_to_copy < first_samp_to_copy)
        return false;

    // num_channels currently forced to 2 in ffmpeg_stream and throughout audio pipeline
    int64_t sample_size = the_buffer_->sample_type_size_bytes() * the_buffer_->num_channels();

    // copy the samples in.
    memcpy(
        the_buffer_->buffer() + sample_size * (first_samp_to_copy - output_buf_first_sample),
        other_buffer->buffer() + sample_size * (first_samp_to_copy - other_buf_first_sample),
        (last_samp_to_copy - first_samp_to_copy) * sample_size);

    int64_t a = first_samp_to_copy - output_buf_first_sample;
    int64_t b = last_samp_to_copy - output_buf_first_sample;
    if (a == b)
        return false;

    // add the in/out samples for the region that we have just written to
    filled_samples_.push_back(std::make_pair(a, b));

    // merge pairs of sample regions that we've filled ... anyone got a more
    // elegant way of doing this?!
    bool overlap = true;
    while (overlap) {
        overlap = false;
        for (size_t j = 0; j < filled_samples_.size(); ++j) {
            for (size_t i = j + 1; i < filled_samples_.size(); ++i) {
                if ((filled_samples_[j].second >= filled_samples_[i].first &&
                     filled_samples_[j].second <= filled_samples_[i].second) ||
                    (filled_samples_[j].first >= filled_samples_[i].first &&
                     filled_samples_[j].first <= filled_samples_[i].second)) {

                    filled_samples_[j].second =
                        std::max(filled_samples_[j].second, filled_samples_[i].second);
                    filled_samples_[j].first =
                        std::min(filled_samples_[j].first, filled_samples_[i].first);
                    filled_samples_.erase(std::next(filled_samples_.begin(), i));
                    overlap = true;
                    break;
                }
            }
            if (overlap)
                break;
        }
    }

    return (
        filled_samples_.size() == 1 && filled_samples_[0].first == 0 &&
        filled_samples_[0].second == the_buffer_->num_samples());
}

void FFMpegDecoder::pull_audio_buffer_from_stream(StreamPtr &audio_stream) {

    AudioBufPtr buf = audio_stream->get_ffmpeg_frame_as_xstudio_audio();
    if (buf) {

        // Our big challenge here is that the duration of decoded audio buffers returned by
        // ffmpeg is determined by ffmpeg and could in theory follow ANY pattern-
        // They could be smaller than video frames or bigger. They could
        // vary in size for a given stream. Not a problem for continual streaming
        // of audio but for xstudio where we need 'random access' to audio buffers
        // to support live cacheing and playhead scrubbing it makes life rather hard.
        //

        // To overcome this, we re-organise the audio samples coming from ffmpeg
        // into audio buffers that exactly match the VIDEO frame rate here.

        // position_in_audio_stream tells us how far into the duration of the
        // audio track the buffer is, measured in source samples.

        // in which output frame does the first sample of 'buf' land in?
        int64_t virtual_frame_in =
            buf->display_timestamp_flicks() / audio_stream->frame_rate().to_flicks();

        // in which output frame does the last sample of 'buf' land in?
        int64_t virtual_frame_out = (buf->display_timestamp_flicks() + buf->duration_flicks()) /
                                    audio_stream->frame_rate().to_flicks();

        for (int64_t frame = virtual_frame_in; frame <= virtual_frame_out; frame++) {

            print_ffmpeg_buf_into_output_audio_buf(audio_stream->frame_rate(), frame, buf);
        }

        // using the display timestamp of these audio samples, work out the
        // corresponding 'virtual' frame. Remember, audio might be delivered by
        // ffmpeg in chunks of 1024 samples with a sample rate of 44100Hz, say.
        // The video rate for the source might be 24fps, though. So audio and
        // video have very different frame rate. We force audio frames (in xSTUDIO)
        // to be at 24fps also - we do this by putting the 1024 chunks of samples
        // into the AudioBuffer (coming at 24fps) with the closest timestamp.

        /*int virtual_frame = int(floor(
            buf->display_timestamp_seconds() / (audio_stream->frame_rate().to_seconds())));

        // we are forcing audio frames into a 'virtual frame rate' that probably doesn't match
        // the rate of the audio frames coming from ffmpeg. The time that the virtual frame
        // should be sent to the soundcard slightly differs vs. the actual samples it contains.
        // Here we measure that difference, and it's used in the audio output to accurately pick
        // the samples in the audio output loop.
        double xstudio_frame_dts = virtual_frame * audio_stream->frame_rate().to_seconds();
        double ffmpeg_frame_dts  = buf->display_timestamp_seconds();

        buf->set_time_delta_to_video_frame(std::chrono::microseconds(
            (int)round((ffmpeg_frame_dts - xstudio_frame_dts) * 1000000.0)));


        auto p = audio_frame_mini_cache_.find(virtual_frame);
        if (p != audio_frame_mini_cache_.end()) {

            // these samepls have a DTS that falls into the period of a virtual
            // frame for which we already have some samples. We append these samples
            // to the existing samples.
            p->second->extend(*buf);
        } else {
            audio_frame_mini_cache_[virtual_frame] = buf;
        }

        if (last_decoded_frame_ != -100) {
            for (int f = (last_decoded_frame_ + 1); f < virtual_frame; ++f) {
                audio_frame_mini_cache_[f] = AudioBufPtr();
            }
        }

        last_decoded_frame_ = virtual_frame;*/
    }
}

void FFMpegDecoder::do_seek(const int seek_frame, bool force) {

    // tring a couple of tricks here ... the assumption is any codec that can't
    // seek to an exact frame can only decode forwards efficiently. If we are
    // decoding backwards, it's best to go a good few frames back and then
    // decode forwards until we get the frame we need. All the intermediate
    // frames will be put in our mini cache, so next time we need a frame
    // that is before the one we were just asked for it's already decoded.

    if (decode_stream_) {
        decode_stream_->set_current_frame_unknown();

        if ((force || seek_frame <= last_decoded_frame_ ||
             seek_frame > (last_decoded_frame_ + MIN_SEEK_FORWARD_FRAMES))) {

            // std::cerr << "seek " << seek_frame << " " << last_decoded_frame_ << "\n";

            // here, if we are going backwards frame by frames, we are going
            // to jump back by 16 frames
            int64_t timestamp = decode_stream_->frame_to_pts(
                decoding_backwards_ ? std::max(seek_frame - 16, 0)
                                    : std::max(seek_frame - 1, 0));

            decode_stream_->flush_buffers();

            std::stringstream msg;
            msg << "av_seek_frame to frame " << seek_frame << ", timestamp " << timestamp;
            AVC_CHECK_THROW(
                av_seek_frame(
                    av_format_ctx_,
                    decode_stream_->stream_index(),
                    timestamp,
                    AVSEEK_FLAG_BACKWARD),
                msg.str().c_str());

            last_decoded_frame_ = -100;

            // clear our caches
            video_frame_mini_cache_.clear();
            audio_frame_mini_cache_.clear();
        }
    }
}

void FFMpegDecoder::empty_mini_caches(const int decoded_frame) {

    const bool decoding_backwards = (last_requested_frame_ - decoded_frame) == 1 ||
                                    (last_requested_frame_ - decoded_frame) == 2;

    // if we are playing backwards, we don't want to clear our 'mini cache'
    // because many codecs are not seekable to a frame, so to access any frame
    // we seek to the nearest preceding frame and decode forwards. We want to
    // keep the intermediate frames ready for reverse playback
    if (decoding_backwards)
        return;

    // could use lower_bound here
    auto p = video_frame_mini_cache_.begin();
    while (p != video_frame_mini_cache_.end()) {
        if (p->first <= decoded_frame) {
            p = video_frame_mini_cache_.erase(p);
        } else {
            p++;
        }
    }

    // could use lower_bound here
    auto p2 = audio_frame_mini_cache_.begin();
    while (p2 != audio_frame_mini_cache_.end()) {
        if (p2->first <= decoded_frame) {
            p2 = audio_frame_mini_cache_.erase(p2);
        } else {
            p2++;
        }
    }
}
