// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Tests of the form and of the dialogs with Save and Cancel.

#include <deckcast/app/form.hpp>

#include <gtest/gtest.h>

#include <memory>
#include <string>

namespace dc::app {
namespace {

/// Sends a key to the root.
void press(ui::Root& root, ui::Key key) {
    ui::KeyEvent e;
    e.key = key;
    (void)root.dispatch(e);
}

/// Checks that all fields start at the same place, and that the label is the name for screen readers.
TEST(Form, AlignsTheFields) {
    ui::Root root(ui::Theme::make(ui::Product::air, ui::Mode::dark));
    auto& form = root.set_content(std::make_unique<Form>());
    form.add_heading("Server");
    form.add_note("The help text.");
    auto& name = form.add_text("Name", "one", "hint");
    auto& kind = form.add_choice("A longer label", {"a", "b"}, 1);
    EXPECT_FALSE(form.add_check("On", false).checked());
    root.layout({500, 400});
    EXPECT_FLOAT_EQ(name.bounds().x, 128.0F);
    EXPECT_FLOAT_EQ(kind.bounds().x, 128.0F);
    EXPECT_FLOAT_EQ(name.bounds().right(), 500.0F);
    EXPECT_EQ(name.accessible_name(), "Name");
    EXPECT_EQ(kind.selected(), 1U);
}

/// Checks that a problem keeps the dialog open with the input, and that the next Save closes it.
TEST(FormDialog, StaysOpenOnAProblem) {
    ui::Root root(ui::Theme::make(ui::Product::air, ui::Mode::dark));
    root.set_content(std::make_unique<ui::Stack>());
    auto made = std::make_unique<FormDialog>("Connection");
    auto& dialog = *made;
    auto& port = dialog.form().add_text("Port", "x");
    std::string saved;
    dialog.on_save([&]() -> std::string {
        if (port.text() == "x") {
            return "The port is not a number.";
        }
        saved = port.text();
        return {};
    });
    ui::Dialog::show(root.context(), std::move(made));
    root.layout({800, 600});
    root.set_focus(&port);
    press(root, ui::Key::enter);
    ASSERT_EQ(root.popup_count(), 1U);
    EXPECT_EQ(dialog.problem(), "The port is not a number.");
    EXPECT_TRUE(saved.empty());
    port.set_text("80");
    press(root, ui::Key::enter);
    EXPECT_EQ(root.popup_count(), 0U);
    EXPECT_EQ(saved, "80");
}

}  // namespace
}  // namespace dc::app
