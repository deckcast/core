// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/mastering/timeline.hpp>

#include <gtest/gtest.h>

#include <string>
#include <vector>

using dc::s64;
using dc::u64;

namespace {

using dc::ErrorCode;
using namespace dc::mastering;  // NOLINT(google-build-using-namespace): the test uses many names.

/// Gives a stereo media entry of a number of seconds.
Media media_of(const std::string& name, s64 seconds) {
    Media m;
    m.path = "/music/" + name + ".flac";
    m.name = name;
    m.samples = seconds * 44100;
    m.channels = 2;
    return m;
}

/// Makes a timeline with three appended tracks of 10, 20 and 30 seconds.
Timeline three_tracks(std::vector<u64>* events = nullptr) {
    Timeline t;
    for (const auto& [name, s] : std::vector<std::pair<std::string, s64>>{{"One", 10}, {"Two", 20}, {"Three", 30}}) {
        const auto m = t.add_media(media_of(name, s));
        EXPECT_TRUE(m.ok());
        const auto e = t.append_media(m.value());
        EXPECT_TRUE(e.ok());
        if (events != nullptr) {
            events->push_back(e.value());
        }
    }
    return t;
}

/// Checks that appended media gives events, pauses and track markers like the reference design.
TEST(Timeline, AppendMakesTracksWithPauses) {
    const Timeline t = three_tracks();
    ASSERT_EQ(t.events().size(), 3U);
    ASSERT_EQ(t.tracks().size(), 3U);
    EXPECT_EQ(t.events()[0].start, 0);
    EXPECT_EQ(t.events()[0].length, 750);
    EXPECT_EQ(t.events()[1].start, 750 + 150);
    EXPECT_EQ(t.events()[2].start, 750 + 150 + 1500 + 150);
    EXPECT_EQ(t.tracks()[0].position, 0);
    EXPECT_EQ(t.tracks()[0].pause, 0);
    EXPECT_EQ(t.tracks()[1].position, 900);
    EXPECT_EQ(t.tracks()[1].pause, 150);
    EXPECT_EQ(t.tracks()[2].data.title, "Three");
    EXPECT_EQ(t.end(), 750 + 150 + 1500 + 150 + 2250);
    EXPECT_EQ(t.program_sectors(), t.end());
    EXPECT_EQ(t.remaining_sectors(), 74 * 60 * 75 - t.end());
    EXPECT_EQ(t.undo_names(), (std::vector<std::string>{"Insert Audio CD Track", "Add Media", "Insert Audio CD Track",
                                                        "Add Media", "Insert Audio CD Track", "Add Media"}));
}

/// Checks that short media gets a 4-second event.
TEST(Timeline, ShortMediaGetsFourSeconds) {
    Timeline t;
    Media m = media_of("Blip", 1);
    const auto id = t.add_media(m);
    ASSERT_TRUE(id.ok());
    const auto e = t.append_media(id.value());
    ASSERT_TRUE(e.ok());
    EXPECT_EQ(t.find_event(e.value())->length, min_track_sectors);
}

/// Checks ripple delete: the later events and markers move back, the markers inside go away.
TEST(Timeline, RippleDelete) {
    std::vector<u64> ev;
    Timeline t = three_tracks(&ev);
    ASSERT_TRUE(t.delete_event(ev[1], true).ok());
    ASSERT_EQ(t.events().size(), 2U);
    EXPECT_EQ(t.events()[1].start, 750 + 150 + 150);
    ASSERT_EQ(t.tracks().size(), 2U);
    EXPECT_EQ(t.tracks()[1].position, 750 + 150 + 150);
    EXPECT_EQ(t.undo_names().front(), "Delete Event");
}

/// Checks a delete without ripple: the later items stay.
TEST(Timeline, DeleteWithoutRipple) {
    std::vector<u64> ev;
    Timeline t = three_tracks(&ev);
    const s64 third = t.events()[2].start;
    ASSERT_TRUE(t.delete_event(ev[1], false).ok());
    EXPECT_EQ(t.events()[1].start, third);
}

/// Checks that a move takes the markers inside the event, and ripple takes the items after it.
TEST(Timeline, MoveCarriesMarkers) {
    std::vector<u64> ev;
    Timeline t = three_tracks(&ev);
    ASSERT_TRUE(t.add_index(900 + 300).ok());
    ASSERT_TRUE(t.move_event(ev[1], 1000, 0, true).ok());
    EXPECT_EQ(t.find_event(ev[1])->start, 1000);
    EXPECT_EQ(t.tracks()[1].position, 1000);
    EXPECT_EQ(t.indexes()[0].position, 1300);
    EXPECT_EQ(t.find_event(ev[2])->start, 2550 + 100);
    EXPECT_EQ(t.tracks()[2].position, 2550 + 100);
}

/// Checks that an overlap on one layer fails and changes nothing, and that the other layer accepts it.
TEST(Timeline, OverlapNeedsOtherLayer) {
    std::vector<u64> ev;
    Timeline t = three_tracks(&ev);
    const auto before = t.state();
    const auto rev = t.revision();
    const auto r = t.move_event(ev[1], 700, 0, false);
    ASSERT_FALSE(r.ok());
    EXPECT_EQ(r.error().code, ErrorCode::conflict);
    EXPECT_EQ(t.state(), before);
    EXPECT_EQ(t.revision(), rev);
    EXPECT_TRUE(t.move_event(ev[1], 700, 1, false).ok());
}

/// Checks trims: the media offset follows the start, the envelopes stay on the media, ripple works on the end.
TEST(Timeline, Trims) {
    std::vector<u64> ev;
    Timeline t = three_tracks(&ev);
    ASSERT_TRUE(t.set_volume_envelope(ev[1], {{0, 0.0}, {1000, -12.0}}).ok());
    ASSERT_TRUE(t.trim_start(ev[1], 900 + 500).ok());
    const Event* e = t.find_event(ev[1]);
    EXPECT_EQ(e->start, 1400);
    EXPECT_EQ(e->length, 1000);
    EXPECT_EQ(e->offset, 500 * 588);
    ASSERT_EQ(e->volume.size(), 2U);
    EXPECT_EQ(e->volume[0].offset, 0);
    EXPECT_DOUBLE_EQ(e->volume[0].value, -6.0);
    EXPECT_EQ(e->volume[1].offset, 500);
    EXPECT_FALSE(t.trim_start(ev[1], 0).ok());   // before the start of the media
    ASSERT_TRUE(t.trim_start(ev[1], 900).ok());  // back to the full media
    EXPECT_EQ(t.find_event(ev[1])->offset, 0);
    EXPECT_EQ(t.find_event(ev[1])->volume[0].offset, 500);

    const s64 third = t.find_event(ev[2])->start;
    ASSERT_TRUE(t.trim_end(ev[1], 900 + 1400, true).ok());
    EXPECT_EQ(t.find_event(ev[2])->start, third - 100);
    EXPECT_EQ(t.tracks()[2].position, third - 100);
}

/// Checks split: two parts, the media continues, the fades go to the outer ends.
TEST(Timeline, Split) {
    std::vector<u64> ev;
    Timeline t = three_tracks(&ev);
    ASSERT_TRUE(t.set_fades(ev[0], Fade{FadeShape::smooth, 75}, Fade{FadeShape::fast, 150}).ok());
    const auto second = t.split_event(ev[0], 300);
    ASSERT_TRUE(second.ok());
    const Event* a = t.find_event(ev[0]);
    const Event* b = t.find_event(second.value());
    EXPECT_EQ(a->length, 300);
    EXPECT_EQ(b->start, 300);
    EXPECT_EQ(b->length, 450);
    EXPECT_EQ(b->offset, 300 * 588);
    EXPECT_EQ(a->fade_in.length, 75);
    EXPECT_EQ(a->fade_out.length, 0);
    EXPECT_EQ(b->fade_in.length, 0);
    EXPECT_EQ(b->fade_out, (Fade{FadeShape::fast, 150}));
    EXPECT_FALSE(t.split_event(ev[0], 0).ok());
}

/// Checks the checks of fades, gains and envelopes.
TEST(Timeline, RejectsBadValues) {
    std::vector<u64> ev;
    Timeline t = three_tracks(&ev);
    EXPECT_FALSE(t.set_fades(ev[0], Fade{FadeShape::linear, 500}, Fade{FadeShape::linear, 500}).ok());
    EXPECT_FALSE(t.set_gain(ev[0], 7.0, false).ok());
    EXPECT_TRUE(t.set_gain(ev[0], silence_db, false).ok());
    EXPECT_FALSE(t.set_pan_envelope(ev[0], {{0, 1.5}}).ok());
    EXPECT_FALSE(t.set_volume_envelope(ev[0], {{800, 0.0}}).ok());
    EXPECT_FALSE(t.add_track(900, 0).ok());               // a marker is there
    EXPECT_FALSE(t.add_track(1000, 200).ok());            // the pause reaches the marker before
    EXPECT_FALSE(t.add_index(900).ok());                  // on a track marker
    EXPECT_FALSE(t.move_event(ev[0], 0, 2, false).ok());  // no third layer
    EXPECT_FALSE(t.add_media(Media{}).ok());              // no audio
    DiscData d = t.disc();
    d.cd_minutes = 0;
    EXPECT_FALSE(t.set_disc(d).ok());
    EXPECT_EQ(t.delete_event(9999, false).error().code, ErrorCode::not_found);
}

/// Checks named undo and redo, and that a new edit clears the redo steps.
TEST(Timeline, UndoRedo) {
    std::vector<u64> ev;
    Timeline t = three_tracks(&ev);
    const auto before = t.state();
    ASSERT_TRUE(t.set_gain(ev[0], -3.0, false).ok());
    ASSERT_TRUE(t.delete_event(ev[2], true).ok());
    EXPECT_EQ(t.undo_names()[0], "Delete Event");
    EXPECT_EQ(t.undo_names()[1], "Event Volume Change");
    ASSERT_TRUE(t.undo().ok());
    ASSERT_TRUE(t.undo().ok());
    EXPECT_EQ(t.state(), before);
    EXPECT_EQ(t.redo_names(), (std::vector<std::string>{"Event Volume Change", "Delete Event"}));
    ASSERT_TRUE(t.redo().ok());
    EXPECT_DOUBLE_EQ(t.find_event(ev[0])->gain_db, -3.0);
    ASSERT_TRUE(t.add_index(100).ok());
    EXPECT_FALSE(t.can_redo());
    EXPECT_EQ(t.redo().error().code, ErrorCode::conflict);
}

/// Checks that a group gives one step, and that an unchanged edit gives none.
TEST(Timeline, Groups) {
    std::vector<u64> ev;
    Timeline t = three_tracks(&ev);
    const auto steps = t.undo_names().size();
    t.begin_group("Drag Event");
    for (s64 s = 1000; s <= 1040; s += 10) {
        ASSERT_TRUE(t.move_event(ev[1], s, 0, false).ok());
    }
    EXPECT_FALSE(t.undo().ok());
    t.end_group();
    EXPECT_EQ(t.undo_names().size(), steps + 1);
    EXPECT_EQ(t.undo_names().front(), "Drag Event");
    ASSERT_TRUE(t.undo().ok());
    EXPECT_EQ(t.find_event(ev[1])->start, 900);
    t.begin_group("Nothing");
    t.end_group();
    ASSERT_TRUE(t.set_gain(ev[1], 0.0, false).ok());  // no change
    EXPECT_EQ(t.undo_names().size(), steps);
}

/// Checks snapping to edges, fades and markers.
TEST(Timeline, Snap) {
    std::vector<u64> ev;
    Timeline t = three_tracks(&ev);
    ASSERT_TRUE(t.set_fades(ev[1], Fade{FadeShape::linear, 75}, Fade{}).ok());
    EXPECT_EQ(t.snap(753, 5), 750);
    EXPECT_EQ(t.snap(760, 5), 760);
    EXPECT_EQ(t.snap(973, 5), 975);
    EXPECT_EQ(t.snap(901, 5, ev[1]), 900);  // the track marker is still there
    EXPECT_EQ(t.snap(5000, 10, std::nullopt, {5004}), 5004);
}

/// Checks that remove_media takes its events away, and from_state() checks its input.
TEST(Timeline, RemoveMediaAndFromState) {
    Timeline t = three_tracks();
    const u64 first_media = t.media()[0].id;
    ASSERT_TRUE(t.remove_media(first_media, true).ok());
    EXPECT_EQ(t.events().size(), 2U);
    EXPECT_EQ(t.events()[0].start, 150);
    auto copy = Timeline::from_state(t.state());
    ASSERT_TRUE(copy.ok());
    EXPECT_EQ(copy.value().state(), t.state());
    EXPECT_FALSE(copy.value().can_undo());
    TimelineState bad = t.state();
    bad.events[0].media = 999;
    EXPECT_FALSE(Timeline::from_state(bad).ok());
}

/// Checks the fade curves at their ends and middle.
TEST(Timeline, FadeShapes) {
    for (const auto s : {FadeShape::linear, FadeShape::fast, FadeShape::slow, FadeShape::smooth, FadeShape::sharp}) {
        EXPECT_FLOAT_EQ(fade_shape_gain(s, 0.0), 0.0F) << fade_shape_name(s);
        EXPECT_FLOAT_EQ(fade_shape_gain(s, 1.0), 1.0F) << fade_shape_name(s);
        EXPECT_LE(fade_shape_gain(s, 0.3), fade_shape_gain(s, 0.6)) << fade_shape_name(s);
    }
    EXPECT_FLOAT_EQ(fade_shape_gain(FadeShape::linear, 0.5), 0.5F);
    EXPECT_GT(fade_shape_gain(FadeShape::fast, 0.5), 0.8F);
    EXPECT_LT(fade_shape_gain(FadeShape::slow, 0.5), 0.2F);
    EXPECT_FLOAT_EQ(fade_shape_gain(FadeShape::smooth, 0.5), 0.5F);
    EXPECT_FLOAT_EQ(fade_shape_gain(FadeShape::sharp, 0.5), 0.5F);
    EXPECT_LT(fade_shape_gain(FadeShape::sharp, 0.25), fade_shape_gain(FadeShape::smooth, 0.25));
}

}  // namespace
