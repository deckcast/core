// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Tests of the deck widgets: the track data, the time text, the crossfade gains, the waveform displays, the
// position bar, the platter, the transport buttons, the fader marks and the empty pad.

#include <cmath>
#include <memory>
#include <vector>

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/ui.hpp>

#include "test_util.hpp"

namespace dc::ui {
namespace {

using test::click;
using test::drag;
using test::key;
using test::pointer;

/// Gives a track of 100 seconds with a peak of 0.5 in each block of 0.1 seconds, and 1.0 in block 10.
std::shared_ptr<const WaveformData> flat_track() {
    auto data = std::make_shared<WaveformData>();
    data->peak_seconds = 0.1;
    data->peaks.assign(1000, 0.5f);
    data->peaks[10] = 1.0f;
    return data;
}

/// Checks the times as text: truncation, hours, decimals and the minus sign.
TEST(Deck, FormatTime) {
    EXPECT_EQ(format_time(0), "0:00");
    EXPECT_EQ(format_time(92.9), "1:32");
    EXPECT_EQ(format_time(102.89, 1), "1:42.8");
    EXPECT_EQ(format_time(0.3, 1), "0:00.3");
    EXPECT_EQ(format_time(-131), "\u22122:11");
    EXPECT_EQ(format_time(-0.01), "0:00");
    EXPECT_EQ(format_time(3725), "1:02:05");
    EXPECT_EQ(format_time(5.25, 2), "0:05.25");
}

/// Checks the peak search and the beat grid arithmetic.
TEST(Deck, TrackData) {
    const auto data = flat_track();
    EXPECT_DOUBLE_EQ(data->duration(), 100.0);
    EXPECT_FLOAT_EQ(data->max_peak(0.0, 0.5), 0.5f);
    EXPECT_FLOAT_EQ(data->max_peak(0.95, 1.05), 1.0f);
    EXPECT_FLOAT_EQ(data->max_peak(1.02, 1.03), 1.0f);  // Shorter than a block: the block that it is in.
    EXPECT_FLOAT_EQ(data->max_peak(-5, -1), 0.0f);
    EXPECT_FLOAT_EQ(data->max_peak(100, 105), 0.0f);

    const BeatGrid grid{0.5, 120, 4};
    EXPECT_DOUBLE_EQ(grid.beat_seconds(), 0.5);
    EXPECT_DOUBLE_EQ(grid.beat_time(4), 2.5);
    EXPECT_EQ(grid.beat_at(2.5), 4);
    EXPECT_EQ(grid.beat_at(2.49), 3);
    EXPECT_EQ(grid.beat_at(0.0), -1);
    EXPECT_TRUE(grid.is_bar(0));
    EXPECT_TRUE(grid.is_bar(-4));
    EXPECT_FALSE(grid.is_bar(5));
    EXPECT_FALSE(BeatGrid{}.valid());

    EXPECT_EQ(hot_cue_color(1), Color::hex(0xFF3B5C));
    EXPECT_EQ(hot_cue_color(9), hot_cue_color(1));
    EXPECT_EQ(hot_cue_color(0), hot_cue_color(8));
}

/// Checks the three crossfade curves at the ends and in the middle.
TEST(Deck, CrossfadeGains) {
    for (const CrossfadeShape shape : {CrossfadeShape::linear, CrossfadeShape::fast_cut, CrossfadeShape::smooth}) {
        const CrossfadeGains left = crossfade_gains(shape, 0);
        const CrossfadeGains right = crossfade_gains(shape, 1);
        EXPECT_NEAR(left.a, 1, 1e-6);
        EXPECT_NEAR(left.b, 0, 1e-6);
        EXPECT_NEAR(right.a, 0, 1e-6);
        EXPECT_NEAR(right.b, 1, 1e-6);
    }
    EXPECT_NEAR(crossfade_gains(CrossfadeShape::linear, 0.5f).a, 0.5f, 1e-6);
    EXPECT_FLOAT_EQ(crossfade_gains(CrossfadeShape::fast_cut, 0.5f).a, 1.0f);
    EXPECT_FLOAT_EQ(crossfade_gains(CrossfadeShape::fast_cut, 0.5f).b, 1.0f);
    for (f32 x = 0; x <= 1; x += 0.05f) {
        const CrossfadeGains g = crossfade_gains(CrossfadeShape::smooth, x);
        EXPECT_NEAR(g.a * g.a + g.b * g.b, 1.0f, 1e-5);  // Constant power.
    }
    EXPECT_FLOAT_EQ(crossfade_gains(CrossfadeShape::linear, 2).b, 1.0f);
}

/// A root of 800 × 600 with one widget at the top, 800 pixels wide.
template <class T>
struct DeckFixture {
    /// Makes the root and puts the widget in it.
    explicit DeckFixture(std::unique_ptr<T> w) {
        auto& col = root.set_content(std::make_unique<Stack>(Axis::vertical));
        widget = &col.add(std::move(w));
        root.layout({800, 600});
    }

