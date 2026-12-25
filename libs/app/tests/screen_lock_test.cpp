// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Tests of the locked full-screen mode: the PIN, the limit of the attempts, the settings page and the window.

#include <deckcast/app/main_window.hpp>
#include <deckcast/app/screen_lock.hpp>

#include <gtest/gtest.h>

#include <chrono>
#include <optional>
#include <string>
#include <vector>

#include "widget_finder.hpp"

namespace dc::app {
namespace {

using namespace std::chrono_literals;

/// Checks the hash of a PIN, and that two hashes of the same PIN are different.
TEST(Pin, MatchesOnlyThePin) {
    const PinHash pin = make_pin("4711");
    EXPECT_TRUE(pin.matches("4711"));
    EXPECT_FALSE(pin.matches("4712"));
    EXPECT_FALSE(pin.matches(""));
    EXPECT_NE(make_pin("4711", 10).hash, pin.hash);
    EXPECT_FALSE(PinHash{}.matches(""));
}

/// Checks the texts that can be a PIN.
TEST(Pin, HasFourToTwelveDigits) {
    EXPECT_TRUE(valid_pin("0000"));
    EXPECT_TRUE(valid_pin("123456789012"));
    for (const char* bad : {"", "123", "1234567890123", "12a4", " 1234"}) {
        EXPECT_FALSE(valid_pin(bad)) << bad;
    }
}

/// Checks that the settings keep the state and do not have the PIN, and that a damaged value removes it.
TEST(Pin, StateIsInTheSettings) {
    const LockState state{.pin = make_pin("4711", 10), .locked = true};
    Settings settings;
    state.save(settings);
    EXPECT_EQ(settings.to_json().find("\"4711\""), std::string::npos);
    const LockState loaded = LockState::load(settings);
    EXPECT_EQ(loaded.pin, state.pin);
    EXPECT_TRUE(loaded.locked);
    for (const s64 bad : {s64{0}, s64{-1}, s64{2'000'000'000}}) {
        settings.set("lock.iterations", bad);
        EXPECT_TRUE(LockState::load(settings).pin.empty());
        EXPECT_FALSE(LockState::load(settings).locked);
    }
}

/// Checks that the right PIN is refused too during the wait.
TEST(AttemptLimit, WaitsAfterFiveWrongPins) {
    const PinHash pin = make_pin("4711", 10);
    const AttemptLimit::Time start{1h};
    AttemptLimit limit;
    for (int i = 0; i < 4; ++i) {
        EXPECT_EQ(limit.check(pin, "0000", start), "The PIN is wrong.");
    }
    EXPECT_EQ(limit.check(pin, "0000", start), "Too many wrong PINs. Try again in 60 s.");
    EXPECT_EQ(limit.check(pin, "4711", start + 50s), "Too many wrong PINs. Try again in 10 s.");
    EXPECT_EQ(limit.check(pin, "4711", start + 60s), "");
}

/// Checks the page for a new PIN, a change and the removal.
TEST(ScreenLockPage, SetsAndRemovesThePin) {
    std::optional<PinHash> saved;
    const auto fields = [](const Form& form) {
        std::vector<ui::TextField*> out;
        for (const auto& row : form.children()) {
            if (auto* field = find_widget<ui::TextField>(*row)) {
                out.push_back(field);
            }
        }
        return out;
    };
    ScreenLockPage page(true, [&](const PinHash& pin) { saved = pin; });
    Form form;
    page.build(form);
    const auto text = fields(form);
    ASSERT_EQ(text.size(), 2U);
    EXPECT_TRUE(text[0]->masked());
    EXPECT_EQ(page.check(), "");
    page.save();
    EXPECT_FALSE(saved);  // Empty fields keep the PIN.
    text[0]->set_text("4711");
    EXPECT_EQ(page.check(), "The two PINs are different.");
    text[1]->set_text("4711");
    EXPECT_EQ(page.check(), "");
    page.save();
    ASSERT_TRUE(saved);
    EXPECT_TRUE(saved->matches("4711"));
    auto* remove = find_widget<ui::CheckBox>(form);
    ASSERT_NE(remove, nullptr);
    remove->set_checked(true);
    EXPECT_NE(page.check(), "");
    text[0]->set_text("");
    text[1]->set_text("");
    EXPECT_EQ(page.check(), "");
    page.save();
    EXPECT_TRUE(saved->empty());
    text[0]->set_text("12");
    text[1]->set_text("12");
    remove->set_checked(false);
    EXPECT_EQ(page.check(), "Type a PIN with 4 to 12 digits.");
}

/// A window that permits one command for guests.
class GuestWindow final : public MainWindow {
public:
    /// Builds the window.
    explicit GuestWindow(ui::Root& root) : MainWindow(root, {}) {
        add_app_commands("Quit", "Test");
        add_command({.id = "song.request", .label = "Request", .action = [this] { ++requests; }});
        add_lock_commands();
        add_menus({{"File", {"app.settings", "app.exit", "app.mode"}},
                   {"View", {"song.request", "app.full_screen", "app.lock"}}});
        add_body<ui::Stack>();
        set_actions({.close = [this] { closed = close_allowed(); },
                     .set_window_mode = [this](ui::WindowMode m) { mode = m; },
                     .window_mode = [this] { return mode; },
                     .save_lock = [this](const LockState& s) { saved = s; }});
    }

    int requests{0};
    bool closed{false};
    ui::WindowMode mode{ui::WindowMode::normal};
    LockState saved;
    std::vector<bool> changes;

protected:
    /// Permits the request.
    [[nodiscard]] bool allowed_while_locked(std::string_view command) const override {
        return command == "song.request";
    }
    /// Records the change.
    void lock_changed(bool locked) override { changes.push_back(locked); }
};

/// A root with the window.
class ScreenLockTest : public ::testing::Test {
protected:
    /// Lays out the window.
    void layout() { root_.layout({900, 700}); }
    /// Opens the PIN dialog with the button and types a PIN on its buttons.
    void unlock_with(const std::string& pin) {
        layout();
        if (root_.popup_count() == 0) {
            click_button(root_, *root_.content(), "Unlock");
            layout();
        }
        const ui::Widget& dialog = root_.popup(0);
        for (const char digit : pin) {
            click_button(root_, dialog, std::string(1, digit));
        }
        click_button(root_, dialog, "Unlock");
        layout();
    }

    ui::Root root_{ui::Theme::make(ui::Product::air, ui::Mode::dark)};
    GuestWindow window_{root_};
};

/// Checks the full lock: the window mode, the menu bar, the commands, a wrong PIN and the right PIN.
TEST_F(ScreenLockTest, OpensOnlyWithThePin) {
    EXPECT_EQ(window_.problems(), std::vector<std::string>{});
    window_.set_pin(make_pin("4711", 10));
    EXPECT_TRUE(window_.commands().run("app.full_screen"));
    EXPECT_EQ(window_.mode, ui::WindowMode::full_screen);
    EXPECT_TRUE(window_.commands().run("app.lock"));
    EXPECT_TRUE(window_.screen_locked());
    EXPECT_TRUE(window_.saved.locked);
    EXPECT_EQ(window_.mode, ui::WindowMode::locked);
    EXPECT_FALSE(window_.menu_bar().visible());
    for (const char* id : {"app.exit", "app.settings", "app.mode", "app.full_screen", "app.lock"}) {
        EXPECT_FALSE(window_.commands().run(id)) << id;
    }
    EXPECT_TRUE(window_.commands().run("song.request"));
    EXPECT_EQ(window_.requests, 1);

    unlock_with("0000");
    EXPECT_TRUE(window_.screen_locked());
    EXPECT_EQ(root_.popup_count(), 1U);  // The dialog stays open.
    unlock_with("4711");
    EXPECT_FALSE(window_.screen_locked());
    EXPECT_FALSE(window_.saved.locked);
    EXPECT_EQ(root_.popup_count(), 0U);
    EXPECT_EQ(window_.mode, ui::WindowMode::full_screen);  // The mode before the lock.
    EXPECT_TRUE(window_.menu_bar().visible());
    EXPECT_TRUE(window_.commands().enabled("app.exit"));
    EXPECT_EQ(window_.changes, (std::vector<bool>{true, false}));
}

/// Checks that the close button of the window asks for the PIN.
TEST_F(ScreenLockTest, CloseAsksForThePin) {
    EXPECT_TRUE(window_.close_allowed());
    window_.set_pin(make_pin("4711", 10));
    window_.lock_screen();
    EXPECT_FALSE(window_.close_allowed());
    EXPECT_FALSE(window_.close_allowed());
    EXPECT_EQ(root_.popup_count(), 1U);
}

/// Checks that a restart keeps the lock, and that a state with no PIN does not lock the screen.
TEST_F(ScreenLockTest, StaysLockedAfterARestart) {
    window_.load_lock({.pin = {}, .locked = true});
    EXPECT_FALSE(window_.screen_locked());
    window_.load_lock({.pin = make_pin("4711", 10), .locked = true});
    EXPECT_TRUE(window_.screen_locked());
    EXPECT_EQ(window_.mode, ui::WindowMode::locked);
    EXPECT_FALSE(window_.commands().run("app.exit"));
    unlock_with("4711");
    EXPECT_EQ(window_.mode, ui::WindowMode::normal);
}

/// Checks that the lock without a PIN opens the page to set one.
TEST_F(ScreenLockTest, WithoutAPinOpensTheSettings) {
    window_.lock_screen();
    EXPECT_FALSE(window_.screen_locked());
    EXPECT_EQ(root_.popup_count(), 1U);
}

}  // namespace
}  // namespace dc::app
