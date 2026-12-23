// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/app/application.hpp>

#include <deckcast/base/file_bytes.hpp>
#include <deckcast/base/folders.hpp>
#include <deckcast/base/log.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/base/settings_map.hpp>
#include <deckcast/ui/surface.hpp>

#include <algorithm>
#include <cstdio>
#include <system_error>
#include <utility>

namespace dc::app {

namespace {

/// The texts of the modes in the settings file.
constexpr SettingName<ui::Mode> kModes[] = {{"dark", ui::Mode::dark}, {"light", ui::Mode::light}};

/// Connects the settings of the frame to their keys.
SettingsMap frame_settings(ui::Mode& mode) {
    SettingsMap map;
    map.bind("appearance.mode", mode, kModes);
    return map;
}

/// Gives the name of the settings folder of a product, for example "label".
std::string folder_name(ui::Product product) {
    std::string name = ui::to_string(product);
    std::transform(name.begin(), name.end(), name.begin(),
                   [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
    return name;
}

}  // namespace

/// Takes the next argument.
std::optional<std::string> Arguments::next() {
    if (at_ == values_.size()) {
        return std::nullopt;
    }
    return values_[at_++];
}

/// Stores the data and uses its mode.
Application::Application(ApplicationInfo info) : info_(std::move(info)), mode_(info_.mode) {}

/// Closes the window.
Application::~Application() = default;

/// Reads the options, then draws a screenshot or opens the window.
int Application::run(int argc, const char* const* argv) {
    std::vector<std::string> values;
    for (int i = 1; i < argc; ++i) {
        values.emplace_back(argv[i]);
    }
    if (const auto code = read_options(Arguments(std::move(values)))) {
        return *code;
    }
    if (!screenshot_.empty()) {
        return write_screenshot();
    }
    if (const auto code = before_window()) {
        return *code;
    }
    return run_window();
}

/// Calls the About function.
AboutInfo Application::about() const {
    if (info_.about != nullptr) {
        return info_.about();
    }
    AboutInfo out;
    out.product = info_.title;
    return out;
}

/// Uses the settings folder of the user.
std::filesystem::path Application::settings_folder() const {
    return user_settings_folder() / folder_name(info_.product);
}

/// Asks the program, then closes.
void Application::close() {
    if (can_close()) {
        quit();
    }
}

/// Ends the event loop.
void Application::quit() {
    if (app_) {
        app_->quit();
    }
}

/// Gives the function to the event loop.
void Application::post(std::function<void()> task) {
    if (app_) {
        app_->post(std::move(task));
    }
}

/// Makes the new theme with the colors of the user.
void Application::set_mode(ui::Mode mode) {
    if (mode == mode_) {
        return;
    }
    mode_ = mode;
    if (window_ != nullptr) {
        auto& context = window_->root().context();
        context.set_theme(ui::Theme::make(info_.product, mode_, colors_));
        context.invalidate();
    }
    on_mode_changed();
    save_mode();
}

/// Knows no option.
bool Application::on_option(const std::string& /*option*/, Arguments& /*rest*/) {
    return false;
}

/// Ignores the argument.
void Application::on_argument(const std::string& /*argument*/) {}

/// Goes on with the window.
std::optional<int> Application::before_window() {
    return std::nullopt;
}

/// Gives the window the functions of the program.
void Application::attach(MainWindow& window) {
    main_window_ = &window;
    window.set_actions({.close = [this] { close(); },
                        .quit = [this] { quit(); },
                        .toggle_mode = [this] { toggle_mode(); },
                        .about = about()});
}

/// Uses the attached window.
const CommandTable* Application::commands() const {
    return main_window_ == nullptr ? nullptr : &main_window_->commands();
}

/// Asks the attached window.
bool Application::can_close() {
    return main_window_ == nullptr || main_window_->can_close();
}

/// Tells the attached window.
void Application::on_mode_changed() {
    if (main_window_ != nullptr) {
        main_window_->theme_changed();
    }
}

/// Reports that the program has no screenshot content.
Result<void> Application::start_screenshot(ui::Root& /*root*/) {
    return fail(ErrorCode::unsupported, "This program cannot draw a screenshot.");
}

/// Connects to the window system of the platform.
Result<std::unique_ptr<ui::App>> Application::make_app() {
    return ui::App::create();
}

/// Reads each option. The program gets the options that the frame does not know.
std::optional<int> Application::read_options(Arguments arguments) {
    while (const auto next = arguments.next()) {
        const std::string& arg = *next;
        if (arg == "--version") {
            std::printf("%s", format_about(about()).c_str());
            return 0;
        }
        if (arg == "--licenses" || arg == "--licences") {
            std::printf("%s", format_notices(about()).c_str());
            return 0;
        }
        if (arg == "--screenshot") {
            const auto file = arguments.next();
            if (!file) {
                return report("--screenshot needs a file name.");
            }
            screenshot_ = *file;
        } else if (arg == "--dark" || arg == "--light") {
            mode_ = arg == "--dark" ? ui::Mode::dark : ui::Mode::light;
            mode_from_option_ = true;
        } else if (!arg.starts_with('-')) {
            on_argument(arg);
        } else if (!on_option(arg, arguments)) {
            // The system can add options of its own, so an unknown option does not stop the program.
            (void)report("Unknown option " + arg + ".");
        }
    }
    return std::nullopt;
}

/// Uses the theme with no colors of the user, so that the picture is the same on each computer.
int Application::write_screenshot() {
    ui::Root root(ui::Theme::make(info_.product, mode_));
    if (const auto started = start_screenshot(root); !started.ok()) {
        return report(started.error().message);
    }
    if (const auto written = ui::write_png(draw_root(root, info_.size), path_from_utf8(screenshot_)); !written.ok()) {
        return report(written.error().message);
    }
    return 0;
}

/// Loads the choices of the user, opens the window, connects it and runs the loop.
int Application::run_window() {
    if (!mode_from_option_) {
        if (const auto saved = Settings::load(frame_file()); saved.ok()) {
            frame_settings(mode_).load(saved.value());
        } else if (saved.error().code != ErrorCode::not_found) {
            log::warning(saved.error().message);
        }
    }
    auto theme_colors = ui::load_theme_colors(info_.product);
    colors_ = theme_colors.colors;
    for (const auto& p : theme_colors.problems) {
        log::warning(path_to_utf8(p.file) + ", line " + std::to_string(p.line) + ": " + p.message);
    }

    auto made = make_app();
    if (!made.ok()) {
        return report(made.error().message);
    }
    app_ = std::move(made).value();
    ui::WindowOptions options;
    options.title = info_.title;
    options.size = info_.size;
    options.min_size = info_.min_size;
    auto opened = app_->open_window(options, ui::Theme::make(info_.product, mode_, colors_));
    if (!opened.ok()) {
        return report(opened.error().message);
    }
    window_ = opened.value();
    if (const auto started = start(*window_); !started.ok()) {
        return report(started.error().message);
    }
    window_->set_on_key([this](const ui::KeyEvent& event) {
        if (const CommandTable* table = commands()) {
            (void)table->handle_key(window_->root(), event);
        }
    });
    window_->set_on_close([this] { return can_close(); });
    const int code = app_->run();
    stop();
    window_ = nullptr;  // The loop frees a window that the user closed.
    return code;
}

/// Writes the message for the user of the command line.
int Application::report(const std::string& message) const {
    std::fprintf(stderr, "%s: %s\n", info_.program.c_str(), message.c_str());
    return 1;
}

/// Keeps the other values of the file.
void Application::save_mode() const {
    const auto file = frame_file();
    auto loaded = Settings::load(file);
    Settings settings = loaded.ok() ? std::move(loaded).value() : Settings{};
    ui::Mode mode = mode_;
    frame_settings(mode).save(settings);
    if (const auto saved = write_file_atomic(file, settings.to_json() + '\n', true); !saved.ok()) {
        log::warning(saved.error().message);
    }
}

/// Lays out two times, because a tick can change the size of the content.
ui::Image draw_root(ui::Root& root, ui::Size size, f32 scale) {
    root.layout(size);
    root.tick(0.0);
    root.layout(size);
    ui::SoftwareSurface surface(size, scale);
    root.paint(surface.begin());
    surface.end();
    return surface.to_image();
}

}  // namespace dc::app
