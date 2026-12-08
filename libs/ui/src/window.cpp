// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/ui/window.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <mutex>
#include <utility>

#include "platform/platform.hpp"

namespace dc::ui {

namespace {

/// The time between two frames when a window animates, in seconds.
constexpr double frame_interval = 1.0 / 60.0;
/// Two clicks closer in time than this, in seconds, make a double click.
constexpr double double_click_time = 0.5;
/// Two clicks closer than this, in logical pixels, make a double click.
constexpr float double_click_distance = 4.0f;

/// Gives the time from a steady clock in seconds.
double clock_seconds() noexcept {
    const auto t = std::chrono::steady_clock::now().time_since_epoch();
    return std::chrono::duration<double>(t).count();
}

}  // namespace

/// Sends the events of the native window to the Window.
struct Window::Events final : detail::WindowEvents {
    /// Makes a receiver for a window.
    explicit Events(Window& w) : window(w) {}
    /// Sends a pointer event to the window.
    void on_pointer(const PointerEvent& event) override { window.handle_pointer(event); }
    /// Sends a key event to the window.
    void on_key(const KeyEvent& event) override { window.handle_key(event); }
    /// Sends a new size and scale to the window.
    void on_resize(Size size, float scale) override { window.handle_resize(size, scale); }
    /// Shows the last frame again, or paints a new one.
    void on_expose() override { window.render(true); }
    /// Asks the close function, then closes the window.
    void on_close_request() override {
        if (!window.on_close_ || window.on_close_()) {
            window.close();
        }
    }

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

/// Frees the native window before the event receiver.
Window::~Window() {
    native_.reset();
}

/// Changes the title of the native window.
void Window::set_title(const std::string& title) {
    if (native_) {
        native_->set_title(title);
    }
}

/// Gives a copy of the last frame, or an empty image before the first frame.
Image Window::snapshot() const {
    return surface_ ? surface_->to_image() : Image{};
}

/// Paints the root into the surface and shows it. With force, shows the last frame again when nothing changed.
void Window::render(bool force) {
    if (!native_ || closed_ || size_.width < 1 || size_.height < 1) {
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
    }
    native_->present(surface_->pixels().data(), surface_->width(), surface_->height());
    ++frames_;
}

/// Runs the frame function and the widget animations. Returns true when the window needs more frames.
bool Window::step(double now) {
    if (on_frame_) {
        on_frame_(now);
    }
    animating_ = root_.tick(now);
    return animating_ || continuous_;
}

/// Counts the clicks of a double click, then sends the event to the root.
void Window::handle_pointer(PointerEvent event) {
    if (event.type == PointerType::down) {
        const double t = app_.now();
        const float dx = event.position.x - last_click_position_.x;
        const float dy = event.position.y - last_click_position_.y;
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

/// Stores a new size and scale and paints the window again at once.
void Window::handle_resize(Size size, float scale) {
    if (!(size == size_) || scale != scale_) {
        size_ = size;
        scale_ = scale;
        dirty_ = true;
    }
    render(true);
}

/// Makes an App with a platform layer.
App::App(std::unique_ptr<detail::Platform> platform)
    : platform_(std::move(platform)), shared_(std::make_shared<Shared>()), start_(clock_seconds()) {
    shared_->platform = platform_.get();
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
double App::now() const noexcept {
    return clock_seconds() - start_;
}

/// Opens a window, does the first layout and paints the first frame.
Result<Window*> App::open_window(const WindowOptions& options, Theme theme) {
    auto window = std::unique_ptr<Window>(new Window(*this, theme));
    auto native = platform_->create_window(options, *window->events_);
    if (!native.ok()) {
        return native.error();
    }
    window->native_ = std::move(native).value();
    window->size_ = window->native_->size();
    window->scale_ = window->native_->scale();
    window->dirty_ = true;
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
bool App::run_once(double max_wait) {
    run_posted();
    const double start = now();
    double timeout = max_wait;
    for (const auto& w : windows_) {
        if (w->closed_) {
            continue;
        }
        if (w->dirty_ || w->root_.needs_repaint()) {
            timeout = 0;
            break;
        }
        if (w->animating_ || w->continuous_) {
            const double until_frame = std::max(0.0, last_frame_ + frame_interval - start);
            timeout = timeout < 0 ? until_frame : std::min(timeout, until_frame);
        }
    }
    if (!windows_.empty()) {
        platform_->wait(timeout);
    }
    run_posted();

    const double t = now();
    last_frame_ = t;
    for (const auto& w : windows_) {
        if (!w->closed_) {
            w->step(t);
            w->render(false);
        }
    }
    std::erase_if(windows_, [](const std::unique_ptr<Window>& w) { return w->closed_; });
    return !quit_ && !windows_.empty();
}

}  // namespace dc::ui
