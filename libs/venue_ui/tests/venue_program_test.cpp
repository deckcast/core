// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_ui/venue_program.hpp>

#include <gtest/gtest.h>

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "db_test_util.hpp"
#include "fake_platform.hpp"
#include "test_window.hpp"

namespace {

using namespace dc::venue_ui;
using dc::venue_screens::ScreenService;
using dc::venue_screens::ScreenShow;
namespace ui = dc::ui;

/// Gives the fixed data of a small program.
VenueProgramInfo test_info() {
    return {.application = {.program = "deckcast-test", .title = "DeckCast Test", .product = ui::Product::vox},
            .name = "Test",
            .port = 0,
            .shows = {ScreenShow::song, ScreenShow::black}};
}

/// A program with a fake window system and a folder for the test.
class TestProgram final : public VenueProgram {
public:
    /// Keeps the check, which runs while the window is open.
    explicit TestProgram(std::function<void(VenueWindow&)> check)
        : VenueProgram(test_info()), check_(std::move(check)) {}

    /// Removes the folder.
    ~TestProgram() override {
        std::error_code ignored;
        std::filesystem::remove_all(folder_, ignored);
    }

    /// Uses the folder of the test.
    [[nodiscard]] std::filesystem::path settings_folder() const override { return folder_ / "settings"; }
    /// Uses the folder of the test.
    [[nodiscard]] std::filesystem::path screens_folder() const override { return folder_ / "screens"; }

protected:
    /// Checks the window, then closes it.
    dc::Result<void> start(ui::Window& to) override {
        auto started = VenueProgram::start(to);
        post([this] {
            check_(*window());
            quit();
        });
        return started;
    }
    /// Connects to the fake window system.
    dc::Result<std::unique_ptr<ui::App>> make_app() override {
        return ui::App::create(std::make_unique<ui::FakePlatform>(state_, 1.0F));
    }

private:
    std::filesystem::path folder_{std::filesystem::temp_directory_path() /
                                  ("dc_venue_program" + dc::db::test::running_test_name())};
    std::function<void(VenueWindow&)> check_;
    ui::FakeState state_;
};

/// The window has correct commands and the page of the screens.
TEST(VenueWindowTest, HasThePage) {
    dc::app::test::TestWindow test(ui::Theme::make(ui::Product::vox, ui::Mode::dark), {1100, 760});
    const auto service = ScreenService::offline({}).value();
    VenueWindow window(test.root, test.queue.post(), test_info(), service.get(), {});
    EXPECT_EQ(window.problems(), std::vector<std::string>{});
    ASSERT_NE(window.screens_page(), nullptr);
    EXPECT_TRUE(window.commands().run("view.screens"));
}

/// The window tells why the screens do not work.
TEST(VenueWindowTest, ShowsTheProblem) {
    dc::app::test::TestWindow test(ui::Theme::make(ui::Product::vox, ui::Mode::dark), {1100, 760});
    const VenueWindow window(test.root, test.queue.post(), test_info(), nullptr, "The port is in use.");
    EXPECT_EQ(window.screens_page(), nullptr);
    EXPECT_EQ(window.problems(), std::vector<std::string>{});
    const auto shows = [](const ui::Widget& from, const std::string& text, const auto& self) -> bool {
        for (const auto& child : from.children()) {
            if (child->accessible_name() == text || self(*child, text, self)) {
                return true;
            }
        }
        return false;
    };
    EXPECT_TRUE(shows(*test.root.content(), "The port is in use.", shows));
}

/// The program opens its window also when no web server is there, and closes with no fault.
TEST(VenueProgramTest, OpensAndCloses) {
    int checks = 0;
    TestProgram program([&checks](VenueWindow& window) {
        ++checks;
        EXPECT_EQ(window.problems(), std::vector<std::string>{});
    });
    const std::vector<const char*> arguments{"deckcast-test", "--port", "0"};
    EXPECT_EQ(program.run(static_cast<int>(arguments.size()), arguments.data()), 0);
    EXPECT_EQ(checks, 1);
    EXPECT_EQ(program.window(), nullptr);
}

/// The picture of the program needs no network.
TEST(VenueProgramTest, MakesAPicture) {
    TestProgram program([](VenueWindow& /*window*/) {});
    const auto file = std::filesystem::temp_directory_path() / "dc_venue_program.png";
    const std::string name = file.string();
    const std::vector<const char*> arguments{"deckcast-test", "--screenshot", name.c_str()};
    EXPECT_EQ(program.run(static_cast<int>(arguments.size()), arguments.data()), 0);
    EXPECT_TRUE(std::filesystem::exists(file));
    std::filesystem::remove(file);
}

}  // namespace
