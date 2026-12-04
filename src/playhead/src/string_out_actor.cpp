// SPDX-License-Identifier: Apache-2.0
#include <chrono>

#include <caf/policy/select_all.hpp>
#include <caf/unit.hpp>

#include "xstudio/atoms.hpp"
#include "xstudio/broadcast/broadcast_actor.hpp"
#include "xstudio/playhead/string_out_actor.hpp"
#include "xstudio/utility/helpers.hpp"
#include "xstudio/utility/logging.hpp"
#include "xstudio/utility/media_reference.hpp"
#include "xstudio/thumbnail/thumbnail.hpp"

using namespace xstudio;
using namespace xstudio::playhead;
using namespace xstudio::media_reader;

StringOutActor::StringOutActor(caf::actor_config &cfg, const utility::UuidActorVector &sources)
    : caf::event_based_actor(cfg), source_actors_(sources) {

    event_group_ = spawn<broadcast::BroadcastActor>(this);
    link_to(event_group_);

    for (auto &source : source_actors_) {
        monitor(source.actor(), [this, addr = source.actor().address()](const error &) {
            auto p      = source_actors_.begin();
            bool change = false;
            while (p != source_actors_.end()) {
                if ((*p).actor() == addr) {
                    p      = source_actors_.erase(p);
                    change = true;
                } else {
                    p++;
                }
            }
            if (change) {
                mail(utility::event_atom_v, utility::change_atom_v).send(event_group_);
            }
        });

        utility::join_event_group(this, source.actor());
    }

    // Note - out source_actors_ will usually be MediaActors, but might be
    // A TimelineActor or a ClipActor. The event_atom handlers below do nothing
    // as we're not interested in the messages except for an event_atom, change_atom
    // message. If we get one of these we re-emit it to our  event_group_. The
    // SubPlayhead that is playing us will then respond by fetching our frames
    // from us.

    behavior_.assign(

        [=](utility::get_event_group_atom) -> caf::actor { return event_group_; },
        [=](xstudio::broadcast::broadcast_down_atom, const caf::actor_addr &) {},

        [=](media::get_media_pointers_atom atom,
            const media::MediaType media_type,
            const utility::TimeSourceMode tsm,
            const utility::FrameRate &override_rate) -> caf::result<media::FrameTimeMapPtr> {
            auto rp = make_response_promise<media::FrameTimeMapPtr>();
            build_frame_map(media_type, tsm, override_rate, rp);
            return rp;
        },

        [=](utility::event_atom, playlist::add_media_atom, const utility::UuidActorVector &) {},

        [=](utility::event_atom, playlist::remove_media_atom, const utility::UuidVector &) {},

        [=](utility::event_atom,
            media_reader::get_thumbnail_atom,
            const thumbnail::ThumbnailBufferPtr &buf) {},

        [=](utility::event_atom,
            media::add_media_source_atom,
            const utility::UuidActorVector &uav) {
            mail(utility::event_atom_v, media::add_media_source_atom_v, uav).send(event_group_);
        },

        [=](utility::event_atom, timeline::item_atom, const utility::JsonStore &changes, bool) {
        },

        [=](utility::event_atom, timeline::audio_mode_atom, const timeline::AudioMode am) {},

        [=](utility::event_atom, media::media_status_atom, const media::MediaStatus) {},

        [=](json_store::update_atom,
            const utility::JsonStore & /*change*/,
            const std::string & /*path*/,
            const utility::JsonStore &full) {},

        [=](json_store::update_atom, const utility::JsonStore &full) {},

        [=](utility::event_atom,
            media::media_display_info_atom,
            const utility::JsonStore &,
            caf::actor_addr &) {},

        [=](utility::event_atom, media::media_display_info_atom, const utility::JsonStore &) {},

        [=](utility::event_atom,
            media::current_media_source_atom,
            utility::UuidActor &a,
            const media::MediaType mt) {
            mail(utility::event_atom_v, media::current_media_source_atom_v, a, mt)
                .send(event_group_);
        },

        [=](utility::event_atom, utility::change_atom) {
            // one of the sources has changed -  this might affect its actual
            // frames for display. So we clear the entry in our cache, and
            // re-emit the change event to SubPlayhead
            auto sender = caf::actor_cast<caf::actor>(current_sender());
            for (auto &s : source_actors_) {
                if (s.actor() == sender) {
                    source_video_frames_[s.uuid()].reset();
                    source_audio_frames_[s.uuid()].reset();
                }
            }
            mail(
                utility::event_atom_v,
                utility::change_atom_v)
                .send(event_group_); // triggers refresh of frames_time_list_
        },

        [=](utility::event_atom, utility::last_changed_atom, const utility::time_point &) {
            return mail(utility::event_atom_v, utility::change_atom_v)
                .delegate(caf::actor_cast<caf::actor>(this));
        },

        [=](utility::rate_atom atom, const media::MediaType media_type) -> utility::FrameRate {
            return utility::FrameRate(timebase::k_flicks_24fps);
        },

        [=](utility::event_atom, utility::name_atom, const std::string & /*name*/) {},

        [=](utility::event_atom,
            bookmark::bookmark_change_atom,
            const utility::Uuid &bookmark_uuid) {},

        [=](utility::event_atom,
            bookmark::bookmark_change_atom,
            const utility::Uuid &,
            const utility::UuidList &) {},

        [=](utility::event_atom,
            playlist::reflag_container_atom,
            const utility::Uuid &,
            const std::tuple<std::string, std::string> &) {});
}

