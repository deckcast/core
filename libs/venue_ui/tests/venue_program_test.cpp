// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_ui/venue_program.hpp>

#include <deckcast/base/settings.hpp>
#include <deckcast/net/http.hpp>
#include <deckcast/server/local_server.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "db_test_util.hpp"
#include "fake_platform.hpp"
#include "guest_page_window.hpp"
#include "quiz_page_window.hpp"
#include "test_window.hpp"

namespace {

using namespace dc::venue_ui;
using dc::venue::GuestStore;
using dc::venue::NightStore;
using dc::venue::QuizStore;
using dc::venue::TextState;
using dc::venue_screens::ScreenService;
using dc::venue_screens::ScreenShow;
using dc::venue_web::GuestService;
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
    /// Uses a new database.
    [[nodiscard]] dc::Result<dc::db::Config> database() const override {
        std::filesystem::create_directories(folder_);
        dc::db::Config config;
        config.file = folder_ / "deckcast.sqlite";
        return config;
    }
    /// Gives the services.
    using VenueProgram::services;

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

/// Gives the time of the program.
dc::s64 now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}

/// A window that a test moves by one second.
class TestVenueWindow final : public VenueWindow {
public:
    using VenueWindow::on_tick;
    using VenueWindow::VenueWindow;
};

/// A window with all its services on one database, and with no network.
class VenueWindowTest : public ::testing::Test {
protected:
    /// Gives a window system for the test.
    VenueWindowTest() { config_.file = file_.path(); }

    /// Opens the services, then the window.
    TestVenueWindow& open() {
        services_.screens = ScreenService::offline({}).value();
        services_.guests =
            GuestService::open(config_, {.app = "vox", .site = {}, .songs = {}, .songs_to_sing = {}}).value();
        services_.nights = NightStore::open(config_, "vox").value();
        services_.phones = test::open_stores(config_, "vox");
        services_.quiz = QuizStore::open(config_, "vox").value();
        window_ = std::make_unique<TestVenueWindow>(test_.root, test_.queue.post(), test_info(), services_);
        return *window_;
    }

    /// Does one second of work, and waits for the answers of the database.
    void tick() {
        window_->on_tick();
        for (int i = 0; i < 2; ++i) {
            test_.queue.settle(window_->night_page()->link());
            test_.queue.settle(window_->guest_page()->link());
            test_.queue.settle(window_->quiz_page()->link());
            test_.queue.settle(window_->screens_page()->link());
        }
        test_.layout();
    }

    /// Tells if a widget below another one has a text.
    [[nodiscard]] static bool shows(const ui::Widget& from, const std::string& text) {
        return std::ranges::any_of(from.children(), [&text](const auto& child) {
            return child->accessible_name() == text || shows(*child, text);
        });
    }

    dc::app::test::TestWindow test_{ui::Theme::make(ui::Product::vox, ui::Mode::dark), {1200, 860}};
    dc::db::test::TempDatabase file_{"venue_window"};
    dc::db::Config config_;
    VenueServices services_;
    std::unique_ptr<TestVenueWindow> window_;
};

/// The window has correct commands and all the pages.
TEST_F(VenueWindowTest, HasThePages) {
    const VenueWindow& window = open();
    EXPECT_EQ(window.problems(), std::vector<std::string>{});
    ASSERT_NE(window.night_page(), nullptr);
    ASSERT_NE(window.guest_page(), nullptr);
    ASSERT_NE(window.screens_page(), nullptr);
    // There are no songs, so the page has no switch for them.
    EXPECT_FALSE(shows(*test_.root.content(), "Sign up to sing"));
    EXPECT_TRUE(shows(*test_.root.content(), "Send a message to the screens"));
    for (const char* command : {"view.guests", "view.quiz", "view.screens", "view.night"}) {
        EXPECT_TRUE(window_->commands().run(command)) << command;
    }
}

/// The window tells why the screens and the database do not work.
TEST_F(VenueWindowTest, ShowsTheProblems) {
    services_.screens_problem = "The port is in use.";
    services_.database_problem = "The file is locked.";
    const VenueWindow window(test_.root, test_.queue.post(), test_info(), services_);
    EXPECT_EQ(window.screens_page(), nullptr);
    EXPECT_EQ(window.night_page(), nullptr);
    EXPECT_EQ(window.guest_page(), nullptr);
    EXPECT_EQ(window.quiz_page(), nullptr);
    EXPECT_EQ(window.problems(), std::vector<std::string>{});
    EXPECT_TRUE(shows(*test_.root.content(), "The port is in use."));
    EXPECT_TRUE(shows(*test_.root.content(), "The file is locked."));
}

