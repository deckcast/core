// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Tests of Application with the fake window system of the dc_ui tests.

#include <deckcast/app/application.hpp>
#include <deckcast/app/file_types_page.hpp>
#include <deckcast/app/panel_view.hpp>
#include <deckcast/app/settings_window.hpp>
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
#include "widget_finder.hpp"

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
    bool stay_open{false};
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
    /// Records the argument and keeps it.
    void on_argument(const std::string& argument) override {
        log.push_back("argument " + argument);
        Application::on_argument(argument);
    }
    /// Records the files.
    void open_files(const std::vector<std::filesystem::path>& files) override {
        for (const auto& f : files) {
            log.push_back("open " + f.generic_string());
        }
    }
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
            // With stay_open, one more step runs what the script posted.
            if (stay_open) {
                post([this] { quit(); });
            } else {
                quit();
            }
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
    EXPECT_EQ(p.log, (std::vector<std::string>{"number 7", "argument a.flac", "argument b.flac", "start", "open a.flac",
                                               "open b.flac", "stop"}));
    EXPECT_EQ(p.window_state.title, "DeckCast Test");
}

/// Checks that the program gets the files that the system sends before and after the start.
TEST(Application, OpensTheFilesOfTheSystem) {
    const TempFolder dir;
    TestProgram p(dir.path(), [](TestProgram& t) { t.window_state.open_files({"b.iso", "c.iso"}); });
    p.stay_open = true;
    EXPECT_EQ(p.run_with({"a.iso"}), 0);
    EXPECT_EQ(p.log,
              (std::vector<std::string>{"argument a.iso", "start", "open a.iso", "open b.iso", "open c.iso", "stop"}));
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

/// A program with a main window, for the settings that the frame saves.
class SettingsProgram final : public Application {
public:
    /// The window of the program.
    class View final : public MainWindow {
    public:
        /// Adds the commands, their menus and two movable panels.
        explicit View(ui::Root& root) : MainWindow(root, {}) {
            add_app_commands("Quit", "Test");
            add_command({.id = "view.one", .label = "One", .hot_key = "Ctrl+0", .action = [] {}});
            const std::vector<PanelName> names{{"left", "Left"}, {"right", "Right"}};
            add_panel_commands(names);
            add_menus({{"File", {"view.one", "app.settings", "app.exit"}},
                       {"View", view_menu()},
                       {"Window", panel_menu(names)}});
            panels = &add_body<PanelView>();
            for (const PanelName& n : names) {
                panels->add_panel(n.id, n.title);
            }
            panels->add_view("Main", {"main", {{"left", {0, 0, 60, 120}}, {"right", {60, 0, 60, 120}}}});
            use_panels(*panels);
        }
        /// Counts the calls.
        void theme_changed() override { ++themes; }
        int themes{0};
        PanelView* panels{nullptr};
    };

    /// Makes the program with its settings folder and a script.
    SettingsProgram(std::filesystem::path folder, std::function<void(SettingsProgram&)> script,
                    ApplicationInfo info = test_info())
        : Application(std::move(info)), folder_(std::move(folder)), script_(std::move(script)) {}

    /// Uses the folder of the test.
    [[nodiscard]] std::filesystem::path settings_folder() const override { return folder_; }

    /// Runs the program with arguments.
    int run_with(std::vector<const char*> args) {
        args.insert(args.begin(), "deckcast-test");
        return run(static_cast<int>(args.size()), args.data());
    }

    ui::FakeState state;
    std::unique_ptr<View> view;
    bool stay_open{false};  ///< True when the script calls quit.
    ui::Window* window{nullptr};

protected:
    /// Builds the window and posts the script.
    Result<void> start(ui::Window& to) override {
        window = &to;
        view = std::make_unique<View>(to.root());
        attach(*view);
        post([this] {
            script_(*this);
            if (!stay_open) {
                quit();
            }
        });
        return {};
    }
    /// Frees the window content.
    void stop() override { view.reset(); }
    /// Connects to the fake window system.
    Result<std::unique_ptr<ui::App>> make_app() override {
        return ui::App::create(std::make_unique<ui::FakePlatform>(state, 1.0F));
    }

private:
    std::filesystem::path folder_;
    std::function<void(SettingsProgram&)> script_;
};

/// Checks that a program with file types has their page in the settings window, and that another program has not.
TEST(Application, ShowsTheFileTypesPage) {
    const TempFolder dir;
    ApplicationInfo with_types = test_info();
    with_types.file_types = [] {
        FileTypeSet set;
        set.program = "deckcast-test";
        set.title = "DeckCast Test";
        set.types = {{.id = "one", .name = "One", .extensions = {".dcone"}}};
        return set;
    };
    for (const bool types : {true, false}) {
        SettingsProgram program(
            dir.path(),
            [types](SettingsProgram& p) {
                auto* dialog = p.view->show_settings(FileTypesPage::title);
                ASSERT_NE(dialog, nullptr);
                // An unknown name opens the first page.
                EXPECT_EQ(dialog->current_page() != 0, types);
            },
            types ? with_types : test_info());
        EXPECT_EQ(program.run_with({}), 0);
    }
}

/// Checks that the look and the hot keys are the same after a restart, and that a default leaves the file.
TEST(Application, RemembersTheSettings) {
    const TempFolder dir;
    const HotKey ctrl_9 = parse_hot_key("Ctrl+9").value();
    const Appearance look{.mode = ModeChoice::light, .accent = ui::Product::vox, .size_percent = 150};
    const auto check_look = [&](SettingsProgram& p) {
        EXPECT_EQ(p.appearance(), look);
        EXPECT_FLOAT_EQ(p.window->zoom(), 1.5F);
        EXPECT_FLOAT_EQ(p.window->size().width, 200.0F);
        EXPECT_EQ(p.window->root().context().theme().colors.accent,
                  ui::product_color(ui::Product::vox, ui::Mode::light));
    };
    SettingsProgram first(dir.path(), [&](SettingsProgram& p) {
        p.set_appearance(look);
        EXPECT_EQ(p.view->themes, 1);
        check_look(p);
        auto* dialog = p.view->show_settings("Hot keys");
        ASSERT_NE(dialog, nullptr);
        EXPECT_EQ(dialog->current_page(), 1U);
        find_widget<HotKeyField>(*dialog)->set_hot_key(ctrl_9);
        p.window->root().layout(p.window->size());
        click_button(p.window->root(), *dialog, "Save");
        EXPECT_EQ(p.window->root().popup_count(), 0U);
        EXPECT_EQ(p.view->commands().hot_key("view.one"), ctrl_9);
    });
    EXPECT_EQ(first.run_with({}), 0);

    auto file = Settings::load(dir.path() / "frame.json");
    ASSERT_TRUE(file.ok());
    EXPECT_EQ(file.value().get_string("hot_keys.view/one", ""), "Ctrl+9");
    EXPECT_FALSE(file.value().contains("hot_keys.app/exit"));  // A default is not in the file.
    file.value().set("hot_keys.app/exit", "wrong");
    ASSERT_TRUE(file.value().save(dir.path() / "frame.json").ok());

    SettingsProgram second(dir.path(), [&](SettingsProgram& p) {
        check_look(p);
        EXPECT_EQ(p.view->commands().hot_key("view.one"), ctrl_9);
        EXPECT_EQ(p.view->commands().hot_key("app.exit"), parse_hot_key("Ctrl+Q"));  // A wrong text changes nothing.
    });
    EXPECT_EQ(second.run_with({}), 0);

    // --dark changes only the mode of this run.
    SettingsProgram third(dir.path(), [&](SettingsProgram& p) {
        EXPECT_EQ(p.mode(), ui::Mode::dark);
        EXPECT_EQ(p.appearance().size_percent, 150U);
    });
    EXPECT_EQ(third.run_with({"--dark"}), 0);
}

/// Checks that the program starts in the mode of the system, follows its changes, and stops that when the user
/// chooses a mode.
TEST(Application, FollowsTheSystemMode) {
    const TempFolder dir;
    const auto shown = [](SettingsProgram& p) { return p.window->root().context().theme().mode; };
    SettingsProgram first(dir.path(), [&](SettingsProgram& p) {
        EXPECT_EQ(shown(p), ui::Mode::light);
        EXPECT_EQ(p.state.frame_mode, ui::Mode::light);
        p.state.system_mode = ui::Mode::dark;
        p.state.report_system_mode();
        p.post([&] {
            EXPECT_EQ(shown(p), ui::Mode::dark);
            EXPECT_EQ(p.state.frame_mode, ui::Mode::dark);
            EXPECT_EQ(p.view->themes, 1);
            EXPECT_EQ(p.appearance().mode, ModeChoice::system);
            EXPECT_TRUE(p.view->commands().run("app.mode_dark"));
            EXPECT_EQ(p.view->themes, 1);  // The colors are the same.
            p.state.system_mode = ui::Mode::light;
            p.state.report_system_mode();
            p.post([&] {
                EXPECT_EQ(shown(p), ui::Mode::dark);
                p.quit();
            });
        });
    });
    first.stay_open = true;
    first.state.system_mode = ui::Mode::light;
    EXPECT_EQ(first.run_with({}), 0);

    SettingsProgram second(dir.path(), [&](SettingsProgram& p) { EXPECT_EQ(shown(p), ui::Mode::dark); });
    second.state.system_mode = ui::Mode::light;
    EXPECT_EQ(second.run_with({}), 0);
}

/// Checks that the places of the panels and the lock are the same after a restart. A damaged file gives the defaults.
TEST(Application, RemembersTheLayout) {
    const TempFolder dir;
    SettingsProgram first(dir.path(), [](SettingsProgram& p) {
        EXPECT_TRUE(p.view->commands().run("panel.left"));
        EXPECT_TRUE(p.view->commands().run("layout.lock"));
    });
    EXPECT_EQ(first.run_with({}), 0);
    SettingsProgram second(dir.path(), [](SettingsProgram& p) {
        EXPECT_FALSE(p.view->panels->layout().shows("left"));
        EXPECT_TRUE(p.view->panels->locked());
    });
    EXPECT_EQ(second.run_with({}), 0);

    std::ofstream(dir.path() / "layout.json") << "{ damaged";
    SettingsProgram third(dir.path(), [](SettingsProgram& p) {
        EXPECT_TRUE(p.view->panels->layout().shows("left"));
        EXPECT_FALSE(p.view->panels->locked());
    });
    EXPECT_EQ(third.run_with({}), 0);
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
