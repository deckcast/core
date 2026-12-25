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
constexpr SettingName<ModeChoice> kModes[] = {
    {"system", ModeChoice::system}, {"dark", ModeChoice::dark}, {"light", ModeChoice::light}};

/// The texts of the accents in the settings file.
constexpr SettingName<ui::Product> kAccents[] = {{"deckcast", ui::Product::deckcast}, {"air", ui::Product::air},
                                                 {"floor", ui::Product::floor},       {"dub", ui::Product::dub},
                                                 {"label", ui::Product::label},       {"vox", ui::Product::vox},
                                                 {"roll", ui::Product::roll}};

/// Connects the look to its keys in the settings of the frame.
SettingsMap look_settings(Appearance& look) {
    SettingsMap map;
    map.bind("appearance.mode", look.mode, kModes)
        .bind("appearance.accent", look.accent, kAccents)
        .bind("appearance.size", look.size_percent, {kMinSizePercent, kMaxSizePercent});
    return map;
}

/// Gives the key of the hot key of a command. A dot starts a new level in the file, so the id uses "/" there.
std::string hot_key_setting(std::string id) {
    std::ranges::replace(id, '.', '/');
    return "hot_keys." + id;
}

/// Gives the name of the settings folder of a product, for example "label".
std::string folder_name(ui::Product product) {
    std::string name = ui::to_string(product);
    std::transform(name.begin(), name.end(), name.begin(),
                   [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
    return name;
}

/// Writes a settings file and makes its folder. A failure goes to the log.
void write_settings(const std::filesystem::path& file, const Settings& settings) {
    if (const auto saved = write_file_atomic(file, settings.to_json() + '\n', true); !saved.ok()) {
        log::warning(saved.error().message);
    }
}

}  // namespace

/// Takes the next argument.
std::optional<std::string> Arguments::next() {
    if (at_ == values_.size()) {
        return std::nullopt;
    }
    return values_[at_++];
}

/// Stores the data and uses its product color.
Application::Application(ApplicationInfo info) : info_(std::move(info)), look_{.accent = info_.product} {}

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

/// The mode of the program itself is only for a system that does not tell its mode.
ui::Mode Application::mode() const noexcept {
    switch (look_.mode) {
        case ModeChoice::dark: return ui::Mode::dark;
        case ModeChoice::light: return ui::Mode::light;
        case ModeChoice::system: break;
    }
    return system_mode_.value_or(info_.mode);
}

/// Keeps the accent and the size.
void Application::set_mode(ModeChoice mode) {
    Appearance look = look_;
    look.mode = mode;
    set_appearance(look);
}

/// Changes the window only when a choice changed.
void Application::set_appearance(const Appearance& look) {
    if (look == look_) {
        return;
    }
    const ui::Mode old_mode = mode();
    const bool new_accent = look.accent != look_.accent;
    look_ = look;
    if (window_ != nullptr) {
        window_->set_zoom(static_cast<f32>(look_.size_percent) / 100.0F);
        window_->set_theme(theme());
    }
    if (new_accent || mode() != old_mode) {
        on_mode_changed();
    }
    save_frame([this](Settings& to) { look_settings(look_).save(to); });
}

/// The choice of the user does not change, so there is nothing to save.
void Application::system_mode_changed(ui::Mode mode) {
    system_mode_ = mode;
    if (look_.mode != ModeChoice::system || window_ == nullptr) {
        return;
    }
    window_->set_theme(theme());
    on_mode_changed();
}

/// The accent of the user wins over the accent of the theme files. The product color is not a choice of the user.
ui::Theme Application::theme() const {
    ui::ColorOverrides colors = colors_;
    if (look_.accent != info_.product) {
        for (const auto mode : {ui::Mode::dark, ui::Mode::light}) {
            colors.set(ui::ColorToken::accent, ui::product_color(look_.accent, mode), mode);
        }
    }
    return ui::Theme::make(info_.product, mode(), colors);
}

/// Knows no option.
bool Application::on_option(const std::string& /*option*/, Arguments& /*rest*/) {
    return false;
}

/// Keeps the argument until the window is there.
void Application::on_argument(const std::string& argument) {
    files_.push_back(path_from_utf8(argument));
}

/// Ignores the files.
void Application::open_files(const std::vector<std::filesystem::path>& /*files*/) {}

/// Goes on with the window.
std::optional<int> Application::before_window() {
    return std::nullopt;
}

/// Gives the window the functions of the program.
void Application::attach(MainWindow& window) {
    main_window_ = &window;
    window.set_actions(
        {.close = [this] { close(); },
         .quit = [this] { quit(); },
         .toggle_mode = [this] { toggle_mode(); },
         .about = about(),
         .product = info_.product,
         .appearance = [this] { return look_; },
         .set_appearance = [this](const Appearance& look) { set_appearance(look); },
         .save_hot_keys = [this, &window](const HotKeys& changed) { save_hot_keys(window.commands(), changed); },
         .set_window_mode = [this](ui::WindowMode mode) { window_->set_mode(mode); },
         .window_mode = [this] { return window_->mode(); },
         .save_lock = [this](const LockState& lock) { save_frame([&](Settings& to) { lock.save(to); }); },
         .file_types = info_.file_types != nullptr ? info_.file_types() : FileTypeSet{},
         .save_layout = [this](const Settings& layout) { write_settings(settings_folder() / "layout.json", layout); }});
    if (const auto layout = Settings::load(settings_folder() / "layout.json"); layout.ok()) {
        window.load_layout(layout.value());
    } else if (layout.error().code != ErrorCode::not_found) {
        log::warning(layout.error().message);
    }
    if (const HotKeys chosen = saved_hot_keys(window.commands()); !chosen.empty()) {
        window.set_hot_keys(chosen);
    }
    window.load_lock(LockState::load(frame_));
}

/// Uses the attached window.
const CommandTable* Application::commands() const {
    return main_window_ == nullptr ? nullptr : &main_window_->commands();
}

/// Asks the attached window.
bool Application::can_close() {
    return main_window_ == nullptr || main_window_->close_allowed();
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
            look_.mode = arg == "--dark" ? ModeChoice::dark : ModeChoice::light;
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
    ui::Root root(ui::Theme::make(info_.product, mode()));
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
    if (auto saved = Settings::load(frame_file()); saved.ok()) {
        frame_ = std::move(saved).value();
        const ModeChoice option = look_.mode;
        look_settings(look_).load(frame_);
        if (mode_from_option_) {
            look_.mode = option;
        }
    } else if (saved.error().code != ErrorCode::not_found) {
        log::warning(saved.error().message);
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
    system_mode_ = app_->system_mode();
    app_->set_on_system_mode([this](ui::Mode mode) { system_mode_changed(mode); });
    ui::WindowOptions options;
    options.title = info_.title;
    options.size = info_.size;
    options.min_size = info_.min_size;
    auto opened = app_->open_window(options, theme());
    if (!opened.ok()) {
        return report(opened.error().message);
    }
    window_ = opened.value();
    window_->set_zoom(static_cast<f32>(look_.size_percent) / 100.0F);
    if (const auto started = start(*window_); !started.ok()) {
        return report(started.error().message);
    }
    if (!files_.empty()) {
        open_files(files_);
    }
    app_->set_on_open_files([this](const std::vector<std::filesystem::path>& files) {
        // The window can close before the files come.
        if (window_ != nullptr) {
            open_files(files);
        }
    });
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

/// Ignores a text that is not a hot key. An empty text means that the command has no hot key.
HotKeys Application::saved_hot_keys(const CommandTable& table) const {
    HotKeys out;
    for (const Command& c : table.commands()) {
        const std::string setting = hot_key_setting(c.id);
        if (!frame_.contains(setting)) {
            continue;
        }
        const std::string text = frame_.get_string(setting, "?");
        if (text.empty()) {
            out.emplace(c.id, HotKey{});
        } else if (const auto key = parse_hot_key(text)) {
            out.emplace(c.id, *key);
        }
    }
    return out;
}

/// Reads the file again, because another run of the program can have changed it.
void Application::save_frame(const std::function<void(Settings&)>& change) {
    const auto file = frame_file();
    if (auto loaded = Settings::load(file); loaded.ok()) {
        frame_ = std::move(loaded).value();
    }
    change(frame_);
    write_settings(file, frame_);
}

/// Removes a default from the file, so that a later version of the program can change it.
void Application::save_hot_keys(const CommandTable& table, const HotKeys& changed) {
    save_frame([&](Settings& to) {
        for (const Command& c : table.commands()) {
            if (const auto it = changed.find(c.id); it != changed.end()) {
                to.set(hot_key_setting(c.id), to_string(it->second));
            } else {
                (void)to.remove(hot_key_setting(c.id));
            }
        }
    });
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
