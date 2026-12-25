// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/app/file_types_page.hpp>
#include <deckcast/app/form.hpp>

#include <gtest/gtest.h>

#include <vector>

#include "widget_finder.hpp"

namespace dc::app {
namespace {

/// Gives a project type and an image type.
FileTypeSet test_types() {
    FileTypeSet set;
    set.program = "deckcast-test";
    set.title = "DeckCast Test";
    set.types = {{"project", "Test project", {".testproject"}, {}, {}, FileTypeRole::owner},
                 {"image", "Test image", {".one", ".two"}, {}, {}, FileTypeRole::preferred}};
    return set;
}

/// Checks that the page calls the function only when the user changed the check box.
TEST(FileTypesPage, ChangesTheRegistration) {
    std::vector<bool> calls;
    FileTypesPage page(test_types(), false, [&](bool on) { calls.push_back(on); });
    EXPECT_EQ(page.name(), "File types");
    Form form;
    page.build(form);
    page.save();
    EXPECT_TRUE(calls.empty());
    auto* check = find_widget<ui::CheckBox>(form);
#if defined(__APPLE__)
    EXPECT_EQ(check, nullptr);
#else
    ASSERT_NE(check, nullptr);
    check->set_checked(true);
    page.save();
    page.save();
    check->set_checked(false);
    page.save();
    EXPECT_EQ(calls, (std::vector<bool>{true, false}));
#endif
}

}  // namespace
}  // namespace dc::app
