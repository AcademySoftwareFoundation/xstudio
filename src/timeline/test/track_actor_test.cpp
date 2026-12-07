// SPDX-License-Identifier: Apache-2.0
#include <caf/all.hpp>
#include <gtest/gtest.h>
#include <chrono>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include "xstudio/atoms.hpp"
#include "xstudio/timeline/clip_actor.hpp"
#include "xstudio/timeline/gap_actor.hpp"
#include "xstudio/timeline/stack_actor.hpp"
#include "xstudio/timeline/timeline_actor.hpp"
#include "xstudio/timeline/track_actor.hpp"
#include "xstudio/utility/helpers.hpp"

using namespace xstudio;
using namespace xstudio::utility;
using namespace xstudio::timeline;

using namespace caf;

#include "xstudio/utility/serialise_headers.hpp"

ACTOR_TEST_SETUP()

using namespace std::chrono_literals;

TEST(TrackActorAddTest, Test) {
    fixture f;
    // start_logger(spdlog::level::debug);
    auto t = f.self->spawn<TrackActor>("Top Track");

    {
        auto uuid    = utility::Uuid::generate();
        auto invalid = f.self->spawn<TrackActor>(
            "Invalid Track", utility::FrameRate(), media::MediaType::MT_IMAGE, uuid);
        EXPECT_THROW(
            request_receive<JsonStore>(
                *(f.self),
                t,
                insert_item_atom_v,
                0,
                UuidActorVector({UuidActor(uuid, invalid)})),
            std::runtime_error);
        f.self->send_exit(invalid, caf::exit_reason::user_shutdown);
    }

    {
        auto uuid = utility::Uuid::generate();
        auto invalid =
            f.self->spawn<TimelineActor>("Invalid Timeline", utility::FrameRate(), uuid);
        EXPECT_THROW(
            request_receive<JsonStore>(
                *(f.self),
                t,
                insert_item_atom_v,
                0,
                UuidActorVector({UuidActor(uuid, invalid)})),
            std::runtime_error);
        f.self->send_exit(invalid, caf::exit_reason::user_shutdown);
    }

    {
        auto uuid  = utility::Uuid::generate();
        auto valid = f.self->spawn<StackActor>("Valid Stack", utility::FrameRate(), uuid);
        EXPECT_NO_THROW(
            request_receive<JsonStore>(
                *(f.self),
                t,
                insert_item_atom_v,
                0,
                UuidActorVector({UuidActor(uuid, valid)})));
    }

    {
        auto uuid  = utility::Uuid::generate();
        auto valid = f.self->spawn<GapActor>("Valid GAP", utility::FrameRateDuration(), uuid);
        EXPECT_NO_THROW(
            request_receive<JsonStore>(
                *(f.self),
                t,
                insert_item_atom_v,
                0,
                UuidActorVector({UuidActor(uuid, valid)})));
    }

    {
        auto uuid  = utility::Uuid::generate();
        auto valid = f.self->spawn<ClipActor>(UuidActor(), "Valid Clip", uuid);
        EXPECT_NO_THROW(
            request_receive<JsonStore>(
                *(f.self),
                t,
                insert_item_atom_v,
                0,
                UuidActorVector({UuidActor(uuid, valid)})));
    }

    auto item = request_receive<Item>(*(f.self), t, item_atom_v);
    EXPECT_EQ(item.size(), 3);

    EXPECT_NO_THROW(request_receive<JsonStore>(*(f.self), t, erase_item_atom_v, 0, false));
    item = request_receive<Item>(*(f.self), t, item_atom_v);
    EXPECT_EQ(item.size(), 2);

    auto jitem = std::pair<JsonStore, std::vector<Item>>();
    EXPECT_NO_THROW(
        (jitem = request_receive<std::pair<JsonStore, std::vector<Item>>>(
             *(f.self), t, remove_item_atom_v, 0, false)));
    EXPECT_EQ(jitem.second[0].item_type(), ItemType::IT_GAP);
    f.self->send_exit(jitem.second[0].actor(), caf::exit_reason::user_shutdown);

    item = request_receive<Item>(*(f.self), t, item_atom_v);
    EXPECT_EQ(item.size(), 1);

    f.self->send_exit(item.children().begin()->actor(), caf::exit_reason::user_shutdown);
    // need delay for update to propagate.
    std::this_thread::sleep_for(500ms);

    //
    item = request_receive<Item>(*(f.self), t, item_atom_v);
    EXPECT_EQ(item.size(), 0);

    f.self->send_exit(t, caf::exit_reason::user_shutdown);
}

