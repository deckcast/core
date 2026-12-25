// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/ui/window.hpp>

#include <deckcast/base/types.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <mutex>
#include <string>
#include <utility>

#include "gl_surface.hpp"
#include "platform/platform.hpp"

namespace dc::ui {

namespace {

/// The time between two frames when a window animates, in seconds.
constexpr f64 frame_interval = 1.0 / 60.0;
/// Two clicks closer in time than this, in seconds, make a double click.
constexpr f64 double_click_time = 0.5;
/// Two clicks closer than this, in logical pixels, make a double click.
constexpr f32 double_click_distance = 4.0f;

/// Gives the time from a steady clock in seconds.
f64 clock_seconds() noexcept {
    const auto t = std::chrono::steady_clock::now().time_since_epoch();
    return std::chrono::duration<f64>(t).count();
}

/// The limits of the zoom.
constexpr f32 min_zoom = 0.5f;
constexpr f32 max_zoom = 3.0f;

/// Multiplies a position and a size.
Rect scaled(const Rect& r, f32 factor) noexcept {
    return {r.x * factor, r.y * factor, r.width * factor, r.height * factor};
}

/// Gives the number of physical pixels for a logical length, as SoftwareSurface computes it.
int physical(f32 logical, f32 scale) noexcept {
    return std::max(1, static_cast<int>(std::lround(logical * scale)));
}

/// Gives the value of the DC_UI_RENDERER environment variable, or an empty string.
std::string renderer_variable() {
#if defined(_MSC_VER)
    char* buffer = nullptr;
    usize size = 0;
    if (_dupenv_s(&buffer, &size, "DC_UI_RENDERER") != 0 || buffer == nullptr) {
        return {};
    }
    std::string value(buffer);
    std::free(buffer);
    return value;
#else
    const char* value = std::getenv("DC_UI_RENDERER");  // NOLINT(concurrency-mt-unsafe): read on the main thread.
    return value != nullptr ? std::string(value) : std::string();
#endif
}

/// Gives the renderer to try: the option, or the DC_UI_RENDERER variable when the option is automatic.
Renderer wanted_renderer(Renderer option) {
    if (option != Renderer::automatic) {
        return option;
    }
    const std::string v = renderer_variable();
    if (v == "cpu") {
        return Renderer::cpu;
    }
    if (v == "gpu") {
        return Renderer::gpu;
    }
    return Renderer::automatic;
}

}  // namespace

/// Gives the name of a renderer.
const char* to_string(Renderer renderer) noexcept {
    switch (renderer) {
        case Renderer::automatic: return "automatic";
        case Renderer::cpu: return "cpu";
        case Renderer::gpu: return "gpu";
    }
    return "unknown";
}

/// Sends the events of the native window to the Window.
struct Window::Events final : detail::WindowEvents {
    /// Makes a receiver for a window.
    explicit Events(Window& w) : window(w) {}
    /// Sends a pointer event to the window.
    void on_pointer(const PointerEvent& event) override { window.handle_pointer(event); }
    /// Sends a key event to the window.
    void on_key(const KeyEvent& event) override { window.handle_key(event); }
    /// Sends composed text to the window.
    void on_composition(const CompositionEvent& event) override { window.handle_composition(event); }
    /// Sends a drag of files to the root.
    bool on_file_drop(const FileDropEvent& event) override {
        FileDropEvent zoomed = event;
        zoomed.position = {event.position.x / window.zoom_, event.position.y / window.zoom_};
        return window.root_.dispatch(zoomed);
    }
    /// Sends a new size and scale to the window.
    void on_resize(Size size, f32 scale) override { window.handle_resize(size, scale); }
    /// Shows the last frame again, or paints a new one.
    void on_expose() override { window.render(true); }
    /// Asks the close function, then closes the window.
    void on_close_request() override {
        if (!window.on_close_ || window.on_close_()) {
            window.close();
        }
    }
    /// Gives the accessibility channel of the window.
    [[nodiscard]] std::shared_ptr<detail::AccessChannel> access_channel() override { return window.access_; }

