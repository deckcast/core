// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Tests of composed text from input methods and dead keys in the text fields and in the root.

#include <memory>
#include <string>

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/ui.hpp>

#include "platform/code_point_entry.hpp"
#include "test_util.hpp"

namespace dc::ui {
namespace {

using test::click;
using test::key;

/// A root with a one-line field, a notes field and a button.
struct ImeFixture {
    /// Makes the root and the widgets, and gives the focus to the one-line field.
    ImeFixture() {
        auto& col = root.set_content(std::make_unique<Stack>(Axis::vertical));
        col.set_align(Align::start);
        field = &col.emplace<TextField>("Set", "Title");
        field->set_fixed_size({240, 0});
        area = &col.emplace<TextArea>("", "Notes");
        area->set_fixed_size({200, 0});
        button = &col.emplace<Button>("Save");
        root.layout({400, 400});
        root.set_focus(field, true);
    }

    /// Sends composed text with the caret at the end.
    void compose(const std::string& text) {
        CompositionEvent e;
        e.text = text;
        e.caret = text.size();
        root.dispatch(e);
    }

    /// Ends the composition and sends the final text, as the backends do on a commit.
    void commit(const std::string& text) {
        root.dispatch(CompositionEvent{});
        KeyEvent e;
        e.text = text;
        root.dispatch(e);
    }

