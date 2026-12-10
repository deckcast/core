// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Tests of the About box: the header, the pages, the components table, the notices, the clipboard buttons, and the
// read-only text fields.

#include <memory>
#include <string>

#include <gtest/gtest.h>

#include <deckcast/ui/ui.hpp>

#include "test_util.hpp"

namespace dc::ui {
namespace {

using test::click;
using test::key;

constexpr std::string_view kLicence = "GNU GENERAL PUBLIC LICENSE\nVersion 3, 29 June 2007\n";
constexpr std::string_view kZlibNotice = "Copyright (C) 1995-2024 Jean-loup Gailly and Mark Adler\n";

/// Gives About data with two components. The second component has no notice.
AboutInfo sample_info() {
    AboutInfo info;
    info.product = "DeckCast Label";
    info.version = "0.1.0";
    info.build = "52c03c5";
    info.description = "Tag editor";
    info.copyright = "Copyright (C) 2026 The DeckCast authors";
    info.repository = "https://github.com/deckcast/label";
    info.license = "GPL-3.0-or-later";
    info.license_text = kLicence;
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
        root.layout({1000, 900});
    }

    /// Shows the About box of the sample data, lays out the window and gives the view.
    AboutView& open() {
        dialog = &show_about(root.context(), sample_info());
        root.layout({1000, 900});
        AboutView* v = find_widget<AboutView>(*dialog, [](const AboutView&) { return true; });
        EXPECT_NE(v, nullptr);
        return *v;
    }

    Root root{test::floor_dark()};
    Dialog* dialog{nullptr};
};

/// Checks the title of the dialog and the first state: the components page with the notice of the first component.
TEST(About, OpensOnTheComponentsPage) {
    Fixture f;
    AboutView& v = f.open();
    EXPECT_EQ(f.dialog->title(), "About DeckCast Label");
    EXPECT_EQ(v.page(), AboutView::Page::components);
    EXPECT_EQ(v.shown_component(), 0u);
    EXPECT_EQ(v.components_table().row_count(), 2u);
    EXPECT_EQ(v.components_table().model().cell(0, 0), "zlib");
    EXPECT_EQ(v.components_table().model().cell(0, 1), "1.3.1");
    EXPECT_EQ(v.components_table().model().cell(1, 3), "Font");
    EXPECT_NE(v.notice_area().text().find("Licence: Zlib"), std::string::npos);
    EXPECT_NE(v.notice_area().text().find(kZlibNotice), std::string::npos);
    EXPECT_TRUE(v.notice_area().parent()->visible());
    EXPECT_FALSE(v.license_area().visible());
}

/// Checks that a component with no notice says so, and that an index out of range changes nothing.
TEST(About, ShowsTheSelectedComponent) {
    Fixture f;
    AboutView& v = f.open();
    v.show_component(1);
    EXPECT_EQ(v.shown_component(), 1u);
    EXPECT_NE(v.notice_area().text().find("No notice text is available."), std::string::npos);
    v.show_component(7);
    EXPECT_EQ(v.shown_component(), 1u);
}

/// Checks that the licence page shows the full licence text in a read-only field.
TEST(About, LicencePage) {
    Fixture f;
    AboutView& v = f.open();
    v.show_page(AboutView::Page::license);
    f.root.layout({1000, 900});
    EXPECT_EQ(v.page(), AboutView::Page::license);
    EXPECT_TRUE(v.license_area().visible());
    EXPECT_FALSE(v.notice_area().parent()->visible());
    EXPECT_EQ(v.license_area().text(), kLicence);
    EXPECT_TRUE(v.license_area().read_only());
    EXPECT_GT(v.license_area().bounds().height, 0.0f);
}

/// Checks that "Copy all notices" puts the notices on the clipboard and keeps the dialog open, and that "Close"
/// closes it.
TEST(About, CopyAllNoticesAndClose) {
    Fixture f;
    f.open();
    Button* copy = find_button(*f.dialog, "Copy all notices");
    ASSERT_NE(copy, nullptr);
    click(f.root, mid(copy->bounds()));
    const std::string clip = f.root.context().clipboard_text();
    EXPECT_EQ(clip, format_notices(sample_info()));
    EXPECT_EQ(f.root.popup_count(), 1u);
    Button* close = find_button(*f.dialog, "Close");
    ASSERT_NE(close, nullptr);
    click(f.root, mid(close->bounds()));
    EXPECT_EQ(f.root.popup_count(), 0u);
}

/// Checks that the focus starts on "Close", so that Enter closes the dialog, and that Esc closes it too.
TEST(About, EnterAndEscClose) {
    Fixture f;
    f.open();
    ASSERT_NE(dynamic_cast<Button*>(f.root.focused()), nullptr);
    EXPECT_EQ(static_cast<Button*>(f.root.focused())->text(), "Close");
    key(f.root, Key::enter);
    EXPECT_EQ(f.root.popup_count(), 0u);
    f.open();
    key(f.root, Key::escape);
    EXPECT_EQ(f.root.popup_count(), 0u);
}

/// Checks that "Copy link" puts the repository URL on the clipboard.
TEST(About, CopyLink) {
    Fixture f;
    f.open();
    Button* copy = find_button(*f.dialog, "Copy link");
    ASSERT_NE(copy, nullptr);
    click(f.root, mid(copy->bounds()));
    EXPECT_EQ(f.root.context().clipboard_text(), "https://github.com/deckcast/label");
}

/// Checks that a read-only text area does not change on typed text, Backspace, Enter or paste, and still copies.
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