TEST(TrackActorTest, Test) {
    fixture f;
    // start_logger(spdlog::level::debug);
    auto t = f.self->spawn<TrackActor>();
    {
        auto uuid  = utility::Uuid::generate();
        auto valid = f.self->spawn<GapActor>("Valid GAP", utility::FrameRateDuration(), uuid);
        EXPECT_NO_THROW(
            request_receive<JsonStore>(
                *(f.self),
                t,
                insert_item_atom_v,
                0,
                UuidActorVector({UuidActor(uuid, valid)})));
    }


    auto item = request_receive<Item>(*(f.self), t, item_atom_v);
    // EXPECT_EQ(item.available_frame_duration(), FrameRateDuration(0, timebase::k_flicks_24fps)
    // );

    auto serialise = request_receive<JsonStore>(*(f.self), t, serialise_atom_v);
    Item tmp;
    auto t2 = f.self->spawn<TrackActor>(serialise, tmp);
    EXPECT_EQ(item, request_receive<Item>(*(f.self), t2, item_atom_v));

    f.self->send_exit(t, caf::exit_reason::user_shutdown);
    f.self->send_exit(t2, caf::exit_reason::user_shutdown);
}

// [=](move_item_atom, const int src_index, const int count, const int dst_index)
//     -> result<JsonStore> {
//     auto rp = make_response_promise<JsonStore>();
//     move_items(src_index, count, dst_index, rp);
//     return rp;
// },


TEST(TrackMoveActorTest, Test) {
    fixture f;
    // start_logger(spdlog::level::debug);
    auto t        = f.self->spawn<TrackActor>();
    auto duration = FrameRateDuration(10, timebase::k_flicks_24fps);

    auto gap_uuid1  = utility::Uuid::generate();
    auto gap_actor1 = f.self->spawn<GapActor>("Gap1", duration, gap_uuid1);
    auto gap_uuid2  = utility::Uuid::generate();
    auto gap_actor2 = f.self->spawn<GapActor>("Gap2", duration, gap_uuid2);
    auto gap_uuid3  = utility::Uuid::generate();
    auto gap_actor3 = f.self->spawn<GapActor>("Gap3", duration, gap_uuid3);

    request_receive<JsonStore>(
        *(f.self),
        t,
        insert_item_atom_v,
        0,
        UuidActorVector({UuidActor(gap_uuid3, gap_actor3)}));
    request_receive<JsonStore>(
        *(f.self),
        t,
        insert_item_atom_v,
        0,
        UuidActorVector({UuidActor(gap_uuid2, gap_actor2)}));
    request_receive<JsonStore>(
        *(f.self),
        t,
        insert_item_atom_v,
        0,
        UuidActorVector({UuidActor(gap_uuid1, gap_actor1)}));

    auto item = request_receive<Item>(*(f.self), t, item_atom_v);
    EXPECT_EQ((*(item.item_at_index(0)))->uuid(), gap_uuid1);
    EXPECT_EQ((*(item.item_at_index(1)))->uuid(), gap_uuid2);
    EXPECT_EQ((*(item.item_at_index(2)))->uuid(), gap_uuid3);

    request_receive<JsonStore>(*(f.self), t, move_item_atom_v, 0, 1, 2);

    item = request_receive<Item>(*(f.self), t, item_atom_v);
    EXPECT_EQ((*(item.item_at_index(0)))->uuid(), gap_uuid2);
    EXPECT_EQ((*(item.item_at_index(1)))->uuid(), gap_uuid1);
    EXPECT_EQ((*(item.item_at_index(2)))->uuid(), gap_uuid3);


    f.self->send_exit(t, caf::exit_reason::user_shutdown);
}

