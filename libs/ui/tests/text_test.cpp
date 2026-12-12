// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Tests of line wrapping, wrapped labels, the multi-line text field and the lyrics display.

#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/ui.hpp>

#include "test_util.hpp"

namespace dc::ui {
namespace {

using test::key;
using test::pointer;

/// Gives the texts of the wrapped lines.
std::vector<std::string> line_texts(const std::string& text, const std::vector<TextLine>& lines) {
    std::vector<std::string> out;
    for (const TextLine& l : lines) {
        out.push_back(text.substr(l.begin, l.end - l.begin));
    }
    return out;
}

/// Gives the width of a text in the body style.
f32 width_of(const std::string& text) {
    return Font::builtin()->shape(text, TextStyle{14, 400}).width;
}

/// Checks that lines break after spaces, that no line is wider than the limit, and that the offsets join up.
TEST(Wrap, BreaksAtSpaces) {
    const std::string text = "Under the neon light we sing until the morning comes";
    auto font = Font::builtin();
    const f32 limit = width_of("Under the neon light") + 1;
    const auto lines = wrap_text(*font, text, TextStyle{14, 400}, limit);
    ASSERT_GE(lines.size(), 3u);
    EXPECT_EQ(line_texts(text, lines)[0], "Under the neon light");
    for (usize i = 0; i < lines.size(); ++i) {
        EXPECT_LE(lines[i].width, limit);
        if (i + 1 < lines.size()) {
            EXPECT_EQ(lines[i].next, lines[i + 1].begin);
            EXPECT_EQ(text[lines[i].end], ' ');  // The space is not part of the line.
        }
    }
    EXPECT_EQ(lines.back().next, text.size());
    EXPECT_NEAR(lines[0].width, width_of("Under the neon light"), 0.5f);
}

/// Checks that line feeds start new lines, and that empty paragraphs and a final line feed give empty lines.
TEST(Wrap, LineFeeds) {
    const std::string text = "Intro\n\nVerse one\r\nChorus\n";
    auto font = Font::builtin();
    const auto lines = wrap_text(*font, text, TextStyle{14, 400}, 1000);
    EXPECT_EQ(line_texts(text, lines), (std::vector<std::string>{"Intro", "", "Verse one", "Chorus", ""}));
    EXPECT_EQ(lines[2].next, lines[3].begin);
    EXPECT_EQ(lines.back().begin, text.size());
    EXPECT_FLOAT_EQ(lines[1].width, 0);
    EXPECT_EQ(wrap_text(*font, "", TextStyle{14, 400}, 100).size(), 1u);
}

/// Checks that a word wider than the limit breaks between glyphs, and that a hyphen is a break chance.
TEST(Wrap, LongWordsAndHyphens) {
    auto font = Font::builtin();
    const std::string word = "Supercalifragilistic";
    const f32 limit = width_of("Supercali") + 1;
    const auto lines = wrap_text(*font, word, TextStyle{14, 400}, limit);
    ASSERT_GE(lines.size(), 2u);
    std::string joined;
    for (const std::string& s : line_texts(word, lines)) {
        joined += s;
    }
    EXPECT_EQ(joined, word);
    for (const TextLine& l : lines) {
        EXPECT_LE(l.width, limit);
        EXPECT_GT(l.end, l.begin);
    }
    const std::string dashed = "warm-up mix";
    const auto d = wrap_text(*font, dashed, TextStyle{14, 400}, width_of("warm-up") + 1);
    EXPECT_EQ(line_texts(dashed, d), (std::vector<std::string>{"warm-up", "mix"}));
    const auto d2 = wrap_text(*font, dashed, TextStyle{14, 400}, width_of("warm-u"));
    EXPECT_EQ(line_texts(dashed, d2)[0], "warm-");
}

/// Checks that a wrapped label gets taller in a narrow parent.
TEST(Label, WrapsInItsWidth) {
    Root root{test::floor_dark()};
    auto& col = root.set_content(std::make_unique<Stack>(Axis::vertical));
    auto& one = col.emplace<Label>("Settings (Ctrl+,). Change audio, MIDI and library options.");
    auto& many = col.emplace<Label>("Settings (Ctrl+,). Change audio, MIDI and library options.");
    many.set_wrap(true);
    root.layout({160, 400});
    EXPECT_GT(many.bounds().height, 2.5f * one.bounds().height);
}

/// A root with a notes field of 300 logical pixels.
struct AreaFixture {
    /// Makes the root and the field, and gives it the focus.
    explicit AreaFixture(std::string text = {}) {
        auto& col = root.set_content(std::make_unique<Stack>(Axis::vertical));
        col.set_align(Align::start);
        area = &col.emplace<TextArea>(std::move(text), "Notes");
        area->set_fixed_size({300, 0});
        root.layout({400, 400});
        root.set_focus(area, true);
    }

    /// Types a text as one key event.
    void type(const std::string& s) {
        KeyEvent e;
        e.text = s;
        root.dispatch(e);
    }

