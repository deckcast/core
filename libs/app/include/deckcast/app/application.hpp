// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The start of a program with a window: the common options, the theme, the window and the event loop.

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <deckcast/app/command.hpp>
#include <deckcast/app/main_window.hpp>
#include <deckcast/base/about.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/ui/image.hpp>
#include <deckcast/ui/theme.hpp>
#include <deckcast/ui/theme_file.hpp>
#include <deckcast/ui/window.hpp>

namespace dc::app {

/// The fixed data of a program.
struct ApplicationInfo {
    std::string program;                         ///< The name of the program file, for example "deckcast-label".
    std::string title;                           ///< The title of the window.
    ui::Product product{ui::Product::deckcast};  ///< The product. It gives the accent color and the settings folder.
    ui::Size size{1280, 800};                    ///< The size of the window at the start, in logical pixels.
    ui::Size min_size{800, 520};                 ///< The smallest size of the window, in logical pixels.
    ui::Mode mode{ui::Mode::dark};               ///< Dark or light, until the user chooses.
    AboutInfo (*about)(){nullptr};               ///< Gives the About data. dc_add_about makes this function.
};

/// The arguments of the command line that the program did not read yet.
class Arguments {
public:
    /// Makes the list from the arguments after the program name.
    explicit Arguments(std::vector<std::string> values) : values_(std::move(values)) {}

    /// Takes the next argument. Gives no value at the end.
    [[nodiscard]] std::optional<std::string> next();

private:
    std::vector<std::string> values_;
    usize at_{0};
};

/// The base class of a program with a window. Derive a class, override the functions that the program needs, and call
/// run from main. The class does these steps:
///
/// 1. It reads the common options: --version, --licenses, --screenshot FILE, --dark and --light. It gives other
///    options to on_option and other arguments to on_argument.
/// 2. It calls before_window.
/// 3. It opens the window with the theme colors and the mode of the user, and calls start.
/// 4. It runs the event loop. Keys that no widget used go to commands().
/// 5. It calls stop.
class Application {
public:
    /// Makes the program with its fixed data. It opens no window yet.
    explicit Application(ApplicationInfo info);
    /// Closes the window.
    virtual ~Application();
    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;

    /// Runs the program with the arguments of main, and gives the exit code.
    int run(int argc, const char* const* argv);

    /// Gives the fixed data.
    [[nodiscard]] const ApplicationInfo& info() const noexcept { return info_; }
    /// Gives the About data, or data with only the title when the program has none.
    [[nodiscard]] AboutInfo about() const;
    /// Gives the settings folder of the program, for example "label" in the settings folder of the user. Tests can
    /// override it.
    [[nodiscard]] virtual std::filesystem::path settings_folder() const;

    /// Closes the program when can_close agrees. Use it for File, Exit.
    void close();
    /// Closes the program and does not ask.
    void quit();
    /// Runs a function on the UI thread in the next loop step. Any thread can call it while the window is open.
    void post(std::function<void()> task);

    /// Gives the present mode: dark or light.
    [[nodiscard]] ui::Mode mode() const noexcept { return mode_; }
    /// Changes the mode of the window and saves the choice. A failure to save goes to the log.
    void set_mode(ui::Mode mode);
    /// Changes from dark to light, or from light to dark.
    void toggle_mode() { set_mode(mode_ == ui::Mode::dark ? ui::Mode::light : ui::Mode::dark); }

protected:
    /// Reads an option of the program, such as "--demo". Take the value of the option from rest. Gives false when the
    /// program does not know the option. The default knows no option.
    virtual bool on_option(const std::string& option, Arguments& rest);
    /// Gets an argument that is not an option, such as a file. The default ignores it.
    virtual void on_argument(const std::string& argument);
    /// Runs before the window opens. A value ends the program with this exit code. The default gives no value.
    virtual std::optional<int> before_window();
    /// Builds the content of the window. The window is open and lives longer than the objects of the derived class.
    virtual Result<void> start(ui::Window& window) = 0;
    /// Builds the content for --screenshot, with no window and no user data. The default gives
    /// ErrorCode::unsupported.
    virtual Result<void> start_screenshot(ui::Root& root);
    /// Connects a main window to the program: its commands, the close question, the mode and the About data. Call it in
    /// start. The window must live until stop.
    void attach(MainWindow& window);
    /// Gives the commands for the hot keys, or nullptr. The default gives the commands of the attached window.
    [[nodiscard]] virtual const CommandTable* commands() const;
    /// Tells if the program can close now. To ask the user, show a dialog, give false, and call quit from the dialog.
    /// The default asks the attached window, or gives true.
    virtual bool can_close();
    /// Runs after set_mode changed the theme, for content that keeps its own copy of a color. The default tells the
    /// attached window.
    virtual void on_mode_changed();
    /// Runs after the event loop, before the window goes away, for example to stop the audio. The default does nothing.
    virtual void stop() {}
    /// Connects to the window system. Tests can override it.
    virtual Result<std::unique_ptr<ui::App>> make_app();

private:
    /// Reads the options. A value ends the program with this exit code.
    std::optional<int> read_options(Arguments arguments);
    /// Draws the content of start_screenshot into the file, and gives the exit code.
    int write_screenshot();
    /// Opens the window and runs the loop, and gives the exit code.
    int run_window();
    /// Writes an error to the standard error output with the program name, and gives exit code 1.
    [[nodiscard]] int report(const std::string& message) const;
    /// Gives the file with the settings of the frame.
    [[nodiscard]] std::filesystem::path frame_file() const { return settings_folder() / "frame.json"; }
    /// Writes the mode to the file of the frame.
    void save_mode() const;

    ApplicationInfo info_;
    ui::Mode mode_;
    bool mode_from_option_{false};
    std::string screenshot_;
    ui::ColorOverrides colors_;
    std::unique_ptr<ui::App> app_;
    ui::Window* window_{nullptr};
    MainWindow* main_window_{nullptr};
};

/// Lays out a widget tree and draws it into an image, with no window. scale is the number of pixels for each logical
/// pixel.
[[nodiscard]] ui::Image draw_root(ui::Root& root, ui::Size size, f32 scale = 2.0F);

}  // namespace dc::app
