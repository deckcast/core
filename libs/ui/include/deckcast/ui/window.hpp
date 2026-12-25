// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Native windows and the event loop.
/// An App connects to the window system of the platform: Win32, Cocoa or X11. Each Window owns a Root, sends it the
/// pointer and key events, and paints it when it needs a repaint. A window renders with the GPU through OpenGL 3.3
/// when the system has it, and with the CPU when it does not.

#include <deckcast/base/result.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/access.hpp>
#include <deckcast/ui/event.hpp>
#include <deckcast/ui/file_dialog.hpp>
#include <deckcast/ui/image.hpp>
#include <deckcast/ui/root.hpp>
#include <deckcast/ui/surface.hpp>

namespace dc::ui {

namespace detail {
class Platform;
class NativeWindow;
class GlContext;
class GlSurface;
class AccessChannel;
}  // namespace detail

class App;

/// The renderer of a window.
enum class Renderer {
    automatic,  ///< The GPU when the system has a hardware OpenGL 3.3 driver, else the CPU. DC_UI_RENDERER=cpu or gpu
                ///< overrides it.
    cpu,        ///< The CPU renderer. The frame is copied to the window.
    gpu,        ///< The GPU renderer through OpenGL 3.3, also with a software driver. Opening the window fails without
                ///< GL 3.3.
};

/// Gives the name of a renderer, for example "gpu".
[[nodiscard]] const char* to_string(Renderer renderer) noexcept;

/// How a window uses the display.
enum class WindowMode {
    normal,       ///< A window with a frame.
    full_screen,  ///< The window covers its display. The user can still go to other programs.
    locked,       ///< As full_screen, and the window stays in front and takes the system keys, as far as the system
                  ///< permits. docs/kiosk.md tells what each system permits.
};

/// The settings for a new window.
struct WindowOptions {
    std::string title{"DeckCast"};           ///< The title, in UTF-8.
    Size size{960, 640};                     ///< The size of the content area, in logical pixels.
    Size min_size{320, 240};                 ///< The smallest size of the content area, in logical pixels.
    bool resizable{true};                    ///< True when the user can change the size.
    Renderer renderer{Renderer::automatic};  ///< The renderer to use.
};

/// A native window that shows a widget tree.
/// The App owns each window. Call close to remove a window.
class Window {
public:
    /// Frees the native window.
    ~Window();
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    /// Gives the widget tree of the window.
    [[nodiscard]] Root& root() noexcept { return root_; }

    /// Gives the size of the content area, in logical pixels.
    [[nodiscard]] Size size() const noexcept { return size_; }

    /// Gives the number of physical pixels for each logical pixel, for example 2 on a Retina display. It includes the
    /// zoom.
    [[nodiscard]] f32 scale() const noexcept { return scale_; }

    /// Gives the zoom of the content: 1 for the normal size.
    [[nodiscard]] f32 zoom() const noexcept { return zoom_; }

    /// Makes all content larger or smaller, for example 1.25 for a user who wants larger text. The native window keeps
    /// its size, so that size() gets smaller when the zoom gets larger. The value is limited to 0.5 to 3.
    void set_zoom(f32 zoom);

    /// Changes the theme of the content, and makes the frame of the window dark or light with it.
    void set_theme(const Theme& theme);

    /// Changes the title.
    void set_title(const std::string& title);

    /// Changes how the window uses its display. A window system can do this later, or not at all.
    void set_mode(WindowMode mode);

    /// Gives the mode of the last set_mode.
    [[nodiscard]] WindowMode mode() const noexcept { return mode_; }

    /// Shows a file dialog for this window: the dialog of the system when options.native is true and the system has
    /// one, else the dc_ui dialog. The done function runs on the main thread. It does not run when the window
    /// closes first.
    void show_file_dialog(FileDialogOptions options, FileDialogDone done);

    /// Removes the window at the end of the current loop step. Do not use the window after this call.
    void close() noexcept { closed_ = true; }

    /// Tells if close was called.
    [[nodiscard]] bool closed() const noexcept { return closed_; }

    /// Sets the function that the window calls when the user asks to close it. When the function returns false, the
    /// window stays open. With no function, the window closes.
    void set_on_close(std::function<bool()> handler) { on_close_ = std::move(handler); }

    /// Sets the function that gets the key events that no widget used, for example application shortcuts.
    void set_on_key(std::function<void(const KeyEvent&)> handler) { on_key_ = std::move(handler); }

    /// Sets the function that the window calls at the start of each frame, with the frame time in seconds.
    void set_on_frame(std::function<void(f64)> handler) { on_frame_ = std::move(handler); }

    /// Keeps the window painting at the frame rate, also when no event comes. Use it for live meters.
    void set_continuous(bool on) noexcept { continuous_ = on; }

    /// Gives the number of frames that the window showed.
    [[nodiscard]] u64 frames() const noexcept { return frames_; }

    /// Gives the renderer that the window uses: cpu or gpu.
    [[nodiscard]] Renderer renderer() const noexcept { return renderer_; }

