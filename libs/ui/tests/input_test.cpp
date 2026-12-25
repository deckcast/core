// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/types.hpp>
#include <deckcast/ui/button.hpp>
#include <deckcast/ui/label.hpp>
#include <deckcast/ui/layout.hpp>
#include <deckcast/ui/root.hpp>
#include <deckcast/ui/surface.hpp>
#include <deckcast/ui/value.hpp>

#include <filesystem>
#include <vector>

#include <gtest/gtest.h>

#include "test_util.hpp"

namespace dc::ui {
namespace {

/// A root with a row of three buttons: A, B and C.
struct ThreeButtons {
    Root root{test::floor_dark()};
    Button* a{};
    Button* b{};
    Button* c{};
    int clicks_a{0};

    /// Makes the row and does the layout.
    ThreeButtons() {
        auto& row = root.set_content(std::make_unique<Stack>(Axis::horizontal, 10.0f));
        row.set_padding(Insets::all(10)).set_align(Align::start);
        a = &row.emplace<Button>("A");
        b = &row.emplace<Button>("B");
        c = &row.emplace<Button>("C");
        a->on_click([this] { ++clicks_a; });
        root.layout({400, 100});
    }
};

/// Checks that a click calls the click function once.
TEST(Input, ClickCallsFunction) {
    ThreeButtons t;
    test::click(t.root, t.a->bounds().center());
    EXPECT_EQ(t.clicks_a, 1);
    EXPECT_FALSE(t.a->pressed());
}

/// Checks that no click happens when the button goes up outside the widget, and that the widget keeps the capture.
TEST(Input, ReleaseOutsideCancelsClick) {
    ThreeButtons t;
    t.root.dispatch(test::pointer(PointerType::down, t.a->bounds().center()));
    EXPECT_TRUE(t.a->pressed());
    t.root.dispatch(test::pointer(PointerType::move, t.b->bounds().center()));
    EXPECT_FALSE(t.b->hovered());  // The capture keeps the hover on A.
    t.root.dispatch(test::pointer(PointerType::up, t.b->bounds().center()));
    EXPECT_EQ(t.clicks_a, 0);
    EXPECT_TRUE(t.b->hovered());
}

/// Checks the hover flags and the leave event.
TEST(Input, HoverFollowsPointer) {
    ThreeButtons t;
    t.root.dispatch(test::pointer(PointerType::move, t.b->bounds().center()));
    EXPECT_TRUE(t.b->hovered());
    EXPECT_EQ(t.root.hovered(), t.b);
    t.root.dispatch(test::pointer(PointerType::move, t.c->bounds().center()));
    EXPECT_FALSE(t.b->hovered());
    EXPECT_TRUE(t.c->hovered());
    t.root.dispatch(test::pointer(PointerType::leave, {}));
    EXPECT_EQ(t.root.hovered(), nullptr);
}

/// Checks that a disabled button gets no click and no focus.
TEST(Input, DisabledGetsNoInput) {
    ThreeButtons t;
    t.a->set_enabled(false);
    test::click(t.root, t.a->bounds().center());
    EXPECT_EQ(t.clicks_a, 0);
    EXPECT_NE(t.root.focused(), t.a);
}

/// Checks Tab and Shift+Tab: the focus goes through the buttons in order and wraps.
TEST(Input, TabMovesFocus) {
    ThreeButtons t;
    test::key(t.root, Key::tab);
    EXPECT_EQ(t.root.focused(), t.a);
    EXPECT_TRUE(t.a->focused());
    test::key(t.root, Key::tab);
    EXPECT_EQ(t.root.focused(), t.b);
    test::key(t.root, Key::tab);
    test::key(t.root, Key::tab);
    EXPECT_EQ(t.root.focused(), t.a);  // Wraps.
    test::key(t.root, Key::tab, mod_shift);
    EXPECT_EQ(t.root.focused(), t.c);
    t.b->set_enabled(false);
    test::key(t.root, Key::tab, mod_shift);
    EXPECT_EQ(t.root.focused(), t.a);  // B is skipped.
}

/// Checks that Ctrl+Tab does not move the focus and is free for a hot key of the program.
TEST(Input, CtrlTabIsFree) {
    ThreeButtons t;
    t.root.set_focus(t.a);
    EXPECT_FALSE(test::key(t.root, Key::tab, mod_control));
    EXPECT_FALSE(test::key(t.root, Key::tab, mod_control | mod_shift));
    EXPECT_EQ(t.root.focused(), t.a);
}

/// Checks that Space and Enter click the focused button.
TEST(Input, KeysClickFocusedButton) {
    ThreeButtons t;
    t.root.set_focus(t.a, true);
    EXPECT_TRUE(test::key(t.root, Key::space));
    EXPECT_TRUE(test::key(t.root, Key::enter));
    EXPECT_EQ(t.clicks_a, 2);
    EXPECT_FALSE(test::key(t.root, Key::escape));
}

/// Checks that a click gives the focus to the button.
TEST(Input, ClickGivesFocus) {
    ThreeButtons t;
    test::click(t.root, t.c->bounds().center());
    EXPECT_EQ(t.root.focused(), t.c);
    test::click(t.root, {390, 90});  // Empty space: the focus goes away.
    EXPECT_EQ(t.root.focused(), nullptr);
}

/// Checks that Root forgets a widget that is freed while it has the focus, the hover and the capture.
TEST(Input, FreedWidgetIsForgotten) {
    Root root(test::floor_dark());
    auto& row = root.set_content(std::make_unique<Stack>(Axis::horizontal));
    row.set_align(Align::start);
    auto& slider = row.emplace<Slider>(0.5f);
    root.layout({300, 50});
    root.dispatch(test::pointer(PointerType::down, slider.bounds().center()));
    EXPECT_EQ(root.focused(), &slider);
    row.clear_children();
    EXPECT_EQ(root.focused(), nullptr);
    EXPECT_EQ(root.hovered(), nullptr);
    root.dispatch(test::pointer(PointerType::move, {10, 10}));
    root.dispatch(test::pointer(PointerType::up, {10, 10}));
    test::key(root, Key::tab);
    SUCCEED();
}

/// Checks that tick reports a repaint after input and not after a paint with no change.
TEST(Input, RepaintFlag) {
    ThreeButtons t;
    EXPECT_TRUE(t.root.needs_repaint());
    struct NullPainter final : Painter {
        /// Does nothing.
        void fill_rect(const Rect&, Color, f32) override {}
        /// Does nothing.
        void stroke_rect(const Rect&, const Stroke&, f32) override {}
        /// Does nothing.
        void fill_circle(Point, f32, Color) override {}
        /// Does nothing.
        void stroke_circle(Point, f32, const Stroke&) override {}
        /// Does nothing.
        void stroke_arc(Point, f32, f32, f32, const Stroke&) override {}
        /// Does nothing.
        void stroke_line(Point, Point, const Stroke&) override {}
        /// Does nothing.
        void fill_path(const Path&, Color) override {}
        /// Does nothing.
        void stroke_path(const Path&, const Stroke&) override {}
        /// Does nothing.
        void draw_text(const TextRun&, Point, Color) override {}
        /// Does nothing.
        void draw_image(const std::shared_ptr<const Image>&, const Rect&, const ImageStyle&) override {}
        /// Does nothing.
        void push_clip(const Rect&) override {}
        /// Does nothing.
        void pop_clip() override {}
        /// Does nothing.
        [[nodiscard]] usize draw_count() const noexcept override { return 0; }
    } painter;
    t.root.paint(painter);
    EXPECT_FALSE(t.root.tick(1.0));
    t.root.dispatch(test::pointer(PointerType::move, t.b->bounds().center()));
    EXPECT_TRUE(t.root.needs_repaint());
}

/// Checks that a drag of files goes to the nearest widget up from the point that takes files: the hover mark, the
/// ring, the drop, a disabled widget, and a widget that is freed during the drag.
TEST(Root, FileDropGoesToTheNearestTaker) {
    Root root(test::floor_dark());
    auto& page = root.set_content(std::make_unique<Stack>(Axis::vertical));
    page.set_padding(Insets::all(20));
    auto& zone = page.emplace<Stack>(Axis::vertical);
    zone.set_fixed_size({200, 100});
    auto& label = zone.emplace<Label>("Drop covers here");
    auto& other = page.emplace<Button>("Other");
    root.layout({300, 300});
    std::vector<std::filesystem::path> got;
    int calls = 0;
    /// Keeps the dropped files.
    zone.on_drop_files([&](Context&, const std::vector<std::filesystem::path>& files) {
        got = files;
        ++calls;
    });
    EXPECT_TRUE(zone.accepts_drop());
    EXPECT_FALSE(label.accepts_drop());

    const Point in_label = label.bounds().center();
    EXPECT_TRUE(root.dispatch(FileDropEvent{DropPhase::enter, in_label, {}}));
    EXPECT_EQ(root.drop_target(), &zone);
    EXPECT_TRUE(zone.drop_hovered());
    EXPECT_TRUE(root.needs_repaint());

    // The ring of the product color shows outside the widget.
    SoftwareSurface s({300, 300});
    root.paint(s.begin());
    s.end();
    const Image img = s.to_image();
    const Rect b = zone.bounds();
    EXPECT_EQ(img.at(static_cast<int>(b.center().x), static_cast<int>(b.y) - 2), root.context().theme().colors.accent);

    EXPECT_FALSE(root.dispatch(FileDropEvent{DropPhase::move, other.bounds().center(), {}}));
    EXPECT_EQ(root.drop_target(), nullptr);
    EXPECT_FALSE(zone.drop_hovered());
    EXPECT_FALSE(root.dispatch(FileDropEvent{DropPhase::drop, other.bounds().center(), {"/a.jpg"}}));
    EXPECT_EQ(calls, 0);

    EXPECT_TRUE(root.dispatch(FileDropEvent{DropPhase::drop, in_label, {"/music/a.flac", "/music/b.flac"}}));
    EXPECT_EQ(calls, 1);
    EXPECT_EQ(got, (std::vector<std::filesystem::path>{"/music/a.flac", "/music/b.flac"}));
    EXPECT_EQ(root.drop_target(), nullptr);

    zone.set_enabled(false);
    EXPECT_FALSE(root.dispatch(FileDropEvent{DropPhase::enter, in_label, {}}));
    zone.set_enabled(true);

    EXPECT_TRUE(root.dispatch(FileDropEvent{DropPhase::move, in_label, {}}));
    root.dispatch(FileDropEvent{DropPhase::leave, {}, {}});
    EXPECT_EQ(root.drop_target(), nullptr);

    EXPECT_TRUE(root.dispatch(FileDropEvent{DropPhase::enter, in_label, {}}));
    page.clear_children();
    EXPECT_EQ(root.drop_target(), nullptr);
}

}  // namespace
}  // namespace dc::ui
