// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The interface between dc_ui and a window system. Each backend (Win32, Cocoa, X11) implements it.
/// This header is not public. The tests use it to make a fake platform.

#include <deckcast/base/result.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/event.hpp>
#include <deckcast/ui/file_dialog.hpp>
#include <deckcast/ui/window.hpp>

#include "access_channel.hpp"

namespace dc::ui::detail {

/// The events that a native window sends to dc_ui. The backend calls these functions on the main thread.
class WindowEvents {
public:
    /// Frees the receiver.
    virtual ~WindowEvents() = default;
    /// Receives a pointer event. Positions are in logical pixels.
    virtual void on_pointer(const PointerEvent& event) = 0;
    /// Receives a key event.
    virtual void on_key(const KeyEvent& event) = 0;
    /// Receives text that the input method composes. Empty text ends the composition.
    virtual void on_composition(const CompositionEvent& event) = 0;
    /// Sends a drag of files from another program. Returns true when a widget at the position takes files, so that
    /// the window can tell the other program if a drop is possible. The default takes no files.
    virtual bool on_file_drop(const FileDropEvent& event) {
        (void)event;
        return false;
    }
    /// Receives a new size of the content area in logical pixels, or a new scale. dc_ui paints at once, because some
    /// window systems run their own loop while the user changes the size.
    virtual void on_resize(Size size, f32 scale) = 0;
    /// Receives a request from the window system to show the window content again.
    virtual void on_expose() = 0;
    /// Receives a request from the user to close the window.
    virtual void on_close_request() = 0;
    /// Gives the accessibility channel of the window, or null. The backend makes the screen reader adapter of the
    /// system with it while it makes the window, before it shows the window: the Windows adapter must subclass the
    /// window before the window is shown.
    [[nodiscard]] virtual std::shared_ptr<AccessChannel> access_channel() { return nullptr; }
};

/// An OpenGL 3.3 core context that draws into a native window.
class GlContext {
public:
    /// Destroys the context.
    virtual ~GlContext() = default;
    /// Makes the context current on this thread. Returns false when that fails.
    virtual bool make_current() = 0;
    /// Shows the back buffer.
    virtual void swap_buffers() = 0;
    /// Gives the address of a GL function, or nullptr.
    [[nodiscard]] virtual void* proc_address(const char* name) = 0;
    /// Gives the surface handle for tvg::GlCanvas::target: the HDC on Windows, nullptr on other systems.
    [[nodiscard]] virtual void* tvg_surface() const { return nullptr; }
    /// Gives the context handle for tvg::GlCanvas::target.
    [[nodiscard]] virtual void* tvg_context() const = 0;
};

/// A window of the window system.
class NativeWindow {
public:
    /// Destroys the window.
    virtual ~NativeWindow() = default;
    /// Gives the size of the content area in logical pixels.
    [[nodiscard]] virtual Size size() const = 0;
    /// Gives the number of physical pixels for each logical pixel.
    [[nodiscard]] virtual f32 scale() const = 0;
    /// Changes the title.
    virtual void set_title(const std::string& title) = 0;
    /// Makes the frame of the window, such as the title bar, dark or light. The default does nothing: some window
    /// systems have no such choice.
    virtual void set_frame_mode(Mode mode) { (void)mode; }
    /// Makes the window cover its display, or gives it its old place and size again. The default does nothing.
    virtual void set_mode(WindowMode mode) { (void)mode; }
    /// Shows a frame. The pixels are 0xAARRGGBB values, row by row from the top, width × height physical pixels.
    virtual void present(const u32* pixels, int width, int height) = 0;
    /// Turns the input method on or off. dc_ui calls it when the focus moves to or from a widget that takes text,
    /// and when the caret moves. The caret is in logical pixels from the top-left of the content area. The input
    /// method shows its candidate window next to it. The default does nothing.
    virtual void set_text_input(bool active, Rect caret) {
        (void)active;
        (void)caret;
    }
    /// Drops the text that the input method composes, without a commit. The default does nothing.
    virtual void reset_composition() {}
    /// Sends a full tree or the changes of the tree to the adapter. The window calls it only while the channel is
    /// active. The default does nothing.
    virtual void update_access(const AccessUpdate& update) { (void)update; }
    /// Shows the file dialog of the system for this window. The window calls it on the main thread, outside of event
    /// handling. The backend calls done once, from any thread, also with FileDialogStatus::unavailable when it has no
    /// dialog. The default has no dialog.
    virtual void show_file_dialog(const FileDialogOptions& options, std::function<void(FileDialogResult)> done) {
        (void)options;
        done({FileDialogStatus::unavailable, {}, {}});
    }
    /// Makes an OpenGL 3.3 core context for the window. Fails with ErrorCode::unsupported when the backend or the
    /// driver has no such context. After a failure, present must still work.
    [[nodiscard]] virtual Result<std::unique_ptr<GlContext>> create_gl_context() {
        return fail(ErrorCode::unsupported, "This window backend has no OpenGL context.");
    }
};

/// A connection to a window system.
class Platform {
public:
    /// Disconnects.
    virtual ~Platform() = default;
    /// Gives the name of the window system, for example "x11".
    [[nodiscard]] virtual const char* name() const noexcept = 0;
    /// Makes a window and shows it. The window sends its events to events, which must stay valid while the
    /// window exists.
    [[nodiscard]] virtual Result<std::unique_ptr<NativeWindow>> create_window(const WindowOptions& options,
                                                                              WindowEvents& events) = 0;
    /// Waits for events up to timeout seconds and sends them to the windows. A negative timeout waits with no limit.
    /// Returns early when wake is called.
    virtual void wait(f64 timeout) = 0;
    /// Makes wait return. Any thread can call it.
    virtual void wake() = 0;
    /// Tells if the backend connects to the clipboard of the system. When it does not, the clipboard of dc_ui is a
    /// string inside the process.
    [[nodiscard]] virtual bool has_clipboard() const noexcept { return false; }
    /// Gives the UTF-8 text on the clipboard of the system, or an empty string when it has no text.
    [[nodiscard]] virtual std::string clipboard_text() { return {}; }
    /// Puts UTF-8 text on the clipboard of the system.
    virtual void set_clipboard_text(const std::string& text) { (void)text; }
    /// Gives the mode that the user chose in the settings of the system, or no value when the system does not tell it.
    /// After the first call, the backend reports each change with report_system_mode.
    [[nodiscard]] virtual std::optional<Mode> system_mode() { return std::nullopt; }
    /// Sets the function that report_system_mode calls. Set it before the first call of system_mode.
    void set_on_system_mode(std::function<void()> handler) { on_system_mode_ = std::move(handler); }
    /// Reports that system_mode can give a new value. Any thread can call it, also when the value did not change.
    void report_system_mode() const {
        if (on_system_mode_) {
            on_system_mode_();
        }
    }

