// SPDX-License-Identifier: Apache-2.0
// #include <filesystem>
#ifdef __linux__
#include <dlfcn.h>
#endif
#include <filesystem>

#include <fstream>
#include <iostream>

#include "xstudio/media_reader/media_reader.hpp"
#include "xstudio/media_reader/image_buffer_set.hpp"
#include "xstudio/thumbnail/thumbnail.hpp"
#include "xstudio/utility/helpers.hpp"
#include "xstudio/utility/logging.hpp"

using namespace xstudio;
using namespace xstudio::utility;
using namespace xstudio::media;
using namespace xstudio::media_reader;

namespace fs = std::filesystem;

std::mutex ImageBufPtr::mmm;
int ImageBufPtr::copy_count   = 0;
int ImageBufPtr::t_copy_count = 0;

/* ImageBufferRecyclerCache
 *
 *  During playback, once the cache is full, old image buffers are deleted by
 *  the cache while new image buffers are allocated by the image reader. This
 *  happens at high frequency (typically at least 24hz) and frame buffers can be
 *  large, many megabytes possibly even 100s. We are assuming this is a bad idea
 *  to expect the kernel's memory management to deal with this very efficiently
 *  where large amounts of memory are allocated and deleted at a high rate.
 *  Some testing is suggesting the application will consume an unexpectedly
 *  large amount of memory under these circumstances, though we're not sure
 *  exactly what's happenind. As such, we can hang on to the allocated memory in
 *  another smaller cache here.
 *
 *  Assuming that during playback the size of the allocation is the same (for
 *  some give image format) it's probably going to be much better to hang onto
 *  the recenly de -allocated memory and re-use it when the reader wants to
 *  allocate a new ImageBuffer. Due to threading and frame pools used by ffmpeg,
 *  for example, the allocation of image frames can be 'lumpy' with the reader
 *  asking for several new frames at once. Since the xStudio cache will ditch
 *  frames in  a more predictable one-by-one pattern, we need to hang on to
 *  several image buffers ready for re-use by the reader. Instead of burdening
 *  the image cache with the work of managing this, and possibly slowing the
 *  reader down while it waits for the cache to re-cycle image buffers, we are
 *  going to do it at a lower level within the ImageBuffer allocate method
 */
void ImageBufferRecyclerCache::store_unwanted_buffer(
    Buffer::BufferDataPtr &buf, const size_t size) {

    // uncomment this to turn the whole thing off
    // return;

    // externally allocated memory is not ours to re-use
    if (buf && buf->is_external_)
        return;

    mutex_.lock();
    while ((total_size_ + size) > max_size_) {

        // simply delete oldest buffers - if user is playing through a timeline
        // of mixed formats it's likely that the cache is deleting frames
        // of a different size to the one that the readers are currently asking
        // for. However, it's going to be quite complex to address that
        // problem and we have to fallback on the OS memory managment coping
        // with rapid allocation/deallocation ok. The general case is that
        // the xStudio session is loaded with common format sources, though.
        auto p = size_by_time_.begin();
        if (p == size_by_time_.end())
            break;
        const size_t s = p->second;
        if (!recycle_buffer_bin_[s].empty()) {
            recycle_buffer_bin_[s].pop_back();
            if (recycle_buffer_bin_[s].empty()) {
                recycle_buffer_bin_.erase(recycle_buffer_bin_.find(s));
            }
            total_size_ -= s;
        }
        size_by_time_.erase(p);
    }
    recycle_buffer_bin_[size].push_back(buf);
    total_size_ += size;
    size_by_time_[utility::clock::now()] = size;
    mutex_.unlock();
}

Buffer::BufferDataPtr
ImageBufferRecyclerCache::fetch_recycled_buffer(const size_t required_size) {

    Buffer::BufferDataPtr r;
    mutex_.lock();
    auto p = recycle_buffer_bin_.find(required_size);
    if (p != recycle_buffer_bin_.end() && !p->second.empty()) {

        auto q = size_by_time_.begin();
        while (q != size_by_time_.end()) {
            if (q->second == required_size) {
                size_by_time_.erase(q);
                break;
            }
            q++;
        }

        r = p->second.back();
        p->second.pop_back();
        if (p->second.empty())
            recycle_buffer_bin_.erase(p);
        total_size_ -= required_size;
    }
    mutex_.unlock();

    return r;
}

std::shared_ptr<ImageBufferRecyclerCache> Buffer::s_buf_cache =
    std::make_shared<ImageBufferRecyclerCache>();

Buffer::~Buffer() { s_buf_cache->store_unwanted_buffer(buffer_, size_); }

xstudio::media_reader::byte *Buffer::allocate(const size_t size) {
    if (size_ != size || (buffer_ && buffer_->is_external_)) {

        buffer_ = s_buf_cache->fetch_recycled_buffer(size);
        if (!buffer_) {
            buffer_.reset(new BufferData(size));
        }
        size_ = size;
    }
    return buffer();
}

void Buffer::assign(byte *ptr, const size_t size, ExternalDeleter deleter) {
    buffer_ = std::make_shared<BufferData>(ptr, std::move(deleter));
    size_   = size;
}

