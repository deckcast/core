// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Tests of the About box and of the "Open source libraries" dialog, and of the read-only text area.

#include <memory>
#include <string>

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/ui.hpp>

#include "test_util.hpp"

namespace dc::ui {
namespace {

using test::click;
using test::key;

constexpr std::string_view kLicence = "GNU GENERAL PUBLIC LICENSE\nVersion 3, 29 June 2007\n";
constexpr std::string_view kCoreLicence = "Core licence text: GNU GENERAL PUBLIC LICENSE\n";
constexpr std::string_view kZlibNotice = "Copyright (C) 1995-2024 Jean-loup Gailly and Mark Adler\n";

/// Gives About data with two components. The second component has no notice.
AboutInfo sample_info() {
    AboutInfo info;
    info.product = "DeckCast Label";
    info.version = "0.1.0";
    info.build = "52c03c5";
    info.core_version = "0.1.0";
    info.core_build = "42acd4b";
    info.description = "Music tag editor";
    info.repository = "https://github.com/deckcast/label";
    info.license = "GPL-3.0-or-later";
    info.license_text = kLicence;
    info.core_license = "GPL-3.0-or-later";
    info.core_license_text = kCoreLicence;
    info.components.push_back({"zlib", "1.3.1", "Zlib", "https://www.zlib.net/", "library", kZlibNotice});
    info.components.push_back({"Archivo", "", "OFL-1.1", "", "font", {}});
    return info;
}

/// Gives the middle of a rectangle.
Point mid(const Rect& r) {
    return {r.x + r.width / 2, r.y + r.height / 2};
}

/// Finds the first widget of a type in a tree, depth first, for which a test gives true. Gives nullptr when there is
/// no such widget.
template <class T, class Test>
T* find_widget(Widget& w, const Test& test) {
    if (auto* t = dynamic_cast<T*>(&w); t != nullptr && test(*t)) {
        return t;
    }
    for (const auto& child : w.children()) {
        if (T* found = find_widget<T>(*child, test); found != nullptr) {
            return found;
        }
    }
    return nullptr;
}

/// Finds the button with a text in a dialog.
Button* find_button(Dialog& d, std::string_view text) {
    return find_widget<Button>(d, [text](const Button& b) { return b.text() == text; });
}

/// Tells if a widget tree has a label with a text.
bool has_label(Widget& w, std::string_view text) {
    return find_widget<Label>(w, [text](const Label& l) { return l.text() == text; }) != nullptr;
}

/// Sends Ctrl and a letter key, such as Ctrl+C.
bool ctrl_key(Root& root, char letter) {
    KeyEvent e;
    e.key = Key::other;
    e.character = letter;
    e.modifiers = mod_control;
    return root.dispatch(e);
}

/// A root of 1000 × 900 with one button, the size of a program window.
struct Fixture {
    /// Makes the root.
    Fixture() {
        root.set_content(std::make_unique<Button>("Page"));
        root.layout(kSize);
    }

    /// Shows the About box of the sample data and lays out the window.
    Dialog& open() {
        Dialog& d = show_about(root.context(), sample_info());
        root.layout(kSize);
        return d;
    }

    /// Opens the libraries dialog with the button of the About box, and gives its view.
    LibrariesView& open_libraries() {
        Dialog& about = open();
        Button* button = find_button(about, "Open source libraries");
        EXPECT_NE(button, nullptr);
        click(root, mid(button->bounds()));
        root.layout(kSize);
        LibrariesView* v = nullptr;
        for (usize i = 0; i < root.popup_count() && v == nullptr; ++i) {
            v = find_widget<LibrariesView>(root.popup(i), [](const LibrariesView&) { return true; });
        }
        EXPECT_NE(v, nullptr);
        return *v;
    }

