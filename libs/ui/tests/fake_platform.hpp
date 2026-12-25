// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A window system for tests that shows no window. The tests of dc_ui and dc_app use it.

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/window.hpp>

#include "platform/platform.hpp"

namespace dc::ui {

/// The state of a fake window, which the test reads after the App owns the window.
struct FakeState {
    int presents{0};
    int last_width{0};
    int last_height{0};
    u32 first_pixel{0};
    std::string title;
    detail::WindowEvents* events{nullptr};
    bool destroyed{false};
    int text_input_calls{0};
    bool text_active{false};
    Rect caret;
    int resets{0};
    std::shared_ptr<detail::AccessChannel> channel;
    std::vector<AccessUpdate> access_updates;
    std::optional<FileDialogStatus> native_dialog;  ///< The answer of the system dialog, or none for no dialog.
    int dialog_calls{0};
    WindowMode mode{WindowMode::normal};
    std::optional<Mode> frame_mode;                                      ///< The last mode of the window frame.
    std::optional<Mode> system_mode;                                     ///< The mode of the fake system, or none.
    std::function<void()> report_system_mode;                            ///< Tells the App that system_mode changed.
    std::function<void(std::vector<std::filesystem::path>)> open_files;  ///< Asks the App to open files.
};

/// A window that records the frames that it gets.
class FakeWindow final : public detail::NativeWindow {
public:
    /// Stores the state and the size.
    FakeWindow(FakeState& state, Size size, f32 scale) : state_(state), size_(size), scale_(scale) {}
    /// Marks the window as destroyed.
    ~FakeWindow() override { state_.destroyed = true; }
    /// Answers a file dialog from another thread, as a portal does, or reports that there is no dialog.
    void show_file_dialog(const FileDialogOptions& options, std::function<void(FileDialogResult)> done) override {
        (void)options;
        ++state_.dialog_calls;
        if (!state_.native_dialog) {
            done({FileDialogStatus::unavailable, {}, {}});
            return;
        }
        std::thread([done = std::move(done), status = *state_.native_dialog] {
            done({status, {std::filesystem::path("/music/a.flac")}, {}});
        }).join();
    }
    /// Gives the size.
    [[nodiscard]] Size size() const override { return size_; }
    /// Gives the scale.
    [[nodiscard]] f32 scale() const override { return scale_; }
    /// Records the title.
    void set_title(const std::string& title) override { state_.title = title; }
    /// Records the mode of the frame.
    void set_frame_mode(Mode mode) override { state_.frame_mode = mode; }
    /// Records the mode.
    void set_mode(WindowMode mode) override { state_.mode = mode; }
    /// Records the frame size and the first pixel.
    void present(const u32* pixels, int width, int height) override {
        ++state_.presents;
        state_.last_width = width;
        state_.last_height = height;
        state_.first_pixel = pixels[0];
    }
    /// Records the text input state.
    void set_text_input(bool active, Rect caret) override {
        ++state_.text_input_calls;
        state_.text_active = active;
        state_.caret = caret;
    }
    /// Counts the resets.
    void reset_composition() override { ++state_.resets; }
    /// Records the tree updates for the screen reader.
    void update_access(const AccessUpdate& update) override { state_.access_updates.push_back(update); }

private:
    FakeState& state_;
    Size size_;
    f32 scale_;
};

/// A window system that makes fake windows and records the wait calls.
class FakePlatform final : public detail::Platform {
public:
    /// Stores the state of the next window and the scale.
    FakePlatform(FakeState& state, f32 scale) : state_(state), scale_(scale) {
        state_.report_system_mode = [this] { report_system_mode(); };
        state_.open_files = [this](std::vector<std::filesystem::path> files) { report_open_files(std::move(files)); };
    }
    /// Gives "fake".
    [[nodiscard]] const char* name() const noexcept override { return "fake"; }
    /// Makes a fake window.
    Result<std::unique_ptr<detail::NativeWindow>> create_window(const WindowOptions& options,
                                                                detail::WindowEvents& events) override {
        state_.events = &events;
        state_.title = options.title;
        state_.channel = events.access_channel();
        return std::unique_ptr<detail::NativeWindow>(std::make_unique<FakeWindow>(state_, options.size, scale_));
    }
    /// Gives the mode of the state.
    [[nodiscard]] std::optional<Mode> system_mode() override { return state_.system_mode; }
    /// Records the timeout and returns at once.
    void wait(f64 timeout) override { timeouts.push_back(timeout); }
    /// Counts the wake calls.
    void wake() override { ++wakes; }
    /// Tells that the fake has a clipboard.
    [[nodiscard]] bool has_clipboard() const noexcept override { return true; }
    /// Gives the text of the fake clipboard.
    [[nodiscard]] std::string clipboard_text() override { return clipboard; }
    /// Stores the text in the fake clipboard.
    void set_clipboard_text(const std::string& text) override { clipboard = text; }

    std::string clipboard;
    std::vector<f64> timeouts;
    std::atomic<int> wakes{0};

private:
    FakeState& state_;
    f32 scale_;
};

}  // namespace dc::ui