namespace {

// '_' is a gap, anything else is a clip named by its letter. Clips get distinct media starts
// so we can tell which media ends up where.
struct Piece {
    char name;
    int start;
    int duration;
};

Piece gap(const int duration) { return Piece{'_', 0, duration}; }
Piece clip_a(const int duration = 10) { return Piece{'A', 500, duration}; }
Piece clip_s(const int duration = 10) { return Piece{'S', 200, duration}; }
Piece clip_z(const int duration = 7) { return Piece{'Z', 400, duration}; }
// N has a non zero media in point so we can tell a lost head from a lost tail.
Piece clip_n(const int duration = 3, const int start = 100) {
    return Piece{'N', start, duration};
}
Piece clip_m(const int duration = 3) { return Piece{'M', 300, duration}; }

// move a clip using an overwrite with a gap left behind, and check the resulting track.
// clips named in intact must still be the original actors.
void check_overwrite_move(
    const std::vector<Piece> &before,
    const int frame,
    const int duration,
    const int dest_frame,
    const std::vector<Piece> &after,
    const std::string &intact) {
    SCOPED_TRACE(
        "move " + std::to_string(frame) + "+" + std::to_string(duration) + " to " +
        std::to_string(dest_frame));

    fixture f;
    auto t = f.self->spawn<TrackActor>(
        "Track", utility::FrameRate(), media::MediaType::MT_IMAGE, Uuid::generate());

    std::map<char, Uuid> uuids;
    for (const auto &i : before) {
        auto uuid = Uuid::generate();
        caf::actor actor;
        if (i.name == '_') {
            actor = f.self->spawn<GapActor>(
                "Gap", FrameRateDuration(i.duration, timebase::k_flicks_24fps), uuid);
        } else {
            actor = f.self->spawn<ClipActor>(UuidActor(), std::string(1, i.name), uuid);
            request_receive<JsonStore>(
                *(f.self),
                actor,
                active_range_atom_v,
                FrameRange(
                    FrameRateDuration(i.start, timebase::k_flicks_24fps),
                    FrameRateDuration(i.duration, timebase::k_flicks_24fps)));
            uuids[i.name] = uuid;
        }
        request_receive<JsonStore>(
            *(f.self), t, insert_item_atom_v, -1, UuidActorVector({UuidActor(uuid, actor)}));
    }

    request_receive<JsonStore>(
        *(f.self), t, move_item_at_frame_atom_v, frame, duration, dest_frame, false, true);

    auto item = request_receive<Item>(*(f.self), t, item_atom_v);

    auto total = 0;
    for (const auto &i : after)
        total += i.duration;

    ASSERT_EQ(item.children().size(), after.size());
    EXPECT_EQ(item.trimmed_frame_duration().frames(), total);

    auto index = 0;
    for (const auto &c : item.children()) {
        const auto &e = after[index];
        EXPECT_EQ(c.item_type(), e.name == '_' ? ItemType::IT_GAP : ItemType::IT_CLIP)
            << "row " << index;
        EXPECT_EQ(c.trimmed_frame_start().frames(), e.start) << "row " << index;
        EXPECT_EQ(c.trimmed_frame_duration().frames(), e.duration) << "row " << index;
        if (e.name != '_' and intact.find(e.name) != std::string::npos)
            EXPECT_EQ(c.uuid(), uuids.at(e.name)) << "row " << index;
        index++;
    }

    f.self->send_exit(t, caf::exit_reason::user_shutdown);
}

} // namespace

// dropping S, from the right, into the gap in front of N M. Anything between the
// destination and the source that isn't covered by the dropped clip must survive.
TEST(TrackActorOverwriteGapTest, Leftward) {
    // A10 _20 N3 M3 S10 Z7 : gap is [10,30), S is [36,46)
    const auto before =
        std::vector<Piece>{clip_a(), gap(20), clip_n(), clip_m(), clip_s(), clip_z()};

    // separation of exactly twice the duration.
    check_overwrite_move(
        before,
        36,
        10,
        16,
        {clip_a(), gap(6), clip_s(), gap(4), clip_n(), clip_m(), gap(10), clip_z()},
        "ANMSZ");

    // one frame clear of N
    check_overwrite_move(
        before,
        36,
        10,
        19,
        {clip_a(), gap(9), clip_s(), gap(1), clip_n(), clip_m(), gap(10), clip_z()},
        "ANMSZ");

    // touching N
    check_overwrite_move(
        before,
        36,
        10,
        20,
        {clip_a(), gap(10), clip_s(), clip_n(), clip_m(), gap(10), clip_z()},
        "ANMSZ");

    // covering the first frame of N, only that frame is lost.
    check_overwrite_move(
        before,
        36,
        10,
        21,
        {clip_a(), gap(11), clip_s(), clip_n(2, 101), clip_m(), gap(10), clip_z()},
        "AMSZ");

    // touching the source, N M are really overwritten.
    check_overwrite_move(
        before, 36, 10, 26, {clip_a(), gap(16), clip_s(), gap(10), clip_z()}, "ASZ");

    // overlapping the source.
    check_overwrite_move(
        before, 36, 10, 28, {clip_a(), gap(18), clip_s(), gap(8), clip_z()}, "ASZ");
}