void Buffer::resize(const size_t size) {
    auto old_buffer = buffer_;
    auto old_size   = size_;
    allocate(size);
    if (old_buffer && old_buffer != buffer_) {
        memcpy(buffer(), old_buffer->data_.get(), std::min(old_size, size_));
        s_buf_cache->store_unwanted_buffer(old_buffer, old_size);
    }
}

template <typename T> void typed_resample(AudioBuffer &in, const size_t out_samples) {

    const T *in_buf = (const T *)(in.buffer());

    const size_t new_size = out_samples * in.num_channels() * sizeof(T);
    auto new_buffer       = new Buffer::BufferData(new_size);
    T *out_buf            = reinterpret_cast<T *>(new_buffer->data_.get());

    if (out_samples == 0 || in.num_samples() == 0) {
        // nothing to interpolate from (or to): the loop below would run ~2^32 times
        // for out_samples == 0, and read before in_buf for an empty input
        if (new_size)
            memset(out_buf, 0, new_size);
        in.set_buf_data(new_buffer, new_size);
        return;
    }

    int n               = out_samples - 1;
    float ff            = 0.0f;
    const float ff_step = float(in.num_samples()) / float(out_samples);
    const int chans     = in.num_channels();

    // no doubt some SSE stuff would help here?

    while (n--) {

        const T *isamp0 = in_buf + int(ff) * chans;
        const T *isamp1 = isamp0 + chans;
        const float v   = ff - floor(ff);

        int c = chans;
        while (c--) {
            *(out_buf++) = T(float(*(isamp0++)) * (1.0 - v) + float(*(isamp1++)) * (v));
        }
        ff += ff_step;
    }

    int c  = chans;
    in_buf = (const T *)in.buffer() + (in.num_samples() - 1) * chans;
    while (c--) {
        *(out_buf++) = *(in_buf++);
    }

    in.set_buf_data(new_buffer, new_size);
}

void AudioBuffer::stretch_samples(const uint64_t num_samples) {

    if (sample_format() == audio::SampleFormat::UINT8) {
        typed_resample<uint8_t>(*this, num_samples);
    } else if (sample_format() == audio::SampleFormat::INT16) {
        typed_resample<int16_t>(*this, num_samples);
    } else if (sample_format() == audio::SampleFormat::SFINT32) {
        typed_resample<int32_t>(*this, num_samples);
    } else if (sample_format() == audio::SampleFormat::FLOAT32) {
        typed_resample<float>(*this, num_samples);
    } else if (sample_format() == audio::SampleFormat::INT64) {
        typed_resample<int64_t>(*this, num_samples);
    } else if (sample_format() == audio::SampleFormat::DOUBLE64) {
        typed_resample<double>(*this, num_samples);
    }

    num_samples_ = num_samples;
}

void AudioBuffer::set_new_sample_rate(
    const uint64_t new_sample_rate, const timebase::flicks &exact_duration) {
    // due to rounding, buffers that form a stream will likely have differing number of samples
    // depending on their position in the stream. To ensure consistency we calculate the new
    // number of samples as follows.
    const int64_t first_sample =
        (display_timestamp_flicks() * new_sample_rate) / timebase::k_flicks_one_second;
    const int64_t last_sample =
        ((display_timestamp_flicks() + exact_duration) * new_sample_rate) /
        timebase::k_flicks_one_second;
    const int64_t num_samples = last_sample - first_sample;

    // this very simplistic re-sampling may add some distortion, but it I am
    // sure it will be tiny/inaudible.
    // You will have a problem if you have 96kHZ audio, with frequencies content
    // above 24k say (if we a sampling down to 48kHZ) due to aliasing.
    // We also introduce a tiny innaccuracy at the boundary samples between
    // continuous buffers as the last sample of one buffer and the first sample
    // of the next are not re-sampled at all.

    if (sample_format() == audio::SampleFormat::UINT8) {
        typed_resample<uint8_t>(*this, num_samples);
    } else if (sample_format() == audio::SampleFormat::INT16) {
        typed_resample<int16_t>(*this, num_samples);
    } else if (sample_format() == audio::SampleFormat::SFINT32) {
        typed_resample<int32_t>(*this, num_samples);
    } else if (sample_format() == audio::SampleFormat::FLOAT32) {
        typed_resample<float>(*this, num_samples);
    } else if (sample_format() == audio::SampleFormat::INT64) {
        typed_resample<int64_t>(*this, num_samples);
    } else if (sample_format() == audio::SampleFormat::DOUBLE64) {
        typed_resample<double>(*this, num_samples);
    }

    sample_rate_ = new_sample_rate;
    num_samples_ = num_samples;
}