/// The phones use the present night, and an approved message goes to the screens.
TEST_F(VenueWindowTest, ShowsAMessageOfAGuest) {
    const dc::s64 start = now_ms();
    const auto night = NightStore::open(config_, "floor")
                           .value()
                           ->add_night({0, "Friday", "The Anchor", start, start + 14'400'000})
                           .value();
    open();
    tick();
    tick();
    const auto page = [this](const char* method, const char* path, const std::string& body) {
        dc::server::Api api;
        services_.guests->add_routes(api.router);
        dc::server::LocalServer server(std::move(api));
        EXPECT_TRUE(server.start().ok());
        dc::server::HttpRequest request;
        request.method = method;
        request.path = path;
        request.body = body;
        request.headers = {{"content-type", "application/json"}, {"cookie", "dc_guest=" + std::string(64, 'a')}};
        return server.send(request).body;
    };
    EXPECT_NE(page("GET", "/tonight/state", "").find("The Anchor"), std::string::npos);
    EXPECT_NE(page("POST", "/tonight/name", R"({"name":"Ana"})").find("done"), std::string::npos);
    EXPECT_NE(page("POST", "/tonight/messages", R"({"text":"Hello"})").find("done"), std::string::npos);
    tick();
    EXPECT_FALSE(window_->screens_page()->view().message);

    auto store = GuestStore::open(config_, "floor").value();
    const auto waiting = store->messages(night, TextState::waiting).value();
    ASSERT_EQ(waiting.size(), 1U);
    window_->guest_page()->link().answer(waiting.front(), TextState::shown);
    tick();
    tick();
    EXPECT_TRUE(window_->screens_page()->view().message);
    ASSERT_TRUE(store->set_state(night, waiting.front().id, TextState::declined, now_ms(), {}).ok());
    tick();
    tick();
    EXPECT_FALSE(window_->screens_page()->view().message);
}

/// A question of a different program goes to the screens of this one, and holds the messages of the guests back.
TEST_F(VenueWindowTest, ShowsTheQuizOfADifferentProgram) {
    const dc::s64 start = now_ms();
    const auto night =
        NightStore::open(config_, "floor").value()->add_night({0, "Friday", "", start, start + 14'400'000}).value();
    auto quiz = QuizStore::open(config_, "floor").value();
    ASSERT_TRUE(quiz->add_round({0, night, 0, "Round 1"}, std::vector{test::written("One?", {"A", "B"})}).ok());
    open();
    tick();
    tick();
    const auto question = quiz->plan(night).value().questions.at(0).id;
    ASSERT_TRUE(quiz->ask(night, question, now_ms()).ok());
    window_->quiz_page()->link().show(night);  // Reads the quiz now, and not after one second.
    test_.queue.settle(window_->quiz_page()->link());
    ASSERT_TRUE(window_->quiz_page()->picture().has_value());
    EXPECT_EQ(window_->quiz_page()->picture()->question.text, "One?");
    EXPECT_FALSE(window_->quiz_page()->view().hosting);
}

/// A night of next week that the staff plans is not the night of the phones.
TEST_F(VenueWindowTest, ClosesThePhonesWithNoNight) {
    const dc::s64 start = now_ms() + 7LL * 86'400'000;
    ASSERT_TRUE(NightStore::open(config_, "floor").value()->add_night({0, "Friday", "", start, start + 1000}).ok());
    open();
    tick();
    tick();
    EXPECT_NE(window_->night_page()->view().plan.night.id, 0);
    EXPECT_TRUE(shows(*test_.root.content(), "There is no night now."));
}

/// The program opens its window also when no web server is there, and closes with no fault.
TEST(VenueProgramTest, OpensAndCloses) {
    int checks = 0;
    TestProgram program([&checks](VenueWindow& window) {
        ++checks;
        EXPECT_EQ(window.problems(), std::vector<std::string>{});
        EXPECT_NE(window.night_page(), nullptr);
        EXPECT_NE(window.guest_page(), nullptr);
    });
    const std::vector<const char*> arguments{"deckcast-test", "--port", "0", "--guest-port", "0"};
    EXPECT_EQ(program.run(static_cast<int>(arguments.size()), arguments.data()), 0);
    EXPECT_EQ(checks, 1);
    EXPECT_EQ(program.window(), nullptr);
}

/// The phones open the page on the port with no certificate, and the settings of the staff stay in a file.
TEST(VenueProgramTest, GivesTheGuestPage) {
    bool has_server = false;
    TestProgram* running = nullptr;
    TestProgram program([&](VenueWindow& /*window*/) {
        dc::venue::GuestSettings settings = running->services().guest_settings;
        settings.rules.blocked_words = {"darn"};
        running->services().save_guests(settings);
        const auto saved = dc::Settings::load(running->settings_folder() / "guests.json");
        ASSERT_TRUE(saved.ok());
        EXPECT_EQ(dc::venue::GuestSettings::read(saved.value(), "guests").rules.blocked_words,
                  std::vector<std::string>{"darn"});
        const auto& screens = running->services().screens;
        has_server = screens != nullptr;
        if (has_server) {
            dc::net::HttpRequest request;
            request.url = "http://127.0.0.1:" + std::to_string(screens->plain_port()) + "/tonight/state";
            const auto reply = dc::net::make_curl_client({})->send(request);
            ASSERT_TRUE(reply.ok()) << reply.error().message;
            EXPECT_EQ(reply.value().status, 200);
        }
    });
    running = &program;
    const std::vector<const char*> arguments{"deckcast-test", "--port", "0", "--guest-port", "0"};
    EXPECT_EQ(program.run(static_cast<int>(arguments.size()), arguments.data()), 0);
    if (!has_server) {
        // Some packages of Drogon have no TLS, and some builds have no web server.
        GTEST_SKIP() << "There is no web server.";
    }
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
