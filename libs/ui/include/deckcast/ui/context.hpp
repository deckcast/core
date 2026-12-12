// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The shared state that widgets see: the theme, the font, the frame clock and the repaint flags.

#include <functional>
#include <limits>
#include <memory>
#include <string>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/font.hpp>
#include <deckcast/ui/theme.hpp>

namespace dc::ui {

/// The functions that read and write the clipboard of the system. A Window sets them.
struct ClipboardHandlers {
    std::function<std::string()> read;              ///< Gives the text on the clipboard, or an empty string.
    std::function<void(const std::string&)> write;  ///< Puts text on the clipboard.
};

class Root;
struct FileDialogOptions;
struct FileDialogResult;

/// The function that shows the file dialog of the system. A Window sets it. It calls the done function once, on the
/// main thread, also with FileDialogStatus::unavailable when the system has no dialog.
using NativeFileDialog =
    std::function<void(const FileDialogOptions& options, std::function<void(FileDialogResult)> done)>;

/// The state that Root gives to every widget call.
class Context {
public:
    /// Makes a context with a theme and a font.
    Context(Theme theme, std::shared_ptr<Font> font);

    /// Gives the theme.
    [[nodiscard]] const Theme& theme() const noexcept { return theme_; }

    /// Changes the theme, and asks for a new layout and a repaint.
    void set_theme(const Theme& theme) noexcept;

    /// Gives the font.
    [[nodiscard]] Font& font() noexcept { return *font_; }

    /// Asks for a repaint of the window.
    void invalidate() noexcept { repaint_ = true; }

    /// Asks for a new layout and a repaint, for example after a text or size change.
    void invalidate_layout() noexcept {
        relayout_ = true;
        repaint_ = true;
    }

    /// Tells if a repaint is needed.
    [[nodiscard]] bool needs_repaint() const noexcept { return repaint_; }

    /// Tells if a new layout is needed.
    [[nodiscard]] bool needs_layout() const noexcept { return relayout_; }

    /// Gives the time of the current frame in seconds, from Root::tick.
    [[nodiscard]] f64 now() const noexcept { return now_; }

    /// Asks for a tick at a time in seconds, on the clock of now(), also when nothing changes before then. A
    /// blinking caret uses it. Root::tick clears the requests before it runs the widgets.
    void request_tick_at(f64 seconds) noexcept {
        if (seconds < tick_at_) {
            tick_at_ = seconds;
        }
    }

    /// Gives the earliest time from request_tick_at since the last tick, or infinity.
    [[nodiscard]] f64 requested_tick() const noexcept { return tick_at_; }

    /// Sets the clipboard functions. With no functions, the clipboard is a string inside the process.
    void set_clipboard(ClipboardHandlers handlers) { clipboard_ = std::move(handlers); }

    /// Gives the text on the clipboard.
    [[nodiscard]] std::string clipboard_text() const { return clipboard_.read ? clipboard_.read() : local_clipboard_; }

    /// Puts text on the clipboard.
    void set_clipboard_text(const std::string& text) {
        if (clipboard_.write) {
            clipboard_.write(text);
        } else {
            local_clipboard_ = text;
        }
    }

    /// Sets the function that shows the file dialog of the system. With no function, show_file_dialog uses the
    /// dc_ui dialog.
    void set_native_file_dialog(NativeFileDialog fn) { native_file_dialog_ = std::move(fn); }

    /// Gives the function that shows the file dialog of the system, or an empty function.
    [[nodiscard]] const NativeFileDialog& native_file_dialog() const noexcept { return native_file_dialog_; }

    /// Gives the Root that owns this context. Widgets use it to open popups.
    [[nodiscard]] Root& root() const noexcept { return *root_; }

private:
    friend class Root;
    Root* root_{nullptr};
    Theme theme_;
    std::shared_ptr<Font> font_;
    ClipboardHandlers clipboard_;
    NativeFileDialog native_file_dialog_;
    std::string local_clipboard_;
    f64 now_{0};
    f64 tick_at_{std::numeric_limits<f64>::infinity()};
    bool repaint_{true};
    bool relayout_{true};
};

}  // namespace dc::ui
