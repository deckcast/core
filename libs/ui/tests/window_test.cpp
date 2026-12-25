// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Tests of Window and App. Most tests use a fake window system, so they run on every machine. The tests named Real
// and X11 use the real window system, and skip when the machine has none.

#include <atomic>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/ui.hpp>
#include <deckcast/ui/window.hpp>

#include "fake_platform.hpp"
#include "gallery.hpp"
#include "gl_surface.hpp"
#include "platform/platform.hpp"

#if defined(DC_UI_TEST_X11)
#include <X11/XKBlib.h>
#include <X11/Xlib.h>
#include <X11/keysym.h>

#include <clocale>
#include <cstring>
#endif

namespace dc::ui {
namespace {

/// A widget that records the pointer events that it gets.
class Recorder final : public Widget {
public:
    std::vector<PointerEvent> events;

protected:
    /// Records the event and uses it.
    bool on_pointer(Context&, const PointerEvent& event) override {
        events.push_back(event);
        return true;
    }
};

/// An App with a fake window system and one open window.
struct FakeApp {
    /// Makes the App and opens a 200 × 100 window.
    explicit FakeApp(f32 scale = 1.0f) {
        auto p = std::make_unique<FakePlatform>(state, scale);
        platform = p.get();
        app = App::create(std::move(p));
        auto w = app->open_window({"Test", {200, 100}}, Theme::make(Product::floor, Mode::dark));
        EXPECT_TRUE(w.ok());
        window = w.value();
    }

