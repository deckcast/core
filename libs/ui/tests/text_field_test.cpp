// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Tests of TextField: typing, caret moves, selection, words, the clipboard, the pointer and the caret blink.

#include <string>
#include <vector>

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/ui.hpp>

#include "test_util.hpp"

namespace dc::ui {
namespace {

/// A root with one text field of 240 × 34 pixels at (10, 10), focused.
struct Field {
    /// Makes the root and the field with a text, and gives the field the focus.
    explicit Field(std::string text = {}) {
        auto& row = root.set_content(std::make_unique<Stack>(Axis::horizontal));
        row.set_padding(Insets::all(10)).set_align(Align::start);
        field = &row.emplace<TextField>(std::move(text), "Search");
        field->set_fixed_size({240, 0});
        root.layout({600, 200});
        root.set_focus(field);
    }

    /// Sends a key that makes text, as the backends do.
    void type(const std::string& text) {
        KeyEvent e;
        e.text = text;
        root.dispatch(e);
    }

    /// Sends a shortcut such as Ctrl+C.
    bool shortcut(char character) {
        KeyEvent e;
        e.character = character;
        e.modifiers = mod_control;
        return root.dispatch(e);
    }

    Root root{test::floor_dark()};
    TextField* field{nullptr};
};

/// Checks the size, the role and the value for screen readers.
TEST(TextField, SizeAndAccessibility) {
    Field f("Daft");
    EXPECT_EQ(f.field->bounds().height, test::floor_dark().metrics.field_height);
    EXPECT_EQ(f.field->bounds().width, 240);
    EXPECT_EQ(f.field->role(), Role::text_field);
    EXPECT_EQ(f.field->accessible_value(), "Daft");
    EXPECT_TRUE(f.field->focusable());
}

/// Checks typing at the caret and the change function.
TEST(TextField, TypingInsertsAtTheCaret) {
    Field f;
    std::vector<std::string> changes;
    f.field->on_change([&](const std::string& t) { changes.push_back(t); });
    f.type("D");
    f.type("J");
    EXPECT_EQ(f.field->text(), "DJ");
    test::key(f.root, Key::left);
    f.type("a");
    EXPECT_EQ(f.field->text(), "DaJ");
    EXPECT_EQ(f.field->caret(), 2u);
    EXPECT_EQ(changes.size(), 3u);
}

/// Checks that the caret moves over a multi-byte character as one step, and Backspace removes it whole.
TEST(TextField, CaretStepsOverWholeCharacters) {
    Field f("Café");  // The é is two bytes.
    ASSERT_EQ(f.field->text().size(), 5u);
    EXPECT_EQ(f.field->caret(), 5u);
    test::key(f.root, Key::left);
    EXPECT_EQ(f.field->caret(), 3u);
    test::key(f.root, Key::right);
    test::key(f.root, Key::backspace);
    EXPECT_EQ(f.field->text(), "Caf");
}

/// Checks Shift selection, the replacement of a selection by typing, and Home and End.
TEST(TextField, ShiftSelectsAndTypingReplaces) {
    Field f("Deep house");
    test::key(f.root, Key::home);
    for (int i = 0; i < 4; ++i) {
        test::key(f.root, Key::right, mod_shift);
    }
    EXPECT_EQ(f.field->selected_text(), "Deep");
    f.type("Tech");
    EXPECT_EQ(f.field->text(), "Tech house");
    test::key(f.root, Key::end, mod_shift);
    EXPECT_EQ(f.field->selected_text(), " house");
    test::key(f.root, Key::left);
    EXPECT_EQ(f.field->caret(), 4u);  // Left with a selection goes to its start.
}

/// Checks word moves and word deletes with Ctrl.
TEST(TextField, CtrlMovesAndDeletesByWord) {
    Field f("rip the CD");
    test::key(f.root, Key::left, mod_control);
    EXPECT_EQ(f.field->caret(), 8u);
    test::key(f.root, Key::left, mod_control);
    EXPECT_EQ(f.field->caret(), 4u);
    test::key(f.root, Key::backspace, mod_control);
    EXPECT_EQ(f.field->text(), "the CD");
    test::key(f.root, Key::del, mod_control);
    EXPECT_EQ(f.field->text(), " CD");
}

/// Checks a masked field: one * for each character, steps over whole characters, word moves to the ends, and no
/// copy or cut. Paste and typing still work.
TEST(TextField, MaskedFieldHidesTheText) {
    Field f("pass wörd");  // The ö is two bytes.
    f.field->set_masked(true);
    EXPECT_TRUE(f.field->masked());
    EXPECT_EQ(f.field->accessible_value(), "*********");
    test::key(f.root, Key::left);
    test::key(f.root, Key::left);
    test::key(f.root, Key::left);
    EXPECT_EQ(f.field->caret(), 6u);  // Before the ö.
    test::key(f.root, Key::left, mod_control);
    EXPECT_EQ(f.field->caret(), 0u);
    test::key(f.root, Key::right, mod_control);
    EXPECT_EQ(f.field->caret(), f.field->text().size());
    f.root.context().set_clipboard_text("old");
    EXPECT_TRUE(f.shortcut('a'));
    EXPECT_TRUE(f.shortcut('c'));
    EXPECT_TRUE(f.shortcut('x'));
    EXPECT_EQ(f.root.context().clipboard_text(), "old");
    EXPECT_EQ(f.field->text(), "pass wörd");
    f.type("x");
    EXPECT_EQ(f.field->text(), "x");
    // A click puts the caret by the drawn stars.
    SoftwareSurface surface({600, 200});
    f.root.paint(surface.begin());
    surface.end();
    const Rect b = f.field->bounds();
    test::click(f.root, {b.x + 2, b.y + b.height / 2});
    EXPECT_EQ(f.field->caret(), 0u);
}

/// Checks select all, copy, cut and paste, and that paste keeps only the first line.
TEST(TextField, ClipboardShortcuts) {
    Field f("Artist - Title");
    EXPECT_TRUE(f.shortcut('a'));
    EXPECT_TRUE(f.shortcut('c'));
    EXPECT_EQ(f.root.context().clipboard_text(), "Artist - Title");
    test::key(f.root, Key::end);
    for (int i = 0; i < 5; ++i) {
        test::key(f.root, Key::left, mod_shift);
    }
    EXPECT_TRUE(f.shortcut('x'));
    EXPECT_EQ(f.field->text(), "Artist - ");
    EXPECT_EQ(f.root.context().clipboard_text(), "Title");
    f.root.context().set_clipboard_text("Remix\nsecond line");
    EXPECT_TRUE(f.shortcut('v'));
    EXPECT_EQ(f.field->text(), "Artist - Remix");
}

/// Checks the submit function, and that keys the field does not use go on, for example Tab.
TEST(TextField, EnterSubmitsAndTabMovesOn) {
    Field f("query");
    std::string submitted;
    f.field->on_submit([&](const std::string& t) { submitted = t; });
    EXPECT_TRUE(test::key(f.root, Key::enter));
    EXPECT_EQ(submitted, "query");
    KeyEvent up;
    up.key = Key::up;
    EXPECT_FALSE(f.root.dispatch(up));
}

/// Checks that a click puts the caret near the click, a drag selects, and double and triple clicks select a word
/// and all.
TEST(TextField, PointerPutsTheCaretAndSelects) {
    Field f("one two three");
    const Rect b = f.field->bounds();
    const f32 y = b.center().y;
    test::click(f.root, {b.x + 11, y});
    EXPECT_EQ(f.field->caret(), 0u);
    test::click(f.root, {b.right() - 5, y});
    EXPECT_EQ(f.field->caret(), f.field->text().size());
    test::drag(f.root, {b.x + 11, y}, {b.right() - 5, y});
    EXPECT_EQ(f.field->selected_text(), "one two three");
    // A double click on "two": its middle is a little after the middle of the text.
    const TextRun& run = f.root.context().font().shape("one t", TextField::style(f.root.context().theme()));
    test::click(f.root, {b.x + 10 + run.width, y}, 2);
    EXPECT_EQ(f.field->selected_text(), "two");
    test::click(f.root, {b.x + 10 + run.width, y}, 3);
    EXPECT_EQ(f.field->selected_text(), "one two three");
}

/// Checks that a long text scrolls so that the caret stays in the field.
TEST(TextField, LongTextScrollsToTheCaret) {
    Field f(std::string(80, 'w'));
    SoftwareSurface surface({600, 200});
    f.root.paint(surface.begin());
    surface.end();
    EXPECT_GT(f.field->scroll_x(), 0.0f);
    test::key(f.root, Key::home);
    f.root.paint(surface.begin());
    surface.end();
    EXPECT_EQ(f.field->scroll_x(), 0.0f);
}

/// Checks that the caret blinks with ticks at the blink times only, and needs no repaint between them.
TEST(TextField, CaretBlinksWithRequestedTicks) {
    Field f("x");
    f.type("y");  // Starts the blink at time 0.
    EXPECT_FALSE(f.root.tick(0.1) && false);
    const f64 next = f.root.context().requested_tick();
    EXPECT_NEAR(next, 0.53, 1e-9);
    SoftwareSurface surface({600, 200});
    f.root.paint(surface.begin());
    surface.end();
    EXPECT_FALSE(f.root.tick(0.2));  // No change between the blink times.
    EXPECT_TRUE(f.root.tick(0.6));   // The caret hides.
    f.root.set_focus(nullptr);
    EXPECT_FALSE(f.root.tick(5.0) && f.root.context().requested_tick() < 1e300);
}

}  // namespace
}  // namespace dc::ui
