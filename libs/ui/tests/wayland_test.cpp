// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Tests of the Wayland backend with a headless Weston, and of the xkbcommon keyboard without a compositor.

#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <signal.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>

#include <gtest/gtest.h>

#include <deckcast/ui/ui.hpp>
#include <deckcast/ui/window.hpp>

#include "gallery.hpp"
#include "platform/platform.hpp"
#include "platform/xkb_keyboard.hpp"

extern char** environ;

namespace dc::ui {
namespace {

/// A headless Weston with the kiosk shell on a socket of its own. It stops when the test ends.
class Weston {
public:
    /// Starts Weston and waits up to 5 seconds for its socket. With debug, Weston lets clients take screenshots.
    explicit Weston(bool debug = false) {
        const char* runtime = std::getenv("XDG_RUNTIME_DIR");
        if (runtime == nullptr || runtime[0] == '\0') {
            std::string dir = "/tmp/dc-ui-runtime-" + std::to_string(getpid());
            mkdir(dir.c_str(), 0700);
            setenv("XDG_RUNTIME_DIR", dir.c_str(), 1);
            runtime = std::getenv("XDG_RUNTIME_DIR");
        }
        socket_ = "dc-ui-test-" + std::to_string(getpid());
        const std::string socket_arg = "--socket=" + socket_;
        const std::string path = std::string(runtime) + "/" + socket_;
        std::string backend = "--backend=headless";
        std::string renderer = "--renderer=pixman";
        std::string shell = "--shell=kiosk";
        std::string idle = "--idle-time=0";
        std::string debug_arg = "--debug";
        char* argv[] = {const_cast<char*>("weston"),           backend.data(), renderer.data(),
                        const_cast<char*>(socket_arg.c_str()), shell.data(),   idle.data(),
                        debug ? debug_arg.data() : nullptr,    nullptr};
        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
        posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);
        const int rc = posix_spawnp(&pid_, "weston", &actions, nullptr, argv, environ);
        posix_spawn_file_actions_destroy(&actions);
        if (rc != 0) {
            pid_ = 0;
            return;
        }
        for (int i = 0; i < 500; ++i) {
            struct stat st {};
            if (stat(path.c_str(), &st) == 0 && S_ISSOCK(st.st_mode)) {
                ready_ = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }

    /// Stops Weston.
    ~Weston() {
        if (pid_ > 0) {
            kill(pid_, SIGTERM);
            int status = 0;
            waitpid(pid_, &status, 0);
        }
    }

    Weston(const Weston&) = delete;
    Weston& operator=(const Weston&) = delete;

    /// Tells if Weston runs and has its socket.
    [[nodiscard]] bool ready() const noexcept { return ready_; }

    /// Gives the socket name for WAYLAND_DISPLAY.
    [[nodiscard]] const std::string& socket() const noexcept { return socket_; }

private:
    pid_t pid_{0};
    std::string socket_;
    bool ready_{false};
};

/// Starts Weston and an App that connects to it, or skips the test when Weston is not installed.
struct WaylandApp {
    /// Connects the App to the Weston of the test.
    explicit WaylandApp(bool debug = false) : weston(debug) {
        if (!weston.ready()) {
            return;
        }
        setenv("WAYLAND_DISPLAY", weston.socket().c_str(), 1);
        auto platform = detail::make_wayland_platform();
        unsetenv("WAYLAND_DISPLAY");
        if (platform.ok()) {
            app = App::create(std::move(platform).value());
        }
    }