    FakeState state;
    FakePlatform* platform{nullptr};
    std::unique_ptr<App> app;
    Window* window{nullptr};
};

/// Gives the node of an id in an update, or null.
const AccessNode* node_in(const AccessUpdate& update, AccessId id) {
    for (const AccessNode& n : update.nodes) {
        if (n.id == id) {
            return &n;
        }
    }
    return nullptr;
}

/// A file dialog uses the dialog of the system and gets its answer on the main thread, uses the dc_ui dialog when
/// the system has none, and gives no answer to a window that closed.
TEST(Window, FileDialogUsesTheSystemThenFallsBack) {
    FakeApp f;
    f.window->root().set_content(std::make_unique<Button>("Open"));
    f.app->run_once(0);
    f.state.native_dialog = FileDialogStatus::chosen;
    std::optional<FileDialogResult> result;
    f.window->show_file_dialog({}, [&result](FileDialogResult r) { result = std::move(r); });
    EXPECT_EQ(f.state.dialog_calls, 0);  // The dialog opens in the next loop step, outside of event handling.
    f.app->run_once(0);
    f.app->run_once(0);
    EXPECT_EQ(f.state.dialog_calls, 1);
    ASSERT_TRUE(result);
    EXPECT_EQ(result->status, FileDialogStatus::chosen);
    EXPECT_EQ(result->paths, std::vector<std::filesystem::path>{"/music/a.flac"});

    result.reset();
    f.state.native_dialog.reset();
    f.window->show_file_dialog({}, [&result](FileDialogResult r) { result = std::move(r); });
    f.app->run_once(0);
    f.app->run_once(0);
    EXPECT_FALSE(result);
    EXPECT_EQ(f.window->root().popup_count(), 1u);  // The dc_ui dialog.

    // A window that closes before the answer does not get it.
    f.state.native_dialog = FileDialogStatus::chosen;
    bool called = false;
    f.window->show_file_dialog({}, [&called](FileDialogResult) { called = true; });
    f.window->close();
    f.app->run_once(0);
    f.app->run_once(0);
    EXPECT_FALSE(called);
}

/// A screen reader that starts on another thread gets the full tree on the next frame, then only the changes. Its
/// requests run on the UI thread. After it stops, the window makes no more updates.
TEST(Window, ScreenReaderGetsTheTreeAndActs) {
    FakeApp f;
    auto& col = f.window->root().set_content(std::make_unique<Stack>(Axis::vertical));
    auto& play = col.emplace<Button>("Play");
    auto& volume = col.emplace<Slider>(0.5f);
    int clicks = 0;
    play.on_click([&clicks] { ++clicks; });
    ASSERT_NE(f.state.channel, nullptr);
    EXPECT_EQ(f.state.channel->title(), "Test");
    f.app->run_once(0);
    EXPECT_TRUE(f.state.access_updates.empty());  // No screen reader yet: no tree work.

    const int wakes = f.platform->wakes;
    std::thread([&f] { f.state.channel->activate(); }).join();
    EXPECT_GT(f.platform->wakes, wakes);
    f.app->run_once(0);
    ASSERT_EQ(f.state.access_updates.size(), 1u);
    EXPECT_TRUE(f.state.access_updates[0].full);
    ASSERT_NE(node_in(f.state.access_updates[0], play.access_id()), nullptr);
    EXPECT_EQ(node_in(f.state.access_updates[0], play.access_id())->name, "Play");
    f.app->run_once(0);
    EXPECT_EQ(f.state.access_updates.size(), 1u);  // Nothing changed.

    std::thread([&] {
        f.state.channel->request(AccessRequest{play.access_id(), AccessAction::click, 0});
        f.state.channel->request(AccessRequest{volume.access_id(), AccessAction::set_value, 0.8});
    }).join();
    EXPECT_EQ(clicks, 0);  // The requests wait for the UI thread.
    f.app->run_once(0);
    EXPECT_EQ(clicks, 1);
    EXPECT_FLOAT_EQ(volume.value(), 0.8f);
    ASSERT_EQ(f.state.access_updates.size(), 2u);
    const AccessUpdate& change = f.state.access_updates[1];
    EXPECT_FALSE(change.full);
    ASSERT_NE(node_in(change, volume.access_id()), nullptr);
    EXPECT_EQ(node_in(change, volume.access_id())->value, "80%");
    EXPECT_EQ(node_in(change, play.access_id()), nullptr);

    f.state.channel->deactivate();
    volume.set_value(0.1f);
    f.window->root().context().invalidate();
    f.app->run_once(0);
    EXPECT_EQ(f.state.access_updates.size(), 2u);

    f.window->set_title("Deck A");
    EXPECT_EQ(f.state.channel->title(), "Deck A");
}

/// Checks that the first loop step paints a frame at the scale of the window.
TEST(Window, FirstStepPaintsTheFrameAtTheScale) {
    FakeApp f(2.0f);
    EXPECT_EQ(f.state.title, "Test");
    EXPECT_EQ(f.app->backend(), "fake");
    EXPECT_TRUE(f.app->run_once(0));
    EXPECT_EQ(f.state.presents, 1);
    EXPECT_EQ(f.state.last_width, 400);
    EXPECT_EQ(f.state.last_height, 200);
    EXPECT_EQ(f.window->frames(), 1u);
    const Image shot = f.window->snapshot();
    ASSERT_EQ(shot.width, 400);
    EXPECT_EQ(shot.at(0, 0), Theme::make(Product::floor, Mode::dark).colors.page);
}

/// Checks that an idle loop waits with no limit and paints nothing.
TEST(Window, IdleStepWaitsWithNoLimitAndDoesNotPaint) {
    FakeApp f;
    (void)f.app->run_once(-1);
    ASSERT_EQ(f.state.presents, 1);
    EXPECT_EQ(f.platform->timeouts.back(), 0.0);  // The first frame was pending.
    // The first tick saw the pending frame, so the loop checks one more frame before it waits with no limit.
    (void)f.app->run_once(-1);
    (void)f.app->run_once(-1);
    EXPECT_EQ(f.state.presents, 1);
    EXPECT_LT(f.platform->timeouts.back(), 0.0);
}

/// Checks that a resize paints at once, and that an expose shows the last frame again.
TEST(Window, ResizePaintsAtOnceAndExposeShowsTheLastFrame) {
    FakeApp f;
    (void)f.app->run_once(0);
    f.state.events->on_resize({300, 150}, 1.0f);
    EXPECT_EQ(f.state.presents, 2);
    EXPECT_EQ(f.state.last_width, 300);
    EXPECT_EQ(f.window->size(), (Size{300, 150}));
    EXPECT_EQ(f.window->root().size(), (Size{300, 150}));
    f.state.events->on_expose();
    EXPECT_EQ(f.state.presents, 3);
    EXPECT_EQ(f.state.last_width, 300);
}

/// Checks that the close function can keep the window open, and that the loop ends when it closes.
TEST(Window, CloseFunctionCanKeepTheWindowOpen) {
    FakeApp f;
    bool allow = false;
    f.window->set_on_close([&] { return allow; });
    f.state.events->on_close_request();
    EXPECT_TRUE(f.app->run_once(0));
    EXPECT_FALSE(f.state.destroyed);
    allow = true;
    f.state.events->on_close_request();
    EXPECT_FALSE(f.app->run_once(0));
    EXPECT_TRUE(f.state.destroyed);
    EXPECT_TRUE(f.app->windows().empty());
}

/// Checks that two near clicks make a double click, and that a far click starts again.
TEST(Window, CountsDoubleClicks) {
    FakeApp f;
    auto& rec = f.window->root().set_content(std::make_unique<Recorder>());
    (void)f.app->run_once(0);
    PointerEvent down;
    down.type = PointerType::down;
    down.button = PointerButton::left;
    down.position = {50, 50};
    PointerEvent up = down;
    up.type = PointerType::up;
    f.state.events->on_pointer(down);
    f.state.events->on_pointer(up);
    f.state.events->on_pointer(down);
    f.state.events->on_pointer(up);
    down.position = {90, 50};  // Too far away: a new single click.
    f.state.events->on_pointer(down);
    ASSERT_EQ(rec.events.size(), 5u);
    EXPECT_EQ(rec.events[0].clicks, 1);
    EXPECT_EQ(rec.events[2].clicks, 2);
    EXPECT_EQ(rec.events[3].clicks, 2);
    EXPECT_EQ(rec.events[4].clicks, 1);
}

/// Checks that the zoom changes the size of the content and the positions of the pointer, and not the frame.
TEST(Window, ZoomScalesTheContent) {
    FakeApp f;
    auto& rec = f.window->root().set_content(std::make_unique<Recorder>());
    (void)f.app->run_once(0);
    f.window->set_zoom(2.0f);
    (void)f.app->run_once(0);
    EXPECT_EQ(f.window->size(), (Size{100, 50}));
    EXPECT_EQ(f.window->root().size(), (Size{100, 50}));
    EXPECT_FLOAT_EQ(f.window->scale(), 2.0f);
    EXPECT_EQ(f.state.last_width, 200);
    PointerEvent down;
    down.type = PointerType::down;
    down.button = PointerButton::left;
    down.position = {80, 40};
    f.state.events->on_pointer(down);
    ASSERT_EQ(rec.events.size(), 1u);
    EXPECT_FLOAT_EQ(rec.events[0].position.x, 40.0f);
    EXPECT_FLOAT_EQ(rec.events[0].position.y, 20.0f);
    f.state.events->on_resize({400, 200}, 1.5f);
    EXPECT_EQ(f.window->size(), (Size{200, 100}));
    EXPECT_FLOAT_EQ(f.window->scale(), 3.0f);
    f.window->set_zoom(100.0f);
    EXPECT_FLOAT_EQ(f.window->zoom(), 3.0f);
}

/// Checks that a key that no widget uses goes to the key function.
TEST(Window, UnusedKeysGoToTheKeyFunction) {
    FakeApp f;
    std::vector<std::string> keys;
    f.window->set_on_key([&](const KeyEvent& e) { keys.push_back(e.text); });
    KeyEvent k;
    k.text = "d";
    f.state.events->on_key(k);
    ASSERT_EQ(keys.size(), 1u);
    EXPECT_EQ(keys[0], "d");
}

/// Checks that the window turns the input method on for a text field, gives it the caret, resets it on a focus
/// move, and turns it off for a button.
TEST(Window, TextInputFollowsTheFocus) {
    FakeApp f;
    auto& col = f.window->root().set_content(std::make_unique<Stack>(Axis::vertical));
    auto& a = col.emplace<TextField>("one");
    auto& b = col.emplace<TextField>("two");
    auto& button = col.emplace<Button>("Go");
    (void)f.app->run_once(0);
    EXPECT_EQ(f.state.text_input_calls, 0);
    f.window->root().set_focus(&a);
    (void)f.app->run_once(0);
    EXPECT_TRUE(f.state.text_active);
    EXPECT_TRUE(a.bounds().contains({f.state.caret.x, f.state.caret.y + 1}));
    const int resets = f.state.resets;
    CompositionEvent e;
    e.text = "\u00B4";
    e.caret = e.text.size();
    f.state.events->on_composition(e);
    EXPECT_EQ(a.composition(), e.text);
    f.window->root().set_focus(&b);
    (void)f.app->run_once(0);
    EXPECT_EQ(a.composition(), "");
    EXPECT_EQ(f.state.resets, resets + 1);
    EXPECT_TRUE(b.bounds().contains({f.state.caret.x, f.state.caret.y + 1}));
    f.window->root().set_focus(&button);
    (void)f.app->run_once(0);
    EXPECT_FALSE(f.state.text_active);
}

/// Checks that post from another thread wakes the loop, and that the function runs on the loop.
TEST(Window, PostRunsOnTheLoopAndWakesIt) {
    FakeApp f;
    int ran = 0;
    std::thread t([&] { f.app->post([&] { ++ran; }); });
    t.join();
    EXPECT_EQ(f.platform->wakes.load(), 1);
    EXPECT_EQ(ran, 0);
    (void)f.app->run_once(0);
    EXPECT_EQ(ran, 1);
}

/// Checks that a continuous window waits one frame at most and calls the frame function.
TEST(Window, ContinuousWindowWaitsOneFrameAtMost) {
    FakeApp f;
    int frames = 0;
    f.window->set_continuous(true);
    f.window->set_on_frame([&](f64) { ++frames; });
    (void)f.app->run_once(-1);
    (void)f.app->run_once(-1);
    EXPECT_EQ(frames, 2);
    EXPECT_GE(f.platform->timeouts.back(), 0.0);
    EXPECT_LE(f.platform->timeouts.back(), 1.0 / 60.0 + 1e-9);
}

/// Checks that a title change goes to the native window.
TEST(Window, TitleChangeGoesToTheNativeWindow) {
    FakeApp f;
    f.window->set_title("Floor");
    EXPECT_EQ(f.state.title, "Floor");
}

/// Checks that the native window gets each change of the mode.
TEST(Window, ModeGoesToTheNativeWindow) {
    FakeApp f;
    EXPECT_EQ(f.window->mode(), WindowMode::normal);
    f.window->set_mode(WindowMode::locked);
    EXPECT_EQ(f.state.mode, WindowMode::locked);
    f.window->set_mode(WindowMode::normal);
    EXPECT_EQ(f.state.mode, WindowMode::normal);
    EXPECT_EQ(f.window->mode(), WindowMode::normal);
}

/// Covers the display with a real window and gives it the old size again. Skips when there is no window system. Some
/// window systems do not permit the change, so the test checks only that the window gets its old size.
TEST(Window, RealWindowGoesToFullScreenAndBack) {
    auto created = App::create();
    if (!created.ok()) {
        GTEST_SKIP() << "No window system: " << created.error().message;
    }
    auto app = std::move(created).value();
    auto w = app->open_window({"dc_ui test", {400, 300}}, Theme::make(Product::dub, Mode::light));
    ASSERT_TRUE(w.ok()) << w.error().message;
    Window* window = w.value();
    window->root().set_content(std::make_unique<Button>("OK"));
    const auto run = [&app](int steps) {
        for (int i = 0; i < steps; ++i) {
            app->run_once(0.02);
        }
    };
    run(10);
    const Size before = window->size();
    window->set_mode(WindowMode::locked);
    run(20);
    const Size covered = window->size();
    window->set_mode(WindowMode::normal);
    run(20);
    RecordProperty("covered", std::to_string(covered.width) + " x " + std::to_string(covered.height));
    EXPECT_GE(covered.width, before.width);
    EXPECT_NEAR(window->size().width, before.width, 1.0F);
    EXPECT_NEAR(window->size().height, before.height, 1.0F);
}

/// Opens a real window and checks that it shows a frame. Skips when there is no window system.
TEST(Window, RealWindowShowsAFrame) {
    auto created = App::create();
    if (!created.ok()) {
        GTEST_SKIP() << "No window system: " << created.error().message;
    }
    auto app = std::move(created).value();
    auto w = app->open_window({"dc_ui test", {120, 80}}, Theme::make(Product::dub, Mode::light));
    ASSERT_TRUE(w.ok()) << w.error().message;
    Window* window = w.value();
    window->root().set_content(std::make_unique<Button>("OK"));
    for (int i = 0; i < 20 && window->frames() == 0; ++i) {
        (void)app->run_once(0.05);
    }
    EXPECT_GE(window->frames(), 1u);
    const Image shot = window->snapshot();
    EXPECT_EQ(shot.width, static_cast<int>(window->size().width * window->scale() + 0.5f));
    window->close();
    EXPECT_FALSE(app->run_once(0));
}

/// Checks that the widgets of a window use the clipboard of the platform.
TEST(Window, UsesThePlatformClipboard) {
    FakeApp f;
    Context& ctx = f.window->root().context();
    ctx.set_clipboard_text("Track 01");
    EXPECT_EQ(f.platform->clipboard, "Track 01");
    f.platform->clipboard = "From another program";
    EXPECT_EQ(ctx.clipboard_text(), "From another program");
}

/// Checks a round trip through the clipboard of the real window system, with text that is not ASCII.
TEST(Window, RealClipboardKeepsUtf8) {
    auto created = App::create();
    if (!created.ok()) {
        GTEST_SKIP() << "No window system: " << created.error().message;
    }
    auto app = std::move(created).value();
    auto w = app->open_window({"dc_ui clipboard", {120, 80}}, Theme::make(Product::label, Mode::dark));
    ASSERT_TRUE(w.ok()) << w.error().message;
    Context& ctx = w.value()->root().context();
    const std::string text =
        "Gr\xC3\xBC\xC3\x9F"
        "e \xE2\x9C\x93 Bj\xC3\xB6rk";
    ctx.set_clipboard_text(text);
    EXPECT_EQ(ctx.clipboard_text(), text);
}

#if defined(DC_UI_TEST_X11)
/// Finds the window with a title under a parent, or gives None.
::Window find_window(Display* d, ::Window parent, const char* title) {
    ::Window root_return = 0;
    ::Window parent_return = 0;
    ::Window* children = nullptr;
    unsigned int count = 0;
    ::Window found = 0;
    if (XQueryTree(d, parent, &root_return, &parent_return, &children, &count) == 0) {
        return 0;
    }
    for (unsigned int i = 0; i < count && found == 0; ++i) {
        char* name = nullptr;
        if (XFetchName(d, children[i], &name) != 0 && name != nullptr) {
            if (std::strcmp(name, title) == 0) {
                found = children[i];
            }
            (void)XFree(name);
        }
        if (found == 0) {
            found = find_window(d, children[i], title);
        }
    }
    if (children != nullptr) {
        (void)XFree(children);
    }
    return found;
}

/// Sends a key press and release with a modifier state to a window from another connection.
void send_key(Display* d, ::Window w, KeyCode code, unsigned int state = 0) {
    XEvent ev{};
    ev.xkey.type = KeyPress;
    ev.xkey.display = d;
    ev.xkey.window = w;
    ev.xkey.root = DefaultRootWindow(d);
    ev.xkey.time = CurrentTime;
    ev.xkey.keycode = code;
    ev.xkey.state = state;
    ev.xkey.same_screen = True;
    XSendEvent(d, w, True, KeyPressMask, &ev);
    ev.xkey.type = KeyRelease;
    XSendEvent(d, w, True, KeyReleaseMask, &ev);
    XFlush(d);
}

/// Checks the dead key path of the X11 backend: the local input method keeps the dead key, the window shows its
/// accent as composed text, and the next letter gives the composed character. Ctrl+Shift+U and hexadecimal digits
/// give the character of a code point.
TEST(Window, X11DeadKeyAndCodePoint) {
    if (std::setlocale(LC_CTYPE, "C.UTF-8") == nullptr) {
        GTEST_SKIP() << "No C.UTF-8 locale.";
    }
    Display* d = XOpenDisplay(nullptr);
    if (d == nullptr) {
        GTEST_SKIP() << "No X display.";
    }
    // Put dead_acute on a key code that has no symbol, before the App connects, so that it sees the new map.
    int min_code = 0;
    int max_code = 0;
    XDisplayKeycodes(d, &min_code, &max_code);
    KeyCode dead = 0;
    for (int c = max_code; c >= min_code && dead == 0; --c) {
        if (XkbKeycodeToKeysym(d, static_cast<KeyCode>(c), 0, 0) == NoSymbol) {
            dead = static_cast<KeyCode>(c);
        }
    }
    const KeyCode letter = XKeysymToKeycode(d, XK_e);
    if (dead == 0 || letter == 0) {
        XCloseDisplay(d);
        GTEST_SKIP() << "No free key code.";
    }
    KeySym sym = XK_dead_acute;
    XChangeKeyboardMapping(d, dead, 1, &sym, 1);
    XSync(d, False);
    {
        auto app = std::move(App::create()).value();
        auto w = app->open_window({"dc-dead-key", {240, 60}}, Theme::make(Product::floor, Mode::dark));
        ASSERT_TRUE(w.ok());
        auto& field = w.value()->root().set_content(std::make_unique<TextField>("caf"));
        w.value()->root().set_focus(&field);
        (void)app->run_once(0.01);
        const ::Window win = find_window(d, DefaultRootWindow(d), "dc-dead-key");
        ASSERT_NE(win, 0u);
        // Xvfb has no window manager, so give the window the focus here. The input context works with the focus.
        XSetInputFocus(d, win, RevertToParent, CurrentTime);
        XSync(d, False);
        for (int i = 0; i < 5; ++i) {
            (void)app->run_once(0.01);
        }
        send_key(d, win, dead);
        for (int i = 0; i < 50 && field.composition().empty(); ++i) {
            (void)app->run_once(0.01);
        }
        EXPECT_EQ(field.composition(), "\u00B4");
        send_key(d, win, letter);
        for (int i = 0; i < 50 && field.text() == "caf"; ++i) {
            (void)app->run_once(0.01);
        }
        EXPECT_EQ(field.composition(), "");
        EXPECT_EQ(field.text(), "caf\u00E9");
        // Ctrl+Shift+U, 2, 6, 6, B and Space type U+266B.
        send_key(d, win, XKeysymToKeycode(d, XK_u), ControlMask | ShiftMask);
        for (KeySym s : {KeySym{XK_2}, KeySym{XK_6}, KeySym{XK_6}, KeySym{XK_b}, KeySym{XK_space}}) {
            send_key(d, win, XKeysymToKeycode(d, s));
        }
        for (int i = 0; i < 50 && field.text() == "caf\u00E9"; ++i) {
            (void)app->run_once(0.01);
        }
        EXPECT_EQ(field.text(), "caf\u00E9\u266B");
    }
    sym = NoSymbol;
    XChangeKeyboardMapping(d, dead, 1, &sym, 1);
    XCloseDisplay(d);
}

/// A locked window takes all keys of the display, so a different program cannot get them. When a different program has
/// the keys at the time of the lock, the window takes them as soon as it can.
TEST(Window, X11LockedModeTakesTheKeyboard) {
    Display* d = XOpenDisplay(nullptr);
    if (d == nullptr) {
        GTEST_SKIP() << "No X display.";
    }
    auto created = App::create();
    if (!created.ok() || std::string(created.value()->backend()) != "x11") {
        XCloseDisplay(d);
        GTEST_SKIP() << "No X11 platform.";
    }
    auto app = std::move(created).value();
    auto w = app->open_window({"dc-locked", {240, 60}}, Theme::make(Product::floor, Mode::dark));
    ASSERT_TRUE(w.ok()) << w.error().message;
    const ::Window root = DefaultRootWindow(d);
    /// Runs the event loop, and then tries to take the keys for the other program.
    const auto grab = [&] {
        for (int i = 0; i < 10; ++i) {
            (void)app->run_once(0.01);
        }
        return XGrabKeyboard(d, root, False, GrabModeAsync, GrabModeAsync, CurrentTime);
    };
    const auto release = [&] {
        XUngrabKeyboard(d, CurrentTime);
        XSync(d, False);
    };
    EXPECT_EQ(grab(), GrabSuccess);

    // The other program has the keys now. The window gets them when it gets the focus.
    w.value()->set_mode(WindowMode::locked);
    release();
    XSetInputFocus(d, find_window(d, root, "dc-locked"), RevertToParent, CurrentTime);
    XSync(d, False);
    EXPECT_EQ(grab(), AlreadyGrabbed);

    w.value()->set_mode(WindowMode::full_screen);
    EXPECT_EQ(grab(), GrabSuccess);
    release();
    w.value()->set_mode(WindowMode::locked);
    EXPECT_EQ(grab(), AlreadyGrabbed);
    w.value()->set_mode(WindowMode::normal);
    EXPECT_EQ(grab(), GrabSuccess);
    release();
    XCloseDisplay(d);
}

/// Checks the X11 selection protocol between two connections: one App owns the CLIPBOARD selection and answers in
/// its event loop on another thread, and the other App asks for UTF8_STRING.
TEST(Window, X11ClipboardCrossesConnections) {
    {
        auto probe = App::create();
        if (!probe.ok()) {
            GTEST_SKIP() << "No window system: " << probe.error().message;
        }
    }
    const std::string text = "Daft Punk \xE2\x80\x94 Discovery";
    std::atomic<bool> ready{false};
    std::atomic<bool> failed{false};
    std::atomic<bool> stop{false};
    std::thread owner([&] {
        auto created = App::create();
        // Report the error of the window system, and let the main thread stop waiting.
        if (!created.ok()) {
            ADD_FAILURE() << "The owner cannot connect: " << created.error().message;
            failed = true;
            ready = true;
            return;
        }
        auto app = std::move(created).value();
        auto w = app->open_window({"owner", {60, 40}}, Theme::make(Product::floor, Mode::dark));
        if (!w.ok()) {
            ADD_FAILURE() << "The owner cannot open a window: " << w.error().message;
            failed = true;
            ready = true;
            return;
        }
        w.value()->root().context().set_clipboard_text(text);
        ready = true;
        while (!stop) {
            (void)app->run_once(0.01);
        }
    });
    while (!ready) {
        std::this_thread::yield();
    }
    if (failed) {
        owner.join();
        return;
    }
    {
        auto created = App::create();
        if (!created.ok()) {
            ADD_FAILURE() << "The reader cannot connect: " << created.error().message;
            stop = true;
            owner.join();
            return;
        }
        auto app = std::move(created).value();
        auto w = app->open_window({"reader", {60, 40}}, Theme::make(Product::floor, Mode::dark));
        EXPECT_TRUE(w.ok());
        if (w.ok()) {
            EXPECT_EQ(w.value()->root().context().clipboard_text(), text);
        }
    }
    stop = true;
    owner.join();
}

/// Sends an XDND client message from a source window to a target window.
void send_xdnd(Display* d, ::Window target, const char* type, long l0, long l1, long l2, long l3, long l4) {
    XEvent e{};
    e.xclient.type = ClientMessage;
    e.xclient.display = d;
    e.xclient.window = target;
    e.xclient.message_type = XInternAtom(d, type, False);
    e.xclient.format = 32;
    e.xclient.data.l[0] = l0;
    e.xclient.data.l[1] = l1;
    e.xclient.data.l[2] = l2;
    e.xclient.data.l[3] = l3;
    e.xclient.data.l[4] = l4;
    XSendEvent(d, target, False, NoEventMask, &e);
    XFlush(d);
}

/// Plays a file manager that drags two files onto a dc_ui window with the XDND protocol: enter, a position over a
/// widget that takes files, the drop, and the conversion of XdndSelection to text/uri-list.
TEST(Window, X11DropsFiles) {
    Display* d = XOpenDisplay(nullptr);
    if (d == nullptr) {
        GTEST_SKIP() << "No X display.";
    }
    auto created = App::create();
    if (!created.ok() || std::string(created.value()->backend()) != "x11") {
        XCloseDisplay(d);
        GTEST_SKIP() << "No X11 platform.";
    }
    auto app = std::move(created).value();
    auto w = app->open_window({"dc-drop", {300, 200}}, Theme::make(Product::label, Mode::dark));
    ASSERT_TRUE(w.ok());
    Root& root = w.value()->root();
    auto& page = root.set_content(std::make_unique<Stack>(Axis::vertical));
    page.set_padding(Insets::all(20));
    auto& zone = page.emplace<ImageView>(120.0f);
    std::vector<std::filesystem::path> dropped;
    /// Keeps the dropped files.
    zone.on_drop_files([&dropped](Context&, const std::vector<std::filesystem::path>& files) { dropped = files; });
    (void)app->run_once(0.01);
    const ::Window win = find_window(d, DefaultRootWindow(d), "dc-drop");
    ASSERT_NE(win, 0u);
    const ::Window src = XCreateSimpleWindow(d, DefaultRootWindow(d), 0, 0, 1, 1, 0, 0, 0);
    const Atom selection = XInternAtom(d, "XdndSelection", False);
    const Atom uri_list = XInternAtom(d, "text/uri-list", False);
    const Atom copy = XInternAtom(d, "XdndActionCopy", False);
    XSetSelectionOwner(d, selection, src, CurrentTime);

    /// Runs the loop of the app until the source window gets a client message of a type, and gives it.
    const auto wait_message = [&](const char* type) {
        const Atom want = XInternAtom(d, type, False);
        for (int i = 0; i < 200; ++i) {
            (void)app->run_once(0.01);
            XEvent e{};
            while (XCheckTypedWindowEvent(d, src, ClientMessage, &e) == True) {
                if (e.xclient.message_type == want) {
                    return std::optional<XClientMessageEvent>(e.xclient);
                }
            }
            if (XCheckTypedWindowEvent(d, src, SelectionRequest, &e) == True) {
                // The target asks for the files: put the list in its property and tell it.
                const XSelectionRequestEvent& r = e.xselectionrequest;
                const std::string list =
                    "file:///music/Blue%20Train.flac\r\n# a comment\r\nfile:///music/cover.jpg\r\n";
                XChangeProperty(d, r.requestor, r.property, uri_list, 8, PropModeReplace,
                                reinterpret_cast<const unsigned char*>(list.data()), static_cast<int>(list.size()));
                XEvent n{};
                n.xselection.type = SelectionNotify;
                n.xselection.requestor = r.requestor;
                n.xselection.selection = r.selection;
                n.xselection.target = r.target;
                n.xselection.property = r.property;
                n.xselection.time = r.time;
                XSendEvent(d, r.requestor, False, NoEventMask, &n);
                XFlush(d);
            }
        }
        return std::optional<XClientMessageEvent>{};
    };

    /// Gives the position of a window point on the root window, packed as XDND sends it.
    const auto packed = [&](int x, int y) {
        int rx = 0;
        int ry = 0;
        ::Window child = None;
        XTranslateCoordinates(d, win, DefaultRootWindow(d), x, y, &rx, &ry, &child);
        return (static_cast<long>(rx) << 16) | static_cast<long>(ry);
    };

    const f32 scale = w.value()->scale();
    /// Gives a logical position in physical pixels.
    const auto at = [scale](f32 v) { return static_cast<int>(v * scale); };
    send_xdnd(d, win, "XdndEnter", static_cast<long>(src), 5L << 24, static_cast<long>(uri_list), 0, 0);
    // Outside the widget: no widget takes the files.
    send_xdnd(d, win, "XdndPosition", static_cast<long>(src), 0, packed(at(250), at(180)), CurrentTime,
              static_cast<long>(copy));
    auto status = wait_message("XdndStatus");
    ASSERT_TRUE(status.has_value());
    EXPECT_EQ(status->data.l[1] & 1, 0);
    EXPECT_EQ(root.drop_target(), nullptr);
    // Over the widget: it takes the files, and Root marks it.
    send_xdnd(d, win, "XdndPosition", static_cast<long>(src), 0, packed(at(60), at(60)), CurrentTime,
              static_cast<long>(copy));
    status = wait_message("XdndStatus");
    ASSERT_TRUE(status.has_value());
    EXPECT_EQ(status->data.l[1] & 1, 1);
    EXPECT_EQ(static_cast<Atom>(status->data.l[4]), copy);
    EXPECT_EQ(root.drop_target(), &zone);
    EXPECT_TRUE(zone.drop_hovered());

    send_xdnd(d, win, "XdndDrop", static_cast<long>(src), 0, CurrentTime, 0, 0);
    const auto finished = wait_message("XdndFinished");
    ASSERT_TRUE(finished.has_value());
    EXPECT_EQ(finished->data.l[1] & 1, 1);
    EXPECT_EQ(dropped, (std::vector<std::filesystem::path>{"/music/Blue Train.flac", "/music/cover.jpg"}));
    EXPECT_EQ(root.drop_target(), nullptr);
    EXPECT_FALSE(zone.drop_hovered());

    // A drag that leaves clears the mark.
    send_xdnd(d, win, "XdndEnter", static_cast<long>(src), 5L << 24, static_cast<long>(uri_list), 0, 0);
    send_xdnd(d, win, "XdndPosition", static_cast<long>(src), 0, packed(at(60), at(60)), CurrentTime,
              static_cast<long>(copy));
    ASSERT_TRUE(wait_message("XdndStatus").has_value());
    EXPECT_EQ(root.drop_target(), &zone);
    send_xdnd(d, win, "XdndLeave", static_cast<long>(src), 0, 0, 0, 0);
    for (int i = 0; i < 20 && root.drop_target() != nullptr; ++i) {
        (void)app->run_once(0.01);
    }
    EXPECT_EQ(root.drop_target(), nullptr);
    XDestroyWindow(d, src);
    XCloseDisplay(d);
}
#endif

/// Checks that the CPU drivers of Mesa and Windows count as software, and hardware drivers do not.
TEST(Window, SoftwareGlDriversAreKnown) {
    EXPECT_TRUE(detail::GlSurface::is_software("llvmpipe (LLVM 17.0.6, 256 bits)"));
    EXPECT_TRUE(detail::GlSurface::is_software("GDI Generic"));
    EXPECT_FALSE(detail::GlSurface::is_software("NVIDIA GeForce RTX 4070/PCIe/SSE2"));
    EXPECT_FALSE(detail::GlSurface::is_software("AMD Radeon Graphics (radeonsi, gfx1103)"));
}

/// Renders each gallery card in a GPU window and compares the frame with the CPU renderer. The GPU uses 4x
/// multisampling for the edges, so the test allows more different edge pixels than the golden-image test. Skips when
/// the machine has no OpenGL 3.3.
TEST(Window, GpuFramesMatchTheCpuRenderer) {
    auto created = App::create();
    if (!created.ok()) {
        GTEST_SKIP() << "No window system: " << created.error().message;
    }
    auto app = std::move(created).value();
    const Theme theme = Theme::make(Product::floor, Mode::dark);
    for (const auto& entry : gallery::entries()) {
        SCOPED_TRACE(entry.name);
        const Image cpu = gallery::render(entry, theme, 1.0f);
        WindowOptions options{"dc_ui gpu test", {static_cast<f32>(cpu.width), static_cast<f32>(cpu.height)}};
        options.min_size = {1, 1};
        options.renderer = Renderer::gpu;
        auto w = app->open_window(options, theme);
        if (!w.ok()) {
            GTEST_SKIP() << "No OpenGL 3.3: " << w.error().message;
        }
        Window* window = w.value();
        ASSERT_EQ(window->renderer(), Renderer::gpu);
        if (window->scale() != 1.0f) {
            window->close();
            GTEST_SKIP() << "The display scale is not 1.";
        }
        auto& page = window->root().set_content(std::make_unique<Stack>(Axis::vertical));
        page.set_padding(Insets::all(16)).set_align(Align::start);
        auto& card = page.add(entry.make());
        card.set_fixed_size({entry.width, static_cast<f32>(cpu.height) - 32.0f});
        window->root().tick(0.0);
        if (entry.open) {
            window->root().layout({static_cast<f32>(cpu.width), static_cast<f32>(cpu.height)});
            entry.open(window->root());
        }
        const Image gpu = window->snapshot();
        window->close();
        (void)app->run_once(0);
        ASSERT_EQ(gpu.width, cpu.width);
        ASSERT_EQ(gpu.height, cpu.height);
        const ImageDiff diff = compare_images(gpu, cpu, 48);
        EXPECT_LT(diff.over_fraction, 0.03)
            << diff.over << " pixels differ, largest channel difference " << diff.max_channel_delta;
        if (diff.over_fraction >= 0.03) {
            (void)write_png(gpu, entry.name + "-gpu.png");
            (void)write_png(cpu, entry.name + "-cpu.png");
        }
    }
}

}  // namespace
}  // namespace dc::ui