    static constexpr Size kSize{1000, 900};
    Root root{test::floor_dark()};
};

/// Checks the credit line with one year and with a range of years.
TEST(About, CreditLine) {
    AboutInfo info;
    EXPECT_EQ(about_credit_line(info, 2026), "Built by the DeckCast authors, 2026");
    EXPECT_EQ(about_credit_line(info, 2025), "Built by the DeckCast authors, 2026");
    EXPECT_EQ(about_credit_line(info, 2028), "Built by the DeckCast authors, 2026–2028");
}

/// Checks the About box: the title, the product mark, the word mark, the two version lines, and the credit line with
/// the DeckCast symbol.
TEST(About, ShowsNameVersionsAndCredit) {
    Fixture f;
    Dialog& d = f.open();
    EXPECT_EQ(d.title(), "About DeckCast Label");
    const AboutLogo* logo = find_widget<AboutLogo>(d, [](const AboutLogo&) { return true; });
    ASSERT_NE(logo, nullptr);
    EXPECT_EQ(logo->mark(), Mark::label);
    EXPECT_NE(find_widget<WordMark>(d, [](const WordMark& w) { return w.name() == "DeckCast Label"; }), nullptr);
    EXPECT_NE(find_widget<BrandMark>(d, [](const BrandMark& m) { return m.mark() == Mark::deckcast; }), nullptr);
    EXPECT_TRUE(has_label(d, "Version 0.1.0 (52c03c5)"));
    EXPECT_TRUE(has_label(d, "Core version 0.1.0 (42acd4b)"));
    EXPECT_TRUE(has_label(d, about_credit_line(sample_info(), current_year())));
}

/// Checks that "Open source libraries" is on the left of the footer and "Close" on the right, and that the focus
/// starts on Close, so that Enter closes the box.
TEST(About, ButtonsAndFocus) {
    Fixture f;
    Dialog& d = f.open();
    Button* libraries = find_button(d, "Open source libraries");
    Button* close = find_button(d, "Close");
    ASSERT_NE(libraries, nullptr);
    ASSERT_NE(close, nullptr);
    EXPECT_LT(libraries->bounds().x, d.bounds().x + d.bounds().width / 2);
    EXPECT_GT(close->bounds().x, d.bounds().x + d.bounds().width / 2);
    EXPECT_FLOAT_EQ(libraries->bounds().y, close->bounds().y);
    EXPECT_EQ(f.root.focused(), close);
    key(f.root, Key::enter);
    EXPECT_EQ(f.root.popup_count(), 0u);
}

/// Checks that the libraries dialog opens above the About box, lists the program first and core second, and shows
/// the licence text of the program.
TEST(About, LibrariesListsTheProgramThenCore) {
    Fixture f;
    LibrariesView& v = f.open_libraries();
    EXPECT_EQ(f.root.popup_count(), 2u);
    EXPECT_EQ(v.list().row_count(), 4u);
    EXPECT_EQ(v.list().model().cell(0, 0), "DeckCast Label");
    EXPECT_EQ(v.list().model().cell(1, 0), "DeckCast core");
    EXPECT_EQ(v.list().model().cell(1, 1), "0.1.0");
    EXPECT_EQ(v.list().model().cell(2, 0), "zlib");
    EXPECT_EQ(v.list().model().cell(2, 1), "1.3.1");
    EXPECT_EQ(v.shown_row(), 0u);
    EXPECT_NE(v.text_area().text().find(kLicence), std::string::npos);
    EXPECT_NE(v.text_area().text().find("Web page: https://github.com/deckcast/label"), std::string::npos);
    EXPECT_TRUE(v.text_area().read_only());
    // The list is on the left of the text.
    EXPECT_LT(v.list().bounds().right(), v.text_area().bounds().x);
}

/// Checks that a row shows the licence text of its library, and that a library with no text says so.
TEST(About, LibrariesShowsTheSelectedLibrary) {
    Fixture f;
    LibrariesView& v = f.open_libraries();
    v.show_row(1);
    EXPECT_EQ(v.shown_row(), 1u);
    EXPECT_NE(v.text_area().text().find("DeckCast core 0.1.0"), std::string::npos);
    EXPECT_NE(v.text_area().text().find(kCoreLicence), std::string::npos);
    v.show_row(2);
    EXPECT_NE(v.text_area().text().find("Licence: Zlib"), std::string::npos);
    EXPECT_NE(v.text_area().text().find(kZlibNotice), std::string::npos);
    v.show_row(3);
    EXPECT_NE(v.text_area().text().find("No licence text is available."), std::string::npos);
    v.show_row(9);
    EXPECT_EQ(v.shown_row(), 3u);
}

/// Checks that "Copy all" puts all notices on the clipboard, and that Close goes back to the About box.
TEST(About, LibrariesCopyAllAndClose) {
    Fixture f;
    f.open_libraries();
    Dialog& top = static_cast<Dialog&>(f.root.popup(f.root.popup_count() - 1));
    Button* copy = find_button(top, "Copy all");
    ASSERT_NE(copy, nullptr);
    click(f.root, mid(copy->bounds()));
    EXPECT_EQ(f.root.context().clipboard_text(), format_notices(sample_info()));
    EXPECT_EQ(f.root.popup_count(), 2u);
    key(f.root, Key::escape);
    EXPECT_EQ(f.root.popup_count(), 1u);
}

/// Checks that a read-only text area does not change on typed text, Backspace, Enter, cut or paste, and still
/// copies.
TEST(TextAreaReadOnly, KeepsTheText) {
    Root root{test::floor_dark()};
    auto& area = root.set_content(std::make_unique<TextArea>("Fixed text"));
    area.set_read_only(true);
    root.layout({400, 200});
    root.set_focus(&area);
    EXPECT_FALSE(area.takes_text());
    KeyEvent typed;
    typed.key = Key::other;
    typed.text = "x";
    EXPECT_FALSE(root.dispatch(typed));
    key(root, Key::backspace);
    EXPECT_FALSE(key(root, Key::enter));
    ctrl_key(root, 'a');
    root.context().set_clipboard_text("pasted");
    ctrl_key(root, 'v');
    ctrl_key(root, 'x');
    EXPECT_EQ(area.text(), "Fixed text");
    ctrl_key(root, 'a');
    ctrl_key(root, 'c');
    EXPECT_EQ(root.context().clipboard_text(), "Fixed text");
}

}  // namespace
}  // namespace dc::ui