    Weston weston;
    std::unique_ptr<App> app;
};

/// Checks that a window gets the size of the output from the kiosk shell, and that the CPU frames go to the
/// compositor.
TEST(Wayland, WindowIsConfiguredAndShowsFrames) {
    WaylandApp f;
    if (!f.app) {
        GTEST_SKIP() << "No headless Weston.";
    }
    auto w = f.app->open_window({"DeckCast Wayland", {320, 200}}, Theme::make(Product::floor, Mode::dark));
    ASSERT_TRUE(w.ok()) << w.error().message;
    Window& window = *w.value();
    auto& col = window.root().set_content(std::make_unique<Stack>(Axis::vertical));
    auto& field = col.emplace<TextField>("Night set");
    window.root().set_focus(&field);
    for (int i = 0; i < 5; ++i) {
        (void)f.app->run_once(0.01);
    }
    EXPECT_GT(window.frames(), 0u);
    // The kiosk shell makes each window as large as the output.
    EXPECT_GT(window.root().size().width, 320.0f);
    EXPECT_GT(window.root().size().height, 200.0f);
    window.set_title("Renamed");
    (void)f.app->run_once(0.01);
}

/// Runs weston-screenshooter in a folder and gives the screenshot, or an empty path when it is not installed.
std::filesystem::path take_screenshot(const std::string& socket, const std::filesystem::path& dir) {
    std::filesystem::create_directories(dir);
    const std::string display = "WAYLAND_DISPLAY=" + socket;
    const std::string runtime = std::string("XDG_RUNTIME_DIR=") + std::getenv("XDG_RUNTIME_DIR");
    char* envp[] = {const_cast<char*>(display.c_str()), const_cast<char*>(runtime.c_str()), nullptr};
    char* argv[] = {const_cast<char*>("weston-screenshooter"), nullptr};
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addchdir_np(&actions, dir.c_str());
    posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);
    pid_t pid = 0;
    const int rc = posix_spawnp(&pid, "weston-screenshooter", &actions, nullptr, argv, envp);
    posix_spawn_file_actions_destroy(&actions);
    if (rc != 0) {
        return {};
    }
    int status = 0;
    waitpid(pid, &status, 0);
    for (const auto& entry : std::filesystem::directory_iterator(dir)) {
        if (entry.path().extension() == ".png") {
            return entry.path();
        }
    }
    return {};
}

/// Checks that the compositor shows the pixels of the frame: a screenshot of the output matches the snapshot of
/// the window. Set DC_UI_WAYLAND_SHOT to a file name to keep the screenshot.
TEST(Wayland, CompositorShowsTheFrame) {
    WaylandApp f(true);
    if (!f.app) {
        GTEST_SKIP() << "No headless Weston.";
    }
    auto w = f.app->open_window({"Calendar", {800, 600}}, Theme::make(Product::floor, Mode::dark));
    ASSERT_TRUE(w.ok());
    Window& window = *w.value();
    auto& page = window.root().set_content(std::make_unique<Stack>(Axis::vertical));
    page.set_padding(Insets::all(16)).set_align(Align::start);
    for (const gallery::Entry& e : gallery::entries()) {
        if (e.name == "calendar") {
            page.add(e.make()).set_fixed_size({e.width, 0});
        }
    }
    for (int i = 0; i < 5; ++i) {
        (void)f.app->run_once(0.01);
    }
    const auto dir = std::filesystem::temp_directory_path() / ("dc-ui-shot-" + std::to_string(getpid()));
    // The variable of the test process points to the Weston of the test only while the screenshot runs.
    const std::filesystem::path shot = take_screenshot(f.weston.socket(), dir);
    if (shot.empty()) {
        std::filesystem::remove_all(dir);
        GTEST_SKIP() << "No weston-screenshooter.";
    }
    auto screen = read_png(shot);
    ASSERT_TRUE(screen.ok());
    const Image frame = window.snapshot();
    ASSERT_GE(screen.value().width, frame.width);
    ASSERT_GE(screen.value().height, frame.height);
    int different = 0;
    for (int y = 0; y < frame.height; y += 7) {
        for (int x = 0; x < frame.width; x += 7) {
            const Color a = screen.value().at(x, y);
            const Color b = frame.at(x, y);
            if (a.r != b.r || a.g != b.g || a.b != b.b) {
                ++different;
            }
        }
    }
    EXPECT_EQ(different, 0);
    if (const char* keep = std::getenv("DC_UI_WAYLAND_SHOT")) {
        std::filesystem::copy_file(shot, keep, std::filesystem::copy_options::overwrite_existing);
    }
    std::filesystem::remove_all(dir);
}

/// Checks that the text of the own selection comes back without a read through the compositor.
TEST(Wayland, ClipboardKeepsOwnText) {
    WaylandApp f;
    if (!f.app) {
        GTEST_SKIP() << "No headless Weston.";
    }
    auto w = f.app->open_window({"Clipboard", {200, 100}}, Theme::make(Product::floor, Mode::dark));
    ASSERT_TRUE(w.ok());
    Context& ctx = w.value()->root().context();
    ctx.set_clipboard_text("Café del Mar");
    EXPECT_EQ(ctx.clipboard_text(), "Café del Mar");
}

/// Checks that make_platform picks Wayland when WAYLAND_DISPLAY is set, and X11 or an error when DC_UI_PLATFORM
/// says x11.
TEST(Wayland, PlatformSelection) {
    Weston weston;
    if (!weston.ready()) {
        GTEST_SKIP() << "No headless Weston.";
    }
    setenv("WAYLAND_DISPLAY", weston.socket().c_str(), 1);
    auto p = detail::make_platform();
    ASSERT_TRUE(p.ok());
    EXPECT_STREQ(p.value()->name(), "wayland");
    setenv("DC_UI_PLATFORM", "x11", 1);
    auto x = detail::make_platform();
    if (x.ok()) {
        EXPECT_STREQ(x.value()->name(), "x11");
    }
    unsetenv("DC_UI_PLATFORM");
    unsetenv("WAYLAND_DISPLAY");
}

/// Checks the key events of the us layout: text, the shortcut character, Shift and named keys.
TEST(XkbKeyboard, UsLayout) {
    detail::XkbKeyboard kb;
    if (!kb.set_keymap_names("us", "")) {
        GTEST_SKIP() << "No xkeyboard-config data.";
    }
    detail::KeyOutput out = kb.key(KEY_A, true);
    ASSERT_TRUE(out.has_key);
    EXPECT_EQ(out.key.text, "a");
    EXPECT_EQ(out.key.character, 'a');
    EXPECT_TRUE(out.repeats);
    kb.update_modifiers(1, 0, 0, 0);  // Shift is the first modifier of the map.
    out = kb.key(KEY_A, true);
    EXPECT_EQ(out.key.text, "A");
    EXPECT_EQ(out.key.character, 'a');
    EXPECT_EQ(out.key.modifiers, mod_shift);
    kb.update_modifiers(0, 0, 0, 0);
    EXPECT_EQ(kb.key(KEY_ENTER, true).key.key, Key::enter);
    EXPECT_EQ(kb.key(KEY_ENTER, true).key.text, "");
    EXPECT_EQ(kb.key(KEY_F10, true).key.key, Key::f10);
    EXPECT_EQ(kb.key(KEY_PAGEDOWN, true).key.key, Key::page_down);
    out = kb.key(KEY_A, false);
    EXPECT_EQ(out.key.type, KeyType::up);
    EXPECT_EQ(out.key.text, "");
}

/// Checks dead keys with the us intl layout: the accent shows as composed text, the letter ends it with the
/// composed character, and a sequence that the table does not have drops the key.
TEST(XkbKeyboard, DeadKeysCompose) {
    detail::XkbKeyboard kb;
    if (!kb.set_keymap_names("us", "intl")) {
        GTEST_SKIP() << "No xkeyboard-config data.";
    }
    detail::KeyOutput out = kb.key(KEY_APOSTROPHE, true);
    EXPECT_FALSE(out.has_key);
    ASSERT_TRUE(out.has_composition);
    EXPECT_EQ(out.composition.text, "´");
    out = kb.key(KEY_E, true);
    EXPECT_TRUE(out.has_composition);
    EXPECT_EQ(out.composition.text, "");
    ASSERT_TRUE(out.has_key);
    EXPECT_EQ(out.key.text, "é");
    out = kb.key(KEY_E, true);
    EXPECT_FALSE(out.has_composition);
    EXPECT_EQ(out.key.text, "e");
    (void)kb.key(KEY_APOSTROPHE, true);
    out = kb.key(KEY_Q, true);
    EXPECT_TRUE(out.has_composition);
    EXPECT_FALSE(out.has_key);
    (void)kb.key(KEY_APOSTROPHE, true);
    EXPECT_TRUE(kb.reset_compose());
    EXPECT_FALSE(kb.reset_compose());
}

}  // namespace
}  // namespace dc::ui