    Window& window;
};

/// The state that other threads use: the posted functions and the platform to wake.
struct App::Shared {
    std::mutex mutex;
    std::vector<std::function<void()>> tasks;
    detail::Platform* platform{nullptr};
};

/// Makes a window. App::open_window calls it.
Window::Window(App& app, Theme theme) : app_(app), root_(theme), events_(std::make_unique<Events>(*this)) {}

/// Frees the GL surface and context, then the native window, before the event receiver.
Window::~Window() {
    gl_surface_.reset();
    gl_context_.reset();
    native_.reset();
}

/// Shows a file dialog for this window.
void Window::show_file_dialog(FileDialogOptions options, FileDialogDone done) {
    dc::ui::show_file_dialog(root_.context(), std::move(options), std::move(done));
}

/// Keeps the frame of the native window in the mode of the content.
void Window::set_theme(const Theme& theme) {
    root_.context().set_theme(theme);
    root_.context().invalidate();
    if (native_) {
        native_->set_frame_mode(theme.mode);
    }
}

/// Changes the title of the native window.
void Window::set_title(const std::string& title) {
    if (native_) {
        native_->set_title(title);
    }
    if (access_) {
        access_->set_title(title);
    }
}

/// Does nothing when the window has the mode already.
void Window::set_mode(WindowMode mode) {
    if (mode != mode_ && native_) {
        mode_ = mode;
        native_->set_mode(mode);
    }
}

/// Gives a copy of the current frame. The GPU renderer paints the frame again into the back buffer and reads it.
Image Window::snapshot() {
    if (gl_surface_) {
        if (size_.width < 1 || size_.height < 1) {
            return {};
        }
        render_gpu(false);
        return gl_surface_->read_pixels();
    }
    return surface_ ? surface_->to_image() : Image{};
}

/// Makes the GL context of the native window and a GL surface for it. With allow_software false, fails for a driver
/// that renders with the CPU, because the CPU renderer of dc_ui is faster.
Result<void> Window::start_gpu(bool allow_software) {
    auto context = native_->create_gl_context();
    if (!context.ok()) {
        return context.error();
    }
    auto surface = detail::GlSurface::create(*context.value(), physical(size_.width, scale_),
                                             physical(size_.height, scale_), scale_);
    if (!surface.ok()) {
        return surface.error();
    }
    if (!allow_software && detail::GlSurface::is_software(surface.value()->device())) {
        return fail(ErrorCode::unsupported, "The OpenGL driver renders with the CPU: " + surface.value()->device());
    }
    gl_context_ = std::move(context).value();
    gl_surface_ = std::move(surface).value();
    renderer_ = Renderer::gpu;
    return {};
}

/// Paints the root into the back buffer with the GPU, and swaps the buffers when present is true.
void Window::render_gpu(bool present) {
    gl_surface_->resize(physical(size_.width, scale_), physical(size_.height, scale_), scale_);
    if (!(root_.size() == size_)) {
        root_.layout(size_);
    }
    root_.paint(gl_surface_->begin());
    gl_surface_->end(present);
}

/// Paints the root and shows it. With force, shows the frame also when nothing changed.
void Window::render(bool force) {
    if (!native_ || closed_ || size_.width < 1 || size_.height < 1) {
        return;
    }
    if (gl_surface_) {
        // After a swap, the back buffer has no defined content, so the GPU renderer always paints the whole frame.
        if (dirty_ || root_.needs_repaint() || force) {
            render_gpu(true);
            dirty_ = false;
            access_dirty_ = true;
            ++frames_;
        }
        sync_text_input();
        return;
    }
    const bool changed = dirty_ || root_.needs_repaint() || !surface_;
    if (!changed && !force) {
        return;
    }
    if (changed) {
        if (!surface_ || !(surface_->logical_size() == size_) || surface_->scale() != scale_) {
            surface_ = std::make_unique<SoftwareSurface>(size_, scale_);
        }
        if (!(root_.size() == size_)) {
            root_.layout(size_);
        }
        root_.paint(surface_->begin());
        surface_->end();
        dirty_ = false;
        access_dirty_ = true;
    }
    native_->present(surface_->pixels().data(), surface_->width(), surface_->height());
    ++frames_;
    sync_text_input();
}

/// Runs the frame function and the widget animations. Returns true when the window needs more frames.
bool Window::step(f64 now) {
    if (on_frame_) {
        on_frame_(now);
    }
    animating_ = root_.tick(now);
    next_tick_ = root_.context().requested_tick();
    return animating_ || continuous_;
}

/// Counts the clicks of a double click, then sends the event to the root.
void Window::handle_pointer(PointerEvent event) {
    event.position = {event.position.x / zoom_, event.position.y / zoom_};
    if (event.type == PointerType::down) {
        const f64 t = app_.now();
        const f32 dx = event.position.x - last_click_position_.x;
        const f32 dy = event.position.y - last_click_position_.y;
        const bool near = std::abs(dx) <= double_click_distance && std::abs(dy) <= double_click_distance;
        if (event.button == last_click_button_ && near && t - last_click_time_ <= double_click_time) {
            ++clicks_;
        } else {
            clicks_ = 1;
        }
        last_click_time_ = t;
        last_click_position_ = event.position;
        last_click_button_ = event.button;
        event.clicks = clicks_;
    } else if (event.type == PointerType::up) {
        event.clicks = std::max(clicks_, 1);
    }
    root_.dispatch(event);
}

/// Sends a key event to the root, then to the key function when no widget used it.
void Window::handle_key(const KeyEvent& event) {
    if (!root_.dispatch(event) && on_key_) {
        on_key_(event);
    }
}

/// Sends composed text to the root.
void Window::handle_composition(const CompositionEvent& event) {
    root_.dispatch(event);
}

/// Tells the native window when text input starts or stops, when the caret moves, and when a widget asks to drop
/// the composition.
void Window::sync_text_input() {
    const TextInputState s = root_.text_input();
    if (s == text_input_) {
        return;
    }
    if (s.owner != text_input_.owner || s.resets != text_input_.resets) {
        native_->reset_composition();
    }
    if (s.active != text_input_.active || !(s.caret == text_input_.caret)) {
        native_->set_text_input(s.active, scaled(s.caret, zoom_));
    }
    text_input_ = s;
}

/// Does the requests of assistive technology on the UI thread.
void Window::serve_access() {
    if (!access_) {
        return;
    }
    for (const AccessRequest& r : access_->take_requests()) {
        (void)root_.perform(r);
    }
}

/// Sends the changes of the accessibility tree after a frame, while a screen reader reads the window.
void Window::sync_access() {
    if (!access_ || !access_->active() || closed_) {
        return;
    }
    const bool full = access_->take_full();
    if (full) {
        access_tracker_.reset();
    } else if (!access_dirty_) {
        return;
    }
    access_dirty_ = false;
    AccessUpdate update = access_tracker_.update(root_);
    if (!full && update.nodes.empty() && update.focus == access_focus_) {
        return;
    }
    access_focus_ = update.focus;
    if (zoom_ != 1.0f) {
        for (AccessNode& node : update.nodes) {
            node.bounds = scaled(node.bounds, zoom_);
        }
    }
    native_->update_access(update);
}

/// Stores a new size and scale and paints the window again at once.
void Window::handle_resize(Size size, f32 scale) {
    if (!(size == native_size_) || scale != native_scale_) {
        native_size_ = size;
        native_scale_ = scale;
        update_size();
    }
    render(true);
}

/// Divides the size, so that the content still fills the native window.
void Window::update_size() {
    size_ = {native_size_.width / zoom_, native_size_.height / zoom_};
    scale_ = native_scale_ * zoom_;
    dirty_ = true;
}

/// Sends the full accessibility tree again, because the bounds of all nodes change.
void Window::set_zoom(f32 zoom) {
    zoom = std::clamp(zoom, min_zoom, max_zoom);
    if (zoom == zoom_) {
        return;
    }
    zoom_ = zoom;
    access_tracker_.reset();
    update_size();
}

/// Makes an App with a platform layer.
App::App(std::unique_ptr<detail::Platform> platform)
    : platform_(std::move(platform)), shared_(std::make_shared<Shared>()), start_(clock_seconds()) {
    shared_->platform = platform_.get();
    platform_->set_on_system_mode([this] { post([this] { update_system_mode(); }); });
}

/// Connects to the window system of the platform.
Result<std::unique_ptr<App>> App::create() {
    auto platform = detail::make_platform();
    if (!platform.ok()) {
        return platform.error();
    }
    return create(std::move(platform).value());
}

/// Makes an App that uses a platform layer that the caller supplies.
std::unique_ptr<App> App::create(std::unique_ptr<detail::Platform> platform) {
    return std::unique_ptr<App>(new App(std::move(platform)));
}

/// Closes the windows before the platform, and stops the wake calls from other threads.
App::~App() {
    windows_.clear();
    {
        std::lock_guard lock(shared_->mutex);
        shared_->platform = nullptr;
        shared_->tasks.clear();
    }
    platform_.reset();
}

/// Gives the name of the window system.
std::string_view App::backend() const noexcept {
    return platform_->name();
}

/// Gives the time since the App started, in seconds.
f64 App::now() const noexcept {
    return clock_seconds() - start_;
}

/// Opens a window, does the first layout and paints the first frame.
Result<Window*> App::open_window(const WindowOptions& options, Theme theme) {
    auto window = std::unique_ptr<Window>(new Window(*this, theme));
    // The adapter of the system can wake the event loop from its own thread, so the wake goes through the shared
    // state, which knows when the platform is gone.
    window->access_ = std::make_shared<detail::AccessChannel>([weak = std::weak_ptr<Shared>(shared_)] {
        if (const auto shared = weak.lock()) {
            std::lock_guard lock(shared->mutex);
            if (shared->platform != nullptr) {
                shared->platform->wake();
            }
        }
    });
    window->access_->set_title(options.title);
    auto native = platform_->create_window(options, *window->events_);
    if (!native.ok()) {
        return native.error();
    }
    window->native_ = std::move(native).value();
    window->native_->set_frame_mode(theme.mode);
    window->native_size_ = window->native_->size();
    window->native_scale_ = window->native_->scale();
    window->update_size();
    if (platform_->has_clipboard()) {
        // The platform outlives every window, because the App closes the windows first.
        detail::Platform* platform = platform_.get();
        window->root_.context().set_clipboard(
            {[platform] { return platform->clipboard_text(); },
             [platform](const std::string& text) { platform->set_clipboard_text(text); }});
    }
    {
        // The dialog of the system opens in a posted task, outside of event handling, because a modal dialog runs
        // its own event loop. Its result comes back to the main thread as a posted task too. Neither task runs after
        // the window is closed.
        Window* w = window.get();
        /// Runs a task on the main thread in the next loop step, while the window exists.
        auto post = [w, alive = std::weak_ptr<int>(window->alive_),
                     weak = std::weak_ptr<Shared>(shared_)](std::function<void()> task) {
            if (const auto shared = weak.lock()) {
                std::lock_guard lock(shared->mutex);
                shared->tasks.push_back([w, alive, task = std::move(task)] {
                    // The window can be gone, or closed and not freed yet.
                    if (alive.lock() && !w->closed_) {
                        task();
                    }
                });
                if (shared->platform != nullptr) {
                    shared->platform->wake();
                }
            }
        };
        window->root_.context().set_native_file_dialog(
            [w, post](const FileDialogOptions& dialog, std::function<void(FileDialogResult)> done) {
                post([w, post, dialog, done = std::move(done)] {
                    w->native_->show_file_dialog(dialog, [post, done](FileDialogResult result) {
                        post([done, result = std::move(result)] { done(result); });
                    });
                });
            });
    }
    const Renderer wanted = wanted_renderer(options.renderer);
    if (wanted != Renderer::cpu) {
        auto gpu = window->start_gpu(wanted == Renderer::gpu);
        if (!gpu.ok() && wanted == Renderer::gpu) {
            return gpu.error();
        }
    }
    Window* ref = window.get();
    windows_.push_back(std::move(window));
    return ref;
}

/// Gives the open windows.
std::vector<Window*> App::windows() const {
    std::vector<Window*> list;
    list.reserve(windows_.size());
    for (const auto& w : windows_) {
        if (!w->closed_) {
            list.push_back(w.get());
        }
    }
    return list;
}

/// Runs the event loop until all windows close or quit is called.
int App::run() {
    while (run_once(-1.0)) {
    }
    return 0;
}

/// Goes through post, so that the function runs in a loop step and not inside an event of the window system.
void App::set_on_open_files(std::function<void(const std::vector<std::filesystem::path>&)> handler) {
    platform_->set_on_open_files([this, handler = std::move(handler)](std::vector<std::filesystem::path> files) {
        post([handler, files = std::move(files)] { handler(files); });
    });
}

/// Keeps the value, so that update_system_mode can find a change.
std::optional<Mode> App::system_mode() {
    system_mode_ = platform_->system_mode();
    return system_mode_;
}

/// A system can report other changes too, so the function runs only for a new mode.
void App::update_system_mode() {
    const auto before = system_mode_;
    if (const auto mode = system_mode(); mode && mode != before && on_system_mode_) {
        on_system_mode_(*mode);
    }
}

/// Adds a function to the queue and wakes the event loop.
void App::post(std::function<void()> task) {
    std::lock_guard lock(shared_->mutex);
    shared_->tasks.push_back(std::move(task));
    if (shared_->platform != nullptr) {
        shared_->platform->wake();
    }
}

/// Runs the functions that other threads posted.
void App::run_posted() {
    std::vector<std::function<void()>> tasks;
    {
        std::lock_guard lock(shared_->mutex);
        tasks.swap(shared_->tasks);
    }
    for (auto& task : tasks) {
        task();
    }
}

/// Waits for events, then runs the frame of each window and paints the windows that changed.
bool App::run_once(f64 max_wait) {
    run_posted();
    const f64 start = now();
    f64 timeout = max_wait;
    for (const auto& w : windows_) {
        if (w->closed_) {
            continue;
        }
        if (w->dirty_ || w->root_.needs_repaint()) {
            timeout = 0;
            break;
        }
        if (w->animating_ || w->continuous_) {
            const f64 until_frame = std::max(0.0, last_frame_ + frame_interval - start);
            timeout = timeout < 0 ? until_frame : std::min(timeout, until_frame);
        }
        if (std::isfinite(w->next_tick_)) {
            const f64 until_tick = std::max(0.0, w->next_tick_ - start);
            timeout = timeout < 0 ? until_tick : std::min(timeout, until_tick);
        }
    }
    if (!windows_.empty()) {
        platform_->wait(timeout);
    }
    run_posted();

    const f64 t = now();
    last_frame_ = t;
    for (const auto& w : windows_) {
        if (!w->closed_) {
            w->serve_access();
            w->step(t);
            w->render(false);
            w->sync_access();
        }
    }
    std::erase_if(windows_, [](const std::unique_ptr<Window>& w) { return w->closed_; });
    return !quit_ && !windows_.empty();
}

}  // namespace dc::ui
