// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/types.hpp>
#include <deckcast/ui/button.hpp>
#include <deckcast/ui/choice.hpp>
#include <deckcast/ui/label.hpp>
#include <deckcast/ui/layout.hpp>
#include <deckcast/ui/root.hpp>
#include <deckcast/ui/value.hpp>

#include <gtest/gtest.h>

#include "test_util.hpp"

namespace dc::ui {
namespace {

/// Puts one widget at the top-left of a root at its measured size, and gives a reference to it.
template <class T>
T& place(Root& root, std::unique_ptr<T> w) {
    auto& row = root.set_content(std::make_unique<Stack>(Axis::horizontal));
    row.set_padding(Insets::all(10)).set_align(Align::start);
    T& ref = row.add(std::move(w));
    root.layout({600, 400});
    return ref;
}

/// Checks a button: its size, its name and the role for screen readers.
TEST(Button, SizeAndAccessibility) {
    Root root(test::floor_dark());
    auto& b = place(root, std::make_unique<Button>("Start ripping", ButtonKind::primary));
    EXPECT_EQ(b.bounds().height, 32);
    EXPECT_GT(b.bounds().width, 28 + 60);
    EXPECT_EQ(b.role(), Role::button);
    EXPECT_EQ(b.accessible_name(), "Start ripping");
    EXPECT_TRUE(b.focusable());
}

/// Checks that a toggle button changes state on each click and calls the change function.
TEST(ToggleButton, Toggles) {
    Root root(test::floor_dark());
    auto& t = place(root, std::make_unique<ToggleButton>("Quantize"));
    bool last = false;
    int calls = 0;
    t.on_change([&](bool on) {
        last = on;
        ++calls;
    });
    test::click(root, t.bounds().center());
    EXPECT_TRUE(t.on());
    EXPECT_TRUE(last);
    test::click(root, t.bounds().center());
    EXPECT_FALSE(t.on());
    EXPECT_EQ(calls, 2);
    EXPECT_EQ(t.accessible_value(), "off");
    EXPECT_EQ(t.role(), Role::toggle);
}

/// Checks that the width of a toggle does not change when it lights.
TEST(ToggleButton, WidthIsStable) {
    Root root(test::floor_dark());
    auto& t = place(root, std::make_unique<ToggleButton>("Key lock"));
    const f32 w = t.measure(root.context(), {600, 400}).width;
    t.set_on(true);
    EXPECT_EQ(t.measure(root.context(), {600, 400}).width, w);
}

/// Checks the icon button: the icon name is the default name for screen readers.
TEST(IconButton, Name) {
    Root root(test::floor_dark());
    auto& b = place(root, std::make_unique<IconButton>(Icon::play, true));
    EXPECT_EQ(b.bounds().width, 36);
    EXPECT_EQ(b.accessible_name(), "Play");
    b.set_accessible_name("Play deck A");
    EXPECT_EQ(b.accessible_name(), "Play deck A");
}

/// Checks the check box: a click on the text changes it too.
TEST(CheckBox, Toggles) {
    Root root(test::floor_dark());
    auto& c = place(root, std::make_unique<CheckBox>("Normalize", false));
    test::click(root, {c.bounds().right() - 5, c.bounds().center().y});
    EXPECT_TRUE(c.checked());
    EXPECT_EQ(c.accessible_value(), "checked");
    root.set_focus(&c, true);
    test::key(root, Key::space);
    EXPECT_FALSE(c.checked());
}

/// Checks the radio group: pointer selection, arrow keys and limits.
TEST(RadioGroup, Selects) {
    Root root(test::floor_dark());
    auto& g = place(root, std::make_unique<RadioGroup>(std::vector<std::string>{"Secure", "Burst", "Paranoid"}));
    int changed = -1;
    g.on_change([&](int i) { changed = i; });
    test::click(root, {g.bounds().x + 5, g.bounds().bottom() - 5});
    EXPECT_EQ(g.selected(), 2);
    EXPECT_EQ(changed, 2);
    EXPECT_EQ(g.accessible_value(), "Paranoid");
    root.set_focus(&g, true);
    test::key(root, Key::down);
    EXPECT_EQ(g.selected(), 2);  // Stays at the last option.
    test::key(root, Key::up);
    test::key(root, Key::up);
    EXPECT_EQ(g.selected(), 0);
}

/// Checks the segmented control: pointer selection and arrow keys.
TEST(SegmentedControl, Selects) {
    Root root(test::floor_dark());
    auto& s = place(root, std::make_unique<SegmentedControl>(std::vector<std::string>{"2 decks", "4 decks", "Stems"}));
    test::click(root, {s.bounds().right() - 10, s.bounds().center().y});
    EXPECT_EQ(s.selected(), 2);
    root.set_focus(&s, true);
    test::key(root, Key::left);
    EXPECT_EQ(s.accessible_value(), "4 decks");
    EXPECT_EQ(s.role(), Role::tab_list);
}

/// Checks the slider: a drag sets the value from the pointer position; keys step the value.
TEST(Slider, DragAndKeys) {
    Root root(test::floor_dark());
    auto& s = place(root, std::make_unique<Slider>(0.0f));
    f32 seen = -1;
    s.on_change([&](f32 v) { seen = v; });
    const Rect b = s.bounds();
    test::drag(root, {b.x + 9, b.center().y}, {b.right() - 9, b.center().y});
    EXPECT_FLOAT_EQ(s.value(), 1.0f);
    EXPECT_FLOAT_EQ(seen, 1.0f);
    test::click(root, {b.x + 9 + (b.width - 18) / 4, b.center().y});
    EXPECT_NEAR(s.value(), 0.25f, 0.001f);
    test::key(root, Key::right);
    EXPECT_NEAR(s.value(), 0.26f, 0.0001f);
    test::key(root, Key::page_down);
    EXPECT_NEAR(s.value(), 0.16f, 0.0001f);
    test::key(root, Key::end);
    EXPECT_EQ(s.value(), 1.0f);
    EXPECT_EQ(s.accessible_value(), "100%");
}

/// Checks the knob: a vertical drag of 100 pixels turns it by half; Shift turns it ten times slower.
TEST(Knob, VerticalDrag) {
    Root root(test::floor_dark());
    auto& k = place(root, std::make_unique<Knob>(0.0f));
    const Point c = k.bounds().center();
    test::drag(root, c, {c.x, c.y - 100});
    EXPECT_NEAR(k.value(), 0.5f, 0.001f);
    test::drag(root, c, {c.x, c.y - 100}, mod_shift);
    EXPECT_NEAR(k.value(), 0.55f, 0.001f);
    test::drag(root, c, {c.x, c.y + 1000});
    EXPECT_EQ(k.value(), 0.0f);
}

/// Checks that a double click sets the default value, the center of an EQ knob.
TEST(Knob, DoubleClickResets) {
    Root root(test::floor_dark());
    auto& k = place(root, std::make_unique<Knob>(0.9f));
    k.set_bipolar(true);
    test::click(root, k.bounds().center(), 2);
    EXPECT_EQ(k.value(), 0.5f);
}

/// Checks a channel fader: a press on the track makes the cap jump; a drag on the cap keeps the grab point.
TEST(Fader, JumpAndGrab) {
    Root root(test::floor_dark());
    auto& f = place(root, std::make_unique<Fader>(FaderKind::channel, 0.0f, 170.0f));
    const Rect b = f.bounds();
    const f32 travel = b.height - 22;
    // Press at the top of the travel: value 1.
    test::click(root, {b.center().x, b.y + 11});
    EXPECT_NEAR(f.value(), 1.0f, 0.001f);
    // Grab the cap 5 pixels below its center and move 74 pixels down: the value falls by 74 / travel.
    const f32 cap_center = b.y + 11;
    test::drag(root, {b.center().x, cap_center + 5}, {b.center().x, cap_center + 5 + 74});
    EXPECT_NEAR(f.value(), 1.0f - 74.0f / travel, 0.001f);
}

/// Checks the crossfader: horizontal, centered default, and a double click to the center.
TEST(Fader, Crossfader) {
    Root root(test::floor_dark());
    auto& f = place(root, std::make_unique<Fader>(FaderKind::crossfader, 0.1f, 260.0f));
    EXPECT_EQ(f.bounds().size(), (Size{260, 30}));
    test::click(root, {f.bounds().right() - 15, f.bounds().center().y});
    EXPECT_NEAR(f.value(), 1.0f, 0.001f);
    test::click(root, f.bounds().center(), 2);
    EXPECT_EQ(f.value(), 0.5f);
}

/// Checks that the tempo fader is bipolar with its default in the middle.
TEST(Fader, TempoIsBipolar) {
    Fader f(FaderKind::tempo, 0.4f, 300);
    EXPECT_TRUE(f.bipolar());
    EXPECT_EQ(f.default_value(), 0.5f);
}

/// Checks the pad: a click calls the function; the name is the title.
TEST(Pad, Clicks) {
    Root root(test::floor_dark());
    auto& p = place(root, std::make_unique<Pad>("1", "0:16.2", Color::hex(0xFF3B5C)));
    int clicks = 0;
    p.on_click([&] { ++clicks; });
    test::click(root, p.bounds().center());
    EXPECT_EQ(clicks, 1);
    EXPECT_EQ(p.bounds().height, 52);
    EXPECT_EQ(p.accessible_name(), "1");
}

/// Checks the label: its size follows the text and the role.
TEST(Label, SizeFollowsText) {
    Root root(test::floor_dark());
    auto& l = place(root, std::make_unique<Label>("Remaining", TextRole::caption));
    const f32 w = l.bounds().width;
    l.set_text("Remaining time");
    EXPECT_GT(l.measure(root.context(), {600, 400}).width, w);
    EXPECT_GT(Label::style_for(TextRole::display, root.context().theme()).width, 100);
    EXPECT_TRUE(Label::style_for(TextRole::value, root.context().theme()).tabular);
}

}  // namespace
}  // namespace dc::ui