    Root root{test::floor_dark()};
    TextField* field{nullptr};
    TextArea* area{nullptr};
    Button* button{nullptr};
};

/// Checks that composed text shows at the caret but stays out of the text until the commit, and that the caret
/// rectangle moves to the end of the composed text.
TEST(Ime, FieldShowsCompositionUntilCommit) {
    ImeFixture f;
    std::string changed;
    f.field->on_change([&changed](const std::string& s) { changed = s; });
    const Rect before = f.field->caret_rect(f.root.context());
    f.compose("´");
    EXPECT_EQ(f.field->composition(), "´");
    EXPECT_EQ(f.field->text(), "Set");
    EXPECT_TRUE(changed.empty());
    const Rect during = f.field->caret_rect(f.root.context());
    EXPECT_GT(during.x, before.x);
    f.commit("é");
    EXPECT_EQ(f.field->composition(), "");
    EXPECT_EQ(f.field->text(), "Seté");
    EXPECT_EQ(changed, "Seté");
}

/// Checks that the first composed text replaces the selection, and that the composed caret is used.
TEST(Ime, CompositionReplacesSelection) {
    ImeFixture f;
    f.field->select_all();
    CompositionEvent e;
    e.text = "にほん";  // にほん, three characters of three bytes each.
    e.caret = 3;
    f.root.dispatch(e);
    EXPECT_EQ(f.field->text(), "");
    EXPECT_EQ(f.field->composition(), e.text);
    const Rect mid = f.field->caret_rect(f.root.context());
    e.caret = e.text.size();
    f.root.dispatch(e);
    EXPECT_GT(f.field->caret_rect(f.root.context()).x, mid.x);
    f.commit("日本");  // 日本
    EXPECT_EQ(f.field->text(), "日本");
    EXPECT_EQ(f.field->caret(), f.field->text().size());
}

/// Checks that a key without text during a composition is used and changes nothing, and that a real key ends the
/// composition before it acts.
TEST(Ime, KeysDuringComposition) {
    ImeFixture f;
    f.compose("k");
    EXPECT_TRUE(key(f.root, Key::other));
    EXPECT_EQ(f.field->composition(), "k");
    EXPECT_EQ(f.field->text(), "Set");
    key(f.root, Key::backspace);
    EXPECT_EQ(f.field->composition(), "");
    EXPECT_EQ(f.field->text(), "Se");
}

/// Checks that a focus change ends the composition in the old field, and that a widget that does not take text
/// gets no composed text.
TEST(Ime, FocusChangeEndsComposition) {
    ImeFixture f;
    f.compose("¨");
    f.root.set_focus(f.area);
    EXPECT_EQ(f.field->composition(), "");
    f.compose("¨");
    EXPECT_EQ(f.area->composition(), "¨");
    f.root.set_focus(f.button);
    EXPECT_EQ(f.area->composition(), "");
    CompositionEvent e;
    e.text = "x";
    EXPECT_FALSE(f.root.dispatch(e));
}

/// Checks the text input state of the root: on with the caret of the focused field, off for a button, and a new
/// reset count after a click during a composition.
TEST(Ime, TextInputState) {
    ImeFixture f;
    TextInputState s = f.root.text_input();
    EXPECT_TRUE(s.active);
    EXPECT_EQ(s.owner, f.field);
    EXPECT_TRUE(f.field->bounds().contains({s.caret.x, s.caret.y + 1}));
    f.compose("ka");
    const u32 resets = f.root.text_input().resets;
    click(f.root, f.field->bounds().center());
    EXPECT_EQ(f.field->composition(), "");
    EXPECT_EQ(f.root.text_input().resets, resets + 1);
    f.root.set_focus(f.button);
    s = f.root.text_input();
    EXPECT_FALSE(s.active);
    EXPECT_EQ(s.owner, nullptr);
}

/// Checks that the notes field wraps with the composed text in it, and drops it again on the commit.
TEST(Ime, AreaWrapsComposition) {
    ImeFixture f;
    f.root.set_focus(f.area);
    f.commit("Load the crates into the van");
    const usize lines = f.area->lines().size();
    f.compose(" before the soundcheck at six");
    EXPECT_GT(f.area->lines().size(), lines);
    EXPECT_EQ(f.area->text(), "Load the crates into the van");
    const Rect caret = f.area->caret_rect(f.root.context());
    EXPECT_GT(caret.y, f.area->bounds().y + 20);
    f.root.dispatch(CompositionEvent{});
    EXPECT_EQ(f.area->lines().size(), lines);
}

/// Makes a key press with a shortcut character, text and modifiers.
KeyEvent press(char character, std::string text = {}, u8 mods = mod_none, Key k = Key::other) {
    KeyEvent e;
    e.key = k;
    e.character = character;
    e.text = std::move(text);
    e.modifiers = mods;
    return e;
}

/// Checks the Ctrl+Shift+U entry: the composed text shows "u" and the digits, and Space puts the character in.
TEST(CodePointEntry, CtrlShiftU) {
    detail::CodePointEntry entry;
    EXPECT_FALSE(entry.key(press('u', "u")).used);
    EXPECT_FALSE(entry.key(press('u', {}, mod_control)).used);
    auto step = entry.key(press('u', {}, mod_control | mod_shift));
    ASSERT_TRUE(step.used);
    EXPECT_EQ(step.composition.text, "u");
    (void)entry.key(press('e', "E", mod_control | mod_shift));
    step = entry.key(press('9', "("));
    EXPECT_EQ(step.composition.text, "ue9");
    step = entry.key(press(0, " ", mod_none, Key::space));
    EXPECT_TRUE(step.has_composition);
    EXPECT_EQ(step.composition.text, "");
    EXPECT_EQ(step.commit, "\u00E9");
    EXPECT_FALSE(entry.active());
}

/// Checks emoji above U+FFFF, Backspace, the digit limit, Esc, and code points that are not characters.
TEST(CodePointEntry, LimitsAndCancel) {
    detail::CodePointEntry entry;
    (void)entry.begin("U+");
    for (char c : std::string("1f600")) {
        (void)entry.digit(c);
    }
    EXPECT_EQ(entry.finish().commit, "\U0001F600");
    (void)entry.begin("U+");
    for (char c : std::string("12345678")) {
        (void)entry.digit(c);
    }
    EXPECT_EQ(entry.digits(), "123456");
    EXPECT_EQ(entry.finish().commit, "");  // Above U+10FFFF.
    (void)entry.begin("U+");
    (void)entry.digit('d');
    (void)entry.digit('8');
    (void)entry.digit('0');
    (void)entry.digit('0');
    EXPECT_EQ(entry.finish().commit, "");  // A surrogate.
    (void)entry.begin("u");
    (void)entry.digit('4');
    EXPECT_EQ(entry.backspace().composition.text, "u");
    auto step = entry.backspace();
    EXPECT_TRUE(step.has_composition);
    EXPECT_FALSE(entry.active());
    (void)entry.key(press('u', {}, mod_control | mod_shift));
    step = entry.key(press(0, {}, mod_none, Key::escape));
    EXPECT_TRUE(step.used);
    EXPECT_EQ(step.commit, "");
    EXPECT_FALSE(entry.active());
}

/// Checks that the composition of an entry shows in a field and that the character goes in.
TEST(CodePointEntry, FieldShowsTheDigits) {
    ImeFixture f;
    detail::CodePointEntry entry;
    /// Sends the step of the entry to the root, as a backend does.
    const auto send = [&f](const detail::CodePointEntry::Step& step) {
        if (step.has_composition) {
            f.root.dispatch(step.composition);
        }
        if (!step.commit.empty()) {
            KeyEvent e;
            e.text = step.commit;
            f.root.dispatch(e);
        }
    };
    send(entry.key(press('u', {}, mod_control | mod_shift)));
    send(entry.key(press('2', "2")));
    send(entry.key(press('6', "6")));
    send(entry.key(press('6', "6")));
    send(entry.key(press('b', "b")));
    EXPECT_EQ(f.field->composition(), "u266b");
    send(entry.key(press(0, {}, mod_none, Key::enter)));
    EXPECT_EQ(f.field->composition(), "");
    EXPECT_EQ(f.field->text(), "Set\u266B");
}

}  // namespace
}  // namespace dc::ui