    /// Gives a copy of the current frame, in physical pixels. With the GPU renderer, it paints the frame again and
    /// reads it back from the GPU.
    [[nodiscard]] Image snapshot();

private:
    friend class App;
    struct Events;
    /// Makes a window. App::open_window calls it.
    Window(App& app, Theme theme);
    /// Paints the root and shows the frame when it needs a repaint, or always when force is true.
    void render(bool force);
    /// Runs the frame function and the widget animations. Returns true when the window needs more frames.
    bool step(f64 now);
    /// Sends a pointer event to the root, and counts the clicks of a double click.
    void handle_pointer(PointerEvent event);
    /// Sends a key event to the root, then to the key function when the root did not use it.
    void handle_key(const KeyEvent& event);
    /// Sends composed text to the root.
    void handle_composition(const CompositionEvent& event);
    /// Gives the text input state of the root to the native window when it changed.
    void sync_text_input();
    /// Does the requests of assistive technology, such as a click from a screen reader.
    void serve_access();
    /// Sends the changes of the accessibility tree to the adapter of the system, while a screen reader reads the
    /// window.
    void sync_access();
    /// Stores a new size and scale of the native window and paints the window again.
    void handle_resize(Size size, f32 scale);
    /// Computes the size and the scale of the content from the native window and the zoom.
    void update_size();
    /// Makes the GL context and surface. Returns an error when the GPU renderer is not available, or when the driver
    /// renders with the CPU and allow_software is false.
    Result<void> start_gpu(bool allow_software);
    /// Paints the root with the GPU renderer, and shows the frame when present is true.
    void render_gpu(bool present);

    App& app_;
    Root root_;
    std::unique_ptr<Events> events_;
    std::unique_ptr<detail::NativeWindow> native_;
    std::unique_ptr<SoftwareSurface> surface_;
    std::unique_ptr<detail::GlContext> gl_context_;
    std::unique_ptr<detail::GlSurface> gl_surface_;
    std::shared_ptr<detail::AccessChannel> access_;
    AccessTracker access_tracker_;
    AccessId access_focus_{0};
    Renderer renderer_{Renderer::cpu};
    WindowMode mode_{WindowMode::normal};
    std::function<bool()> on_close_;
    std::function<void(const KeyEvent&)> on_key_;
    std::function<void(f64)> on_frame_;
    Size native_size_{};
    f32 native_scale_{1};
    f32 zoom_{1};
    Size size_{};   ///< The size of the native window divided by the zoom.
    f32 scale_{1};  ///< The scale of the native window multiplied by the zoom.
    u64 frames_{0};
    f64 last_click_time_{-1};
    f64 next_tick_{std::numeric_limits<f64>::infinity()};
    Point last_click_position_{};
    PointerButton last_click_button_{PointerButton::none};
    TextInputState text_input_{};
    int clicks_{0};
    bool animating_{false};
    bool continuous_{false};
    bool dirty_{true};
    bool closed_{false};
    bool access_dirty_{true};
    std::shared_ptr<int> alive_{std::make_shared<int>(0)};
};

/// The connection to the window system and the event loop. Make one App on the main thread.
class App {
public:
    /// Connects to the window system of the platform. Fails with ErrorCode::unsupported when there is no window
    /// system, for example on a server with no display.
    [[nodiscard]] static Result<std::unique_ptr<App>> create();

    /// Makes an App that uses a platform layer that the caller supplies. The tests use it with a fake platform.
    [[nodiscard]] static std::unique_ptr<App> create(std::unique_ptr<detail::Platform> platform);

    /// Closes all windows and disconnects.
    ~App();
    App(const App&) = delete;
    App& operator=(const App&) = delete;

    /// Gives the name of the window system, for example "x11".
    [[nodiscard]] std::string_view backend() const noexcept;

    /// Opens a window with a theme and shows it.
    [[nodiscard]] Result<Window*> open_window(const WindowOptions& options, Theme theme);

    /// Gives the open windows.
    [[nodiscard]] std::vector<Window*> windows() const;

    /// Runs the event loop until all windows close or quit is called. Returns 0.
    int run();

    /// Runs one step of the event loop: waits for events up to max_wait seconds, sends them to the windows, runs the
    /// animations and paints. Returns false when no window is open or quit was called.
    bool run_once(f64 max_wait);

    /// Stops run after the current step.
    void quit() noexcept { quit_ = true; }

    /// Runs a function on the main thread in the next loop step. Any thread can call it.
    void post(std::function<void()> task);

    /// Gives the mode that the user chose in the settings of the system: the app mode of Windows, the appearance of
    /// macOS, or the color scheme of the desktop portal on Linux. Gives no value when the system does not tell it.
    [[nodiscard]] std::optional<Mode> system_mode();

    /// Sets the function that runs on the main thread after the user changed the mode of the system.
    void set_on_system_mode(std::function<void(Mode)> handler) { on_system_mode_ = std::move(handler); }

    /// Sets the function that gets the files that the system asks the running program to open: on macOS, a double click
    /// in the Finder or a drop on the Dock icon. Files that came before are in the first call. It runs on the main
    /// thread. The other systems start the program with the files on the command line.
    void set_on_open_files(std::function<void(const std::vector<std::filesystem::path>&)> handler);

    /// Gives the time of the current frame in seconds, from a steady clock.
    [[nodiscard]] f64 now() const noexcept;

private:
    friend class Window;
    /// Makes an App with a platform layer.
    explicit App(std::unique_ptr<detail::Platform> platform);
    /// Runs the posted functions.
    void run_posted();
    /// Reads the mode of the system again, and calls the function when it changed.
    void update_system_mode();

    struct Shared;
    std::unique_ptr<detail::Platform> platform_;
    std::shared_ptr<Shared> shared_;
    std::vector<std::unique_ptr<Window>> windows_;
    std::optional<Mode> system_mode_;  ///< The last value of the platform.
    std::function<void(Mode)> on_system_mode_;
    f64 start_{0};
    f64 last_frame_{0};
    bool quit_{false};
};

}  // namespace dc::ui