TEST(TrackActorOverwriteGapTest, Rightward) {
    // S10 A10 _20 N3 M3 Z7 : gap is [20,40), N starts at 40.
    const auto before =
        std::vector<Piece>{clip_s(), clip_a(), gap(20), clip_n(), clip_m(), clip_z()};

    check_overwrite_move(
        before,
        0,
        10,
        29,
        {gap(10), clip_a(), gap(9), clip_s(), gap(1), clip_n(), clip_m(), clip_z()},
        "ANMSZ");

    check_overwrite_move(
        before,
        0,
        10,
        30,
        {gap(10), clip_a(), gap(10), clip_s(), clip_n(), clip_m(), clip_z()},
        "ANMSZ");

    check_overwrite_move(
        before,
        0,
        10,
        31,
        {gap(10), clip_a(), gap(11), clip_s(), clip_n(2, 101), clip_m(), clip_z()},
        "AMSZ");
}

// the clip being moved is the last in the track, as with a clip appended from another track.
TEST(TrackActorOverwriteGapTest, SourceLast) {
    check_overwrite_move(
        {clip_a(), gap(20), clip_n(), clip_m(), clip_s()},
        36,
        10,
        20,
        {clip_a(), gap(10), clip_s(), clip_n(), clip_m()},
        "ANMS");
}

TEST(TrackUndoActorTest, Test) {
    fixture f;
    // start_logger(spdlog::level::debug);
    auto t    = f.self->spawn<TrackActor>();
    auto item = request_receive<Item>(*(f.self), t, item_atom_v);

    // create gap, check duration.
    auto guuid1    = utility::Uuid::generate();
    auto duration1 = FrameRateDuration(10, timebase::k_flicks_24fps);
    auto range1    = FrameRange(duration1);
    auto gap1      = f.self->spawn<GapActor>("Gap1", duration1, guuid1);
    auto gitem     = request_receive<Item>(*(f.self), gap1, item_atom_v);
    EXPECT_EQ(gitem.trimmed_range(), range1);

    // insert gap.
    auto hist1 = request_receive<JsonStore>(
        *(f.self), t, insert_item_atom_v, 0, UuidActorVector({UuidActor(guuid1, gap1)}));

    // check gap in track
    auto item2 = request_receive<Item>(*(f.self), t, item_atom_v);
    EXPECT_EQ(item2.children().front().trimmed_range(), range1);

    // change gap ..
    auto range2 = FrameRange(FrameRateDuration(20, timebase::k_flicks_24fps));
    auto hist2  = request_receive<JsonStore>(*(f.self), gap1, active_range_atom_v, range2);
    gitem       = request_receive<Item>(*(f.self), gap1, item_atom_v);
    EXPECT_EQ(gitem.trimmed_range(), range2);

    // should match in track
    item2 = request_receive<Item>(*(f.self), t, item_atom_v);
    EXPECT_EQ(item2.children().front().trimmed_range(), range2);

    // we should be able to now use the histories..
    request_receive<bool>(*(f.self), t, history::undo_atom_v, hist2);
    // validate changes have been applied.
    // we may have a slight issue as we really needed to capture the change event at the track
    // level so our track availiable range will be off..
    gitem = request_receive<Item>(*(f.self), gap1, item_atom_v);
    EXPECT_EQ(gitem.trimmed_range(), range1);

    item2 = request_receive<Item>(*(f.self), t, item_atom_v);
    EXPECT_EQ(item2.children().front().trimmed_range(), range1);

    // wow that actually worked..
    // redo it..
    request_receive<bool>(*(f.self), t, history::redo_atom_v, hist2);
    gitem = request_receive<Item>(*(f.self), gap1, item_atom_v);
    EXPECT_EQ(gitem.trimmed_range(), range2);

    item2 = request_receive<Item>(*(f.self), t, item_atom_v);
    EXPECT_EQ(item2.children().front().trimmed_range(), range2);

    // try to undo insertion..
    request_receive<bool>(*(f.self), t, history::undo_atom_v, hist2);
    request_receive<bool>(*(f.self), t, history::undo_atom_v, hist1);
    item2 = request_receive<Item>(*(f.self), t, item_atom_v);
    EXPECT_TRUE(item2.children().empty());

    // WOW * 2 it worked..

    // now to redo insertion... ack requires recreation of actor... erm..
    request_receive<bool>(*(f.self), t, history::redo_atom_v, hist1);

    // check item..
    item2 = request_receive<Item>(*(f.self), t, item_atom_v);
    // check gap in track
    EXPECT_EQ(item2.children().front().trimmed_range(), range1);

    // // check address..
    // auto serialise = request_receive<JsonStore>(*(f.self), t, serialise_atom_v);

    f.self->send_exit(t, caf::exit_reason::user_shutdown);
}