    Root root{test::floor_dark()};
    T* widget{nullptr};
};

/// A drag on the waveform moves the track with the hand; the wheel zooms; the keys move by one beat.
TEST(ScrollingWaveform, ScrubZoomAndKeys) {
    auto w = std::make_unique<ScrollingWaveform>(8.0, 150.0f);
    w->set_waveform(flat_track());
    w->set_beat_grid(BeatGrid{0, 120, 4});
    w->set_position(50);
    DeckFixture f(std::move(w));
    std::vector<f64> seeks;
    f.widget->on_seek([&seeks](f64 s) { seeks.push_back(s); });

    // 800 pixels show 8 seconds: 100 pixels to the right is one second back.
    EXPECT_FLOAT_EQ(f.widget->x_of(50), 400);
    EXPECT_FLOAT_EQ(f.widget->x_of(51), 500);
    drag(f.root, {400, 75}, {500, 75});
    ASSERT_FALSE(seeks.empty());
    EXPECT_NEAR(f.widget->position(), 49.0, 1e-6);
    EXPECT_NEAR(seeks.back(), 49.0, 1e-6);

    PointerEvent wheel = pointer(PointerType::wheel, {400, 75});
    wheel.wheel = {0, 1};
    f.root.dispatch(wheel);
    EXPECT_NEAR(f.widget->visible_seconds(), 10.0, 1e-9);
    wheel.wheel = {0, -40};
    f.root.dispatch(wheel);
    EXPECT_DOUBLE_EQ(f.widget->visible_seconds(), 2.0);

    f.root.set_focus(f.widget);
    EXPECT_TRUE(key(f.root, Key::right));
    EXPECT_NEAR(f.widget->position(), 49.5, 1e-9);
    EXPECT_TRUE(key(f.root, Key::page_down));
    EXPECT_NEAR(f.widget->position(), 47.5, 1e-9);
    EXPECT_TRUE(key(f.root, Key::end));
    EXPECT_DOUBLE_EQ(f.widget->position(), 100.0);
    EXPECT_TRUE(key(f.root, Key::right));  // At the end, the position stays.
    EXPECT_DOUBLE_EQ(f.widget->position(), 100.0);
}

/// The waveform is a slider for screen readers, with the position in seconds.
TEST(ScrollingWaveform, Accessibility) {
    auto w = std::make_unique<ScrollingWaveform>();
    w->set_waveform(flat_track());
    w->set_position(92);
    DeckFixture f(std::move(w));
    const AccessUpdate tree = make_access_tree(f.root);
    const AccessNode* node = nullptr;
    for (const AccessNode& n : tree.nodes) {
        if (n.role == Role::slider) {
            node = &n;
        }
    }
    ASSERT_NE(node, nullptr);
    EXPECT_EQ(node->name, "Waveform");
    EXPECT_EQ(node->value, "1:32");
    ASSERT_TRUE(node->number.has_value());
    EXPECT_DOUBLE_EQ(node->number->max, 100.0);
    EXPECT_DOUBLE_EQ(node->number->step, 1.0);  // No beat grid: one second.

    EXPECT_TRUE(f.root.perform(AccessRequest{node->id, AccessAction::set_value, 30.0}));
    EXPECT_DOUBLE_EQ(f.widget->position(), 30.0);
    EXPECT_TRUE(f.root.perform(AccessRequest{node->id, AccessAction::increment, 0}));
    EXPECT_DOUBLE_EQ(f.widget->position(), 31.0);
}

/// A click on the overview jumps to that part of the track; a drag follows the pointer.
TEST(OverviewStrip, ClickJumps) {
    auto w = std::make_unique<OverviewStrip>();
    w->set_waveform(flat_track());
    DeckFixture f(std::move(w));
    f64 seek = -1;
    f.widget->on_seek([&seek](f64 s) { seek = s; });
    click(f.root, {200, 20});
    EXPECT_NEAR(seek, 25.0, 1e-6);
    drag(f.root, {400, 20}, {1000, 20});
    EXPECT_NEAR(f.widget->position(), 100.0, 1e-6);
    EXPECT_NEAR(f.widget->time_at(-50), 0.0, 1e-9);
}

/// The position bar seeks with the pointer and the keys, and says the times.
TEST(PositionBar, SeekAndText) {
    auto bar = std::make_unique<PositionBar>(200);
    bar->set_position(92);
    DeckFixture f(std::move(bar));
    EXPECT_EQ(f.widget->accessible_value(), "1:32 of 3:20");
    f64 seek = -1;
    f.widget->on_seek([&seek](f64 s) { seek = s; });
    click(f.root, {600, 9});
    EXPECT_NEAR(seek, 150.0, 1e-6);
    f.root.set_focus(f.widget);
    key(f.root, Key::left);
    EXPECT_NEAR(f.widget->position(), 145.0, 1e-6);
    key(f.root, Key::home);
    EXPECT_DOUBLE_EQ(f.widget->position(), 0.0);
    key(f.root, Key::down);
    EXPECT_DOUBLE_EQ(f.widget->position(), 0.0);
}

/// The marker turns once in each turn of the record, and a quarter turn of the pointer scrubs a quarter turn.
TEST(Platter, TurnsAndScrubs) {
    auto plat = std::make_unique<Platter>(140.0f);
    plat->set_rpm(30);  // Two seconds for each turn.
    plat->set_duration(60);
    plat->set_position(10.5);
    auto row = std::make_unique<Stack>(Axis::horizontal);
    Platter& p = row->add(std::move(plat));
    DeckFixture f(std::move(row));
    EXPECT_DOUBLE_EQ(p.turn_seconds(), 2.0);
    EXPECT_NEAR(p.marker_angle(), 90.0, 1e-9);
    f64 seek = -1;
    p.on_seek([&seek](f64 s) { seek = s; });
    const Point c = p.bounds().center();
    // From the top of the disc to the right side: a quarter turn clockwise, which is half a second.
    f.root.dispatch(pointer(PointerType::down, {c.x, c.y - 50}));
    f.root.dispatch(pointer(PointerType::move, {c.x + 50, c.y}));
    f.root.dispatch(pointer(PointerType::up, {c.x + 50, c.y}));
    EXPECT_NEAR(seek, 11.0, 1e-6);
    // Back past the top, a half turn the other way: the angle wraps and does not jump a full turn.
    f.root.dispatch(pointer(PointerType::down, {c.x + 50, c.y}));
    f.root.dispatch(pointer(PointerType::move, {c.x, c.y - 50}));
    f.root.dispatch(pointer(PointerType::move, {c.x - 50, c.y}));
    f.root.dispatch(pointer(PointerType::up, {c.x - 50, c.y}));
    EXPECT_NEAR(p.position(), 10.0, 1e-6);
    // A click outside the disc, in the corner of the bounds, does nothing.
    seek = -1;
    f.root.dispatch(pointer(PointerType::down, {p.bounds().x + 2, p.bounds().y + 2}));
    f.root.dispatch(pointer(PointerType::move, {c.x, c.y + 60}));
    EXPECT_DOUBLE_EQ(seek, -1);
}

/// The transport buttons click, and the Play button says Pause while the deck plays.
TEST(TransportButton, ClickAndName) {
    auto row = std::make_unique<Stack>(Axis::horizontal);
    auto& cue = row->emplace<TransportButton>(TransportKind::cue);
    auto& play = row->emplace<TransportButton>(TransportKind::play);
    DeckFixture f(std::move(row));
    int clicks = 0;
    play.on_click([&clicks] { ++clicks; });
    click(f.root, play.bounds().center());
    EXPECT_EQ(clicks, 1);
    EXPECT_EQ(cue.accessible_name(), "Cue");
    EXPECT_EQ(play.accessible_name(), "Play");
    play.set_active(true);
    EXPECT_EQ(play.accessible_name(), "Pause");
}

/// The marks of a tempo fader make it wider, and the track stays at the left.
TEST(Fader, MarksWiden) {
    auto row = std::make_unique<Stack>(Axis::horizontal);
    row->set_align(Align::start);
    auto& plain = row->emplace<Fader>(FaderKind::tempo, 0.5f, 200.0f);
    auto& marked = row->emplace<Fader>(FaderKind::tempo, 0.5f, 200.0f);
    marked.set_marks({"+8%", "0", "\u22128%"});
    DeckFixture f(std::move(row));
    EXPECT_FLOAT_EQ(plain.bounds().width, 34);
    EXPECT_GT(marked.bounds().width, 34 + 20);
    // A drag on the track still moves the value.
    const f32 x = marked.bounds().x + 17;
    drag(f.root, {x, marked.bounds().y + 100}, {x, marked.bounds().y + 11});
    EXPECT_NEAR(marked.value(), 1.0f, 1e-4);
}

/// An empty pad is still a button that takes a dropped file with a click.
TEST(Pad, EmptySlot) {
    auto pad = std::make_unique<Pad>("Empty", "Drop a file");
    pad->set_empty(true);
    DeckFixture f(std::move(pad));
    EXPECT_TRUE(f.widget->empty());
    int clicks = 0;
    f.widget->on_click([&clicks] { ++clicks; });
    click(f.root, f.widget->bounds().center());
    EXPECT_EQ(clicks, 1);
}

}  // namespace
}  // namespace dc::ui