    /// Sets the function that gets the files that the system asks the running program to open. It gets the files that
    /// came before at once. Call it on the main thread.
    void set_on_open_files(std::function<void(std::vector<std::filesystem::path>)> handler) {
        on_open_files_ = std::move(handler);
        if (on_open_files_ && !waiting_files_.empty()) {
            on_open_files_(std::exchange(waiting_files_, {}));
        }
    }
    /// Reports files that the system asks the program to open. They wait until the program can take them. The backend
    /// calls it on the main thread.
    void report_open_files(std::vector<std::filesystem::path> files) {
        if (on_open_files_) {
            on_open_files_(std::move(files));
        } else {
            waiting_files_.insert(waiting_files_.end(), files.begin(), files.end());
        }
    }

private:
    std::function<void()> on_system_mode_;
    std::function<void(std::vector<std::filesystem::path>)> on_open_files_;
    std::vector<std::filesystem::path> waiting_files_;  ///< The files that came before the handler.
};

/// Connects to the window system of this build: Win32 on Windows, Cocoa on macOS, and Wayland or X11 on other
/// systems. On those systems, Wayland comes first when WAYLAND_DISPLAY is set. DC_UI_PLATFORM=x11 or
/// DC_UI_PLATFORM=wayland selects one.
[[nodiscard]] Result<std::unique_ptr<Platform>> make_platform();

/// Connects to the X server. Only builds with the X11 backend have it.
[[nodiscard]] Result<std::unique_ptr<Platform>> make_x11_platform();

/// Connects to the Wayland compositor. Only builds with the Wayland backend have it.
[[nodiscard]] Result<std::unique_ptr<Platform>> make_wayland_platform();

/// Gives the app id of the program on Linux and the BSDs: the file name of the program, for example "deckcast-air".
/// dc_add_app_icon gives the .desktop file and the hicolor icon the same name, so the desktop finds the icon of the
/// window. Gives "deckcast" when the name is not known. Only the Wayland and X11 builds have it.
[[nodiscard]] std::string program_app_id();

}  // namespace dc::ui::detail