    Root root{test::floor_dark()};
    TextArea* area{nullptr};
};

/// Checks that Enter adds a line, and that Up, Down, Home and End move by lines.
TEST(TextArea, TypingAndLineMoves) {
    AreaFixture f;
    std::string changed;
    f.area->on_change([&changed](const std::string& s) { changed = s; });
    f.type("Bring the USB");
    key(f.root, Key::enter);
    f.type("Soundcheck 18:00");
    EXPECT_EQ(f.area->text(), "Bring the USB\nSoundcheck 18:00");
    EXPECT_EQ(changed, f.area->text());
    EXPECT_EQ(f.area->lines().size(), 2u);
    EXPECT_EQ(f.area->caret_line(), 1u);
    key(f.root, Key::home);
    EXPECT_EQ(f.area->caret(), 14u);
    key(f.root, Key::up);
    EXPECT_EQ(f.area->caret(), 0u);
    key(f.root, Key::end);
    EXPECT_EQ(f.area->caret(), 13u);
    key(f.root, Key::down, mod_shift);
    EXPECT_EQ(f.area->caret_line(), 1u);
    EXPECT_EQ(f.area->anchor(), 13u);
    EXPECT_EQ(f.area->selected_text().substr(0, 2), "\nS");
    key(f.root, Key::end, mod_shift);
    key(f.root, Key::del);
    EXPECT_EQ(f.area->text(), "Bring the USB");
}

/// Checks that Ctrl+Enter submits and does not add a line, and that a paste keeps its lines without CR.
TEST(TextArea, SubmitAndPaste) {
    AreaFixture f("Set list");
    std::string submitted;
    f.area->on_submit([&submitted](const std::string& s) { submitted = s; });
    key(f.root, Key::enter, mod_control);
    EXPECT_EQ(submitted, "Set list");
    f.root.context().set_clipboard_text("\r\n1. Opener\r\n2. Closer");
    KeyEvent paste;
    paste.character = 'v';
    paste.modifiers = mod_control;
    f.root.dispatch(paste);
    EXPECT_EQ(f.area->text(), "Set list\n1. Opener\n2. Closer");
    EXPECT_EQ(f.area->lines().size(), 3u);
}

/// Checks that long text wraps at the field width, and that the field scrolls to keep the caret in view.
TEST(TextArea, WrapsAndScrolls) {
    std::string text;
    for (int i = 0; i < 12; ++i) {
        text += "Line " + std::to_string(i + 1) + " of the notes\n";
    }
    text += "The last line is long enough to wrap at the width of three hundred pixels, more than once.";
    AreaFixture f(text);
    const auto& lines = f.area->lines();
    EXPECT_GE(lines.size(), 15u);
    EXPECT_GT(f.area->scroll_y(), 0);  // The caret is at the end.
    key(f.root, Key::home, mod_control);
    EXPECT_EQ(f.area->caret(), 0u);
    EXPECT_FLOAT_EQ(f.area->scroll_y(), 0);
    f.root.dispatch([&] {
        PointerEvent e = pointer(PointerType::wheel, f.area->bounds().center(), PointerButton::none);
        e.wheel = {0, 1};
        return e;
    }());
    EXPECT_GT(f.area->scroll_y(), 0);
}

/// Checks that a click puts the caret on the line under the pointer, and that a triple click selects a paragraph.
TEST(TextArea, PointerPlacesCaret) {
    AreaFixture f("First line\nSecond line\nThird line");
    const Rect b = f.area->bounds();
    const f32 lh = line_height(TextStyle{14, 400});
    f.root.dispatch(pointer(PointerType::down, {b.x + 11, b.y + 8 + lh * 1.5f}));
    f.root.dispatch(pointer(PointerType::up, {b.x + 11, b.y + 8 + lh * 1.5f}));
    EXPECT_EQ(f.area->caret(), 11u);
    f.root.dispatch(pointer(PointerType::down, {b.x + 40, b.y + 8 + lh * 2.5f}, PointerButton::left, 3));
    EXPECT_EQ(f.area->selected_text(), "Third line");
}

/// Makes three lyric lines: two close together, then one after a pause of 8 seconds.
std::vector<LyricLine> song() {
    std::vector<LyricLine> lines;
    lines.push_back(LyricLine::from_text("Under the neon light we", 10, 13));
    lines.push_back(LyricLine::from_text("sing until the morning comes", 13.2, 16));
    lines.push_back(LyricLine::from_text("and then we go", 24, 26));
    return lines;
}

/// Checks the current line, the sung words and the count-down at times in the song.
TEST(LyricsView, FollowsTheTime) {
    LyricsView v(song());
    v.set_time(0);
    EXPECT_EQ(v.current_line(), 0);
    EXPECT_EQ(v.sung_words(), 0u);
    EXPECT_EQ(v.countdown_dots(), 0);  // The song starts after 10 s, but the count-down shows only after a pause.
    v.set_time(7.5);
    EXPECT_EQ(v.countdown_dots(), 2);
    v.set_time(9.9);
    EXPECT_EQ(v.countdown_dots(), 4);
    v.set_time(11.3);
    EXPECT_EQ(v.current_line(), 0);
    EXPECT_EQ(v.sung_words(), 3u);
    EXPECT_EQ(v.countdown_dots(), 0);
    v.set_time(13.1);  // In the hold time of line 0.
    EXPECT_EQ(v.current_line(), 0);
    EXPECT_EQ(v.sung_words(), 5u);
    v.set_time(13.2);
    EXPECT_EQ(v.current_line(), 1);
    EXPECT_EQ(v.sung_words(), 1u);
    EXPECT_EQ(v.accessible_name(), "sing until the morning comes");
    v.set_time(18);
    EXPECT_EQ(v.current_line(), 2);
    EXPECT_EQ(v.sung_words(), 0u);
    EXPECT_EQ(v.countdown_dots(), 0);
    v.set_time(21.5);
    EXPECT_EQ(v.countdown_dots(), 2);
    v.set_time(40);
    EXPECT_EQ(v.current_line(), -1);
}

}  // namespace
}  // namespace dc::ui
