// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Tests of Application with the fake window system of the dc_ui tests.

#include <deckcast/app/application.hpp>
#include <deckcast/base/settings.hpp>
#include <deckcast/ui/ui.hpp>

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <functional>
#include <random>
#include <string>
#include <system_error>
#include <vector>

#include "fake_platform.hpp"

namespace dc::app {
namespace {

/// Gives the About data of the test program.
AboutInfo test_about() {
    AboutInfo a;
    a.product = "DeckCast Test";
    a.version = "1.2.3";
    a.license_text = "The licence text.";
    return a;
}

/// Gives the fixed data of the test program.
ApplicationInfo test_info() {
    ApplicationInfo i;
    i.program = "deckcast-test";
    i.title = "DeckCast Test";
    i.product = ui::Product::label;
    i.size = {300, 200};
    i.min_size = {100, 80};
    i.about = &test_about;
    return i;
}

/// A new empty folder for one test, removed at the end of the test.
class TempFolder {
public:
    /// Makes the folder.
    TempFolder()
        : path_(std::filesystem::temp_directory_path() / ("dc-app-test-" + std::to_string(std::random_device{}()))) {
        std::filesystem::create_directories(path_);
    }
    /// Removes the folder and its files.
    ~TempFolder() {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }
    TempFolder(const TempFolder&) = delete;
    TempFolder& operator=(const TempFolder&) = delete;
    /// Gives the path.
    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

private:
    std::filesystem::path path_;
};

/// A program that records what the base class does. The script runs in the first loop step.
class TestProgram final : public Application {
public:
    /// Makes the program with its settings folder and a script.
    explicit TestProgram(std::filesystem::path folder, std::function<void(TestProgram&)> script = {})
        : Application(test_info()), folder_(std::move(folder)), script_(std::move(script)) {}

    /// Uses the folder of the test.
    [[nodiscard]] std::filesystem::path settings_folder() const override { return folder_ / "test"; }

    /// Runs the program with arguments.
    int run_with(std::vector<const char*> args) {
        args.insert(args.begin(), "deckcast-test");
        return run(static_cast<int>(args.size()), args.data());
    }