void StringOutActor::build_frame_map(
    const media::MediaType media_type,
    const utility::TimeSourceMode tsm,
    const utility::FrameRate &override_rate,
    caf::typed_response_promise<media::FrameTimeMapPtr> rp) {

    auto count = std::make_shared<int>(0);

    auto get_media_frame_pointers = [=](const media::MediaType __media_type, const utility::UuidActor &source_actor) mutable {
        mail(media::get_media_pointers_atom_v, __media_type, tsm, override_rate)
            .request(source_actor.actor(), infinite)
            .then(
                [=](const media::FrameTimeMapPtr &frames) mutable {
                    if (__media_type == media::MT_IMAGE) {
                        source_video_frames_[source_actor.uuid()] = frames;
                    } else if (__media_type == media::MT_AUDIO) {
                        source_audio_frames_[source_actor.uuid()] = frames;
                    }
                    (*count)--;
                    if (!(*count)) {
                        finalise_frame_map(rp, media_type);
                    }
                },
                [=](caf::error &err) mutable {
                    (*count)--;
                    if (!(*count)) {
                        finalise_frame_map(rp, media_type);
                    }
                });
    };

    // when evaluating frames for audio, we also need to fetch all the video frames.
    // This is because the druation of the set of audio frames must exactly match
    // the duration of the video frames. If we don't do this, then the audio can
    // be out of sync with the video.
    // This is because the MediaSource for audio might be different to the MediaSource 
    // for video & we're not guaranteed that the audio source duration will match
    // video so we enforce this by fetching the video frames as well, and matching
    // them up by padding or trimming audio frames in 'finalise_frame_map'
    for (auto &c : source_actors_) {

        if (!source_video_frames_[c.uuid()]) {
            (*count)++;
            get_media_frame_pointers(media::MT_IMAGE, c);
        } 
        
        if (media_type == media::MT_AUDIO && !source_audio_frames_[c.uuid()]) {
            (*count)++;
            get_media_frame_pointers(media_type, c);
        }

    }
    if (!(*count)) {
        finalise_frame_map(rp, media_type);
    }
}

void StringOutActor::finalise_frame_map(
    caf::typed_response_promise<media::FrameTimeMapPtr> rp, const media::MediaType media_types) {

    // here we simply string together the FrameTimeMap from each of the
    // sources in the order they were given to us.

    if (media_types == media::MT_AUDIO) {

        // here we trim or pad the audio frames to exactly mathc the duration
        // of the video frames. This is because the audio and video sources might be different
        // and so the duration of the audio might not match the duration of the video.
        for (auto &c : source_actors_) {

            const auto &uuid = c.uuid();
            if (!source_video_frames_[uuid]) {
                continue;
            }

            if (!source_video_frames_[uuid] || source_video_frames_[uuid]->empty())
                continue;
            // video duration:
            timebase::flicks vid_dur = source_video_frames_[uuid]->rbegin()->first
                + source_video_frames_[uuid]->rbegin()->second->rate() - source_video_frames_[uuid]->begin()->first;

            media::FrameTimeMap &audio_frames = const_cast<media::FrameTimeMap &>(*(source_audio_frames_[uuid].get()));

            timebase::flicks aud_dur(0);
            while (!audio_frames.empty()) {
                aud_dur = audio_frames.rbegin()->first
                    + audio_frames.rbegin()->second->rate() - audio_frames.begin()->first;
                if (aud_dur > vid_dur) {
                    auto p = audio_frames.end();
                    p--;
                    audio_frames.erase(p);
                } else {
                    break;
                }
            }

            if (aud_dur < vid_dur) {
                // pad the audio frames with blank frames to match the video duration
                auto blank_frame = media::make_blank_frame(
                    utility::FrameRate(vid_dur-aud_dur), media_types);
                audio_frames[aud_dur] = blank_frame;
            }
        }
    }


    auto result = new media::FrameTimeMap;
    timebase::flicks d(0);
    for (auto &c : source_actors_) {

        if (media_types == media::MT_AUDIO && !source_audio_frames_[c.uuid()])
            continue;
        if (media_types == media::MT_IMAGE && !source_video_frames_[c.uuid()])
            continue;
        const media::FrameTimeMap &map = *(media_types == media::MT_AUDIO ? source_audio_frames_[c.uuid()] : source_video_frames_[c.uuid()]);
        auto p                         = map.begin();
        while (p != map.end()) {
            (*result)[d]  = p->second;
            const auto t0 = p->first;
            p++;
            if (p != map.end()) {
                // advance time by the difference between the timestamps of this
                // frame and the next frame. This preserves the timing of the
                // frames as given by the source
                d += p->first - t0;
            } else {
                // use the duration of the last frame rather than the timestamp
                // of the next frame which doesn't exist.
                p--;
                d += p->second->rate();
                p++;
            }
        }
    }
    rp.deliver(media::FrameTimeMapPtr(result));
}