xstudio::media_reader::byte *ImageBuffer::allocate(const size_t _size) {

    // OpenGL HACK - we need the total size of the image buffer to be an exact multiple
    // of the number of bytes in one line of the OpenGL texture that it is finally copied to.
    // The reason is that the memory mapped texture upload that we use doesn't allow you
    // to call glTexSubImage2D with a texture area that is bigger than the area of memory
    // that was written to with the memcpy call. We don't know how wide the texture area is
    // but it is a power of two up to 8192, and it's format is 4 bytes per pixel (RGBA 8 bit).
    // Hence ensuring the image buffer size is padded up to a multiple of 8192*4 means we
    // can be sure that the buffer size fits exactly into a whole number of horizontal lines
    // in the texture.
    const size_t gl_line_size = 8192 * 4;
    const size_t padded_size =
        (_size & (gl_line_size - 1)) ? ((_size / gl_line_size) + 1) * gl_line_size : _size;

    return Buffer::allocate(padded_size);
}

utility::JsonStore ImageBufPtr::metadata() const {
    // the idea here is we add in a few useful metadata fields ontop of the
    // metadata that is carried by the underlying pointer (the ImageBuffer).
    // These fields have context that is outside the raw media that the fra,e
    // came from (e.g. timecode, pixel aspect which can be overridden or are
    // coming from the timeline that the media is being played from)
    utility::JsonStore result = get() ? get()->metadata() : utility::JsonStore();

    result["uri"]            = to_string(frame_id().uri());
    result["frame"]          = frame_id().frame();
    result["pixel aspect"]   = frame_id().pixel_aspect();
    result["frame rate"]     = fmt::format("{:.3f}", frame_id().rate().to_fps());
    result["timecode"]       = to_string(frame_id().timecode());
    result["timecode frame"] = int(frame_id().timecode());
    result["error"]          = frame_id().error();
    return result;
}

bool ImageBufDisplaySet::has_grid_layout() const {

    // This indicates if the images in a set are all overlaid on each other (e.g. A/B
    // compare or Over of Off etc) or whether they have different transforms (e.g.
    // grid mode or PiP)
    for (int i = 1; i < num_onscreen_images(); ++i) {
        if (onscreen_image(i).layout_transform() != onscreen_image(0).layout_transform())
            return true;
    }
    return false;
}


void ImageBufDisplaySet::finalise() {

    utility::JsonStore image_info = nlohmann::json::parse("[]");
    images_hash_                  = 0;
    for (int i = 0; i < num_onscreen_images(); ++i) {
        const auto &im = onscreen_image(i);
        nlohmann::json r;
        if (im) {
            r["image_size_in_pixels"] = im->image_size_in_pixels();
            // r["image_pixels_bounding_box"] = im->image_pixels_bounding_box();
            r["pixel_aspect"] = im.frame_id().pixel_aspect();
            images_hash_ += im.frame_id().key().hash();
        }
        image_info.push_back(r);
    }

    as_json_.clear();
    as_json_["image_info"]            = image_info;
    as_json_["hero_image_index"]      = hero_sub_playhead_index_;
    as_json_["prev_hero_image_index"] = previous_hero_sub_playhead_index_;
    hash_                             = int64_t(std::hash<std::string>{}(as_json_.dump()));

    auto hash_fun = [=](const uint8_t *d, size_t l) {
        while (l--) {
            hash_ = hash_ * 33 + *(d++);
        }
    };
    for (int i = 0; i < num_onscreen_images(); ++i) {
        const auto t = onscreen_image(i).layout_transform();
        hash_fun(reinterpret_cast<const uint8_t *>(t.x), sizeof(t));
    }
}

void ImageSetLayoutData::compute_hash() {

    hash_         = 5831;
    auto hash_fun = [=](uint8_t *d, size_t l) {
        while (l--) {
            hash_ = hash_ * 33 + *(d++);
        }
    };

    hash_fun(
        reinterpret_cast<uint8_t *>(image_transforms_.data()),
        image_transforms_.size() * sizeof(Imath::M44f));
    hash_fun(
        reinterpret_cast<uint8_t *>(image_draw_order_hint_.data()),
        image_draw_order_hint_.size() * sizeof(int));
}

MediaReader::MediaReader(std::string name, const utility::JsonStore &)
    : name_(std::move(name)) {}

std::string MediaReader::name() const { return name_; }

ImageBufPtr MediaReader::image(const media::AVFrameID &) { return {}; }

AudioBufPtr MediaReader::audio(const media::AVFrameID &) { return {}; }

thumbnail::ThumbnailBufferPtr MediaReader::thumbnail(const media::AVFrameID &mp, const size_t) {
    throw std::runtime_error(
        "Thumbnail generation not supported for this format. " + mp.reader());
    return {};
}

MRCertainty MediaReader::supported(const caf::uri &, const std::array<uint8_t, 16> &) {
    return MRC_NO;
}

void MediaReader::update_preferences(const utility::JsonStore &) {}

MediaDetail MediaReader::detail(const caf::uri &) const {
    return MediaDetail(name(), {StreamDetail()});
}

uint8_t MediaReader::maximum_readers(const caf::uri &) const { return 1; }

bool MediaReader::prefer_sequential_access() const { return true; }

bool MediaReader::can_decode_audio() const { return false; }

bool MediaReader::can_do_partial_frames() const { return false; }
