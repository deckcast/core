// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Golden-image tests of the frame. To make new golden images after an intended change, run the tests with
// DC_UI_UPDATE_GOLDEN=1 and check the new PNG files in tests/golden before you commit them.

#include <deckcast/app/application.hpp>
#include <deckcast/app/settings_window.hpp>

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

#include "golden_compare.hpp"

namespace dc::app {
namespace {

/// A window with some commands and one page.
class SampleWindow final : public MainWindow {
public:
    /// Builds the window with the functions of a program.
    explicit SampleWindow(ui::Root& root) : MainWindow(root, {}) {
        add_app_commands("Quit", "DeckCast Air");
        add_command({.id = "view.1", .label = "Auto DJ", .hot_key = "Ctrl+1", .action = [] {}});
        add_command({.id = "view.2", .label = "Live talk", .hot_key = "Ctrl+2", .action = [] {}});
        add_menus({{"File", {"app.settings", "-", "app.exit"}},
                   {"View", {{"Pages", {"view.1", "view.2"}}, "-", "app.mode"}},
                   {"Help", {"app.about"}}});
        auto& tabs = add_header().emplace<PageTabs>(commands(), std::vector<std::string>{"view.1", "view.2"});
        use_navigation(tabs);
        auto& pages = add_body<PageStack>();
        pages.add_page().emplace<ui::Label>("The first page");
        use_pages(pages);
        add_status_bar();
        show_page(0);
        set_actions({.product = ui::Product::air,
                     .appearance = [] { return Appearance{.accent = ui::Product::air}; },
                     .set_appearance = [](const Appearance&) {},
                     .save_hot_keys = [](const HotKeys&) {}});
    }
};

/// Draws the settings window at a page over the sample window.
ui::Image draw_settings(ui::Mode mode, const char* page) {
    ui::Root root(ui::Theme::make(ui::Product::air, mode));
    SampleWindow window(root);
    root.layout({900, 620});
    EXPECT_NE(window.show_settings(page), nullptr);
    return draw_root(root, {900, 620}, 1.0F);
}

/// Checks the page for the look, in dark mode.
TEST(FrameGolden, AppearancePage) {
    ui::expect_golden(draw_settings(ui::Mode::dark, "Appearance"), DC_APP_GOLDEN_DIR, "settings_appearance_dark.png");
}

/// Checks the page for the hot keys, in light mode.
TEST(FrameGolden, HotKeysPage) {
    ui::expect_golden(draw_settings(ui::Mode::light, "Hot keys"), DC_APP_GOLDEN_DIR, "settings_hot_keys_light.png");
}

}  // namespace
}  // namespace dc::app