    ui::FakeState window_state;
    std::vector<std::string> log;
    bool allow_close{true};
    std::optional<int> early_exit;
    int hits{0};
    ui::Root* root{nullptr};

protected:
    /// Knows --number with a value.
    bool on_option(const std::string& option, Arguments& rest) override {
        if (option != "--number") {
            return false;
        }
        log.push_back("number " + rest.next().value_or("none"));
        return true;
    }
    /// Records the argument.
    void on_argument(const std::string& argument) override { log.push_back("argument " + argument); }
    /// Gives the exit code of the test.
    std::optional<int> before_window() override { return early_exit; }
    /// Builds a label and posts the script.
    Result<void> start(ui::Window& window) override {
        log.emplace_back("start");
        root = &window.root();
        root->set_content(std::make_unique<ui::Label>("Hello"));
        post([this] {
            if (script_) {
                script_(*this);
            }
            quit();
        });
        return {};
    }
    /// Builds a label.
    Result<void> start_screenshot(ui::Root& to) override {
        to.set_content(std::make_unique<ui::Label>("Hello"));
        return {};
    }
    /// Gives one command.
    [[nodiscard]] const CommandTable* commands() const override { return &commands_; }
    /// Records the question.
    bool can_close() override {
        log.emplace_back("can close");
        return allow_close;
    }
    /// Records the change.
    void on_mode_changed() override { log.emplace_back("mode"); }
    /// Records the stop.
    void stop() override { log.emplace_back("stop"); }
    /// Connects to the fake window system.
    Result<std::unique_ptr<ui::App>> make_app() override {
        return ui::App::create(std::make_unique<ui::FakePlatform>(window_state, 1.0F));
    }

private:
    std::filesystem::path folder_;
    std::function<void(TestProgram&)> script_;
    CommandTable commands_{{.id = "hit", .label = "Hit", .hot_key = "Ctrl+H", .action = [this] { ++hits; }}};
};

/// Checks that --version and --licenses write the texts and open no window.
TEST(Application, WritesTheAboutTexts) {
    const TempFolder dir;
    TestProgram p(dir.path());
    testing::internal::CaptureStdout();
    EXPECT_EQ(p.run_with({"--version"}), 0);
    EXPECT_NE(testing::internal::GetCapturedStdout().find("1.2.3"), std::string::npos);
    testing::internal::CaptureStdout();
    EXPECT_EQ(p.run_with({"--licenses"}), 0);
    EXPECT_NE(testing::internal::GetCapturedStdout().find("The licence text."), std::string::npos);
    EXPECT_TRUE(p.log.empty());
}

/// Checks that the program gets its own options and the files, and that an unknown option does not stop it.
TEST(Application, GivesOptionsToTheProgram) {
    const TempFolder dir;
    TestProgram p(dir.path());
    testing::internal::CaptureStderr();
    EXPECT_EQ(p.run_with({"--number", "7", "a.flac", "--what", "b.flac"}), 0);
    EXPECT_NE(testing::internal::GetCapturedStderr().find("Unknown option --what"), std::string::npos);
    EXPECT_EQ(p.log, (std::vector<std::string>{"number 7", "argument a.flac", "argument b.flac", "start", "stop"}));
    EXPECT_EQ(p.window_state.title, "DeckCast Test");
}

/// Checks that before_window can end the program.
TEST(Application, BeforeWindowCanEndTheProgram) {
    const TempFolder dir;
    TestProgram p(dir.path());
    p.early_exit = 5;
    EXPECT_EQ(p.run_with({}), 5);
    EXPECT_TRUE(p.log.empty());
}

/// Checks that a hot key works when no widget has the focus.
TEST(Application, HotKeyWorksWithNoFocus) {
    const TempFolder dir;
    TestProgram p(dir.path(), [](TestProgram& t) {
        EXPECT_EQ(t.root->focused(), nullptr);
        ui::KeyEvent e;
        e.character = 'h';
        e.modifiers = ui::mod_control;
        t.window_state.events->on_key(e);
    });
    EXPECT_EQ(p.run_with({}), 0);
    EXPECT_EQ(p.hits, 1);
}

/// Checks that close and the close button ask the program, and that quit does not.
TEST(Application, CloseAsksTheProgram) {
    const TempFolder dir;
    TestProgram p(dir.path(), [](TestProgram& t) {
        t.allow_close = false;
        t.close();
        t.window_state.events->on_close_request();
    });
    EXPECT_EQ(p.run_with({}), 0);
    EXPECT_EQ(p.log, (std::vector<std::string>{"start", "can close", "can close", "stop"}));
}

/// Checks that the mode is saved for the next start, that an option wins for one run, and that the file keeps the
/// values of other code.
TEST(Application, RemembersTheMode) {
    const TempFolder dir;
    std::filesystem::create_directories(dir.path() / "test");
    std::ofstream(dir.path() / "test" / "frame.json") << R"({"other": 3})";
    TestProgram first(dir.path(), [](TestProgram& t) {
        t.toggle_mode();
        EXPECT_EQ(t.root->context().theme().mode, ui::Mode::light);
    });
    EXPECT_EQ(first.run_with({}), 0);
    EXPECT_EQ(first.log, (std::vector<std::string>{"start", "mode", "stop"}));

    TestProgram second(dir.path());
    EXPECT_EQ(second.run_with({}), 0);
    EXPECT_EQ(second.mode(), ui::Mode::light);
    TestProgram third(dir.path());
    EXPECT_EQ(third.run_with({"--dark"}), 0);
    EXPECT_EQ(third.mode(), ui::Mode::dark);
    TestProgram fourth(dir.path());
    EXPECT_EQ(fourth.run_with({}), 0);
    EXPECT_EQ(fourth.mode(), ui::Mode::light);

    const auto file = Settings::load(dir.path() / "test" / "frame.json");
    ASSERT_TRUE(file.ok());
    EXPECT_EQ(file.value().get_int("other", 0), 3);
}

/// Checks that --screenshot writes a picture of the content at two pixels for each logical pixel.
TEST(Application, WritesAScreenshot) {
    const TempFolder dir;
    TestProgram p(dir.path());
    const auto file = dir.path() / "shot.png";
    EXPECT_EQ(p.run_with({"--light", "--screenshot", file.string().c_str()}), 0);
    const auto image = ui::read_png(file);
    ASSERT_TRUE(image.ok());
    EXPECT_EQ(image.value().width, 600);
    EXPECT_EQ(image.value().height, 400);
    EXPECT_EQ(image.value().at(599, 399), ui::Theme::make(ui::Product::label, ui::Mode::light).colors.page);
    EXPECT_TRUE(p.log.empty());
    testing::internal::CaptureStderr();
    EXPECT_EQ(p.run_with({"--screenshot"}), 1);
    (void)testing::internal::GetCapturedStderr();
}

}  // namespace
}  // namespace dc::app
