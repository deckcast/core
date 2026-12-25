// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The Wayland backend. It uses xdg-shell for the windows, wl_shm buffers to show the frames of the CPU renderer,
// xkbcommon for the keyboard, wl_data_device for the clipboard, text-input-v3 for input methods, and xdg-decoration
// to ask the compositor for a title bar.

#if defined(DC_UI_HAS_ACCESSKIT)
#include <deckcast/base/types.hpp>

#include "accesskit_bridge.hpp"
#endif
#include "code_point_entry.hpp"
#include "platform.hpp"
#include "portal.hpp"
#include "xkb_keyboard.hpp"

#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <poll.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>
#include <wayland-cursor.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "keyboard-shortcuts-inhibit-unstable-v1-client-protocol.h"
#include "text-input-unstable-v3-client-protocol.h"
#include "xdg-decoration-unstable-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"

namespace dc::ui::detail {

namespace {

/// The MIME types of UTF-8 text, best first.
constexpr std::array<const char*, 3> text_types = {"text/plain;charset=utf-8", "UTF8_STRING", "text/plain"};

/// The longest time that a paste waits for the program that owns the selection, in milliseconds.
constexpr int paste_timeout_ms = 500;

/// Gives the time of a monotonic clock in seconds.
f64 now_seconds() {
    using namespace std::chrono;
    return duration<f64>(steady_clock::now().time_since_epoch()).count();
}

/// Makes an anonymous shared memory file of a size, or gives -1.
int shared_memory(usize size) {
    const int fd = memfd_create("dc-ui", MFD_CLOEXEC);
    if (fd < 0) {
        return -1;
    }
    if (ftruncate(fd, static_cast<off_t>(size)) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

class WaylandPlatform;

/// A wl_shm buffer for one frame.
struct ShmBuffer {
    wl_buffer* buffer{nullptr};
    void* data{nullptr};
    usize size{0};
    int width{0};
    int height{0};
    bool busy{false};
};

/// Marks a buffer as free when the compositor no longer reads it.
void buffer_release(void* data, wl_buffer*) {
    static_cast<ShmBuffer*>(data)->busy = false;
}

/// The events of a buffer.
constexpr wl_buffer_listener buffer_listener{.release = buffer_release};

/// A window of the compositor: a wl_surface with the xdg_toplevel role.
class WaylandWindow final : public NativeWindow {
public:
    /// Makes the surface and its roles, sets the title and the size limits, and waits for the first configure.
    WaylandWindow(WaylandPlatform& platform, WindowEvents& events, const WindowOptions& options);

    /// Destroys the buffers, the roles and the surface.
    ~WaylandWindow() override;

    WaylandWindow(const WaylandWindow&) = delete;
    WaylandWindow& operator=(const WaylandWindow&) = delete;

    /// Gives the size of the content area in logical pixels.
    [[nodiscard]] Size size() const override { return size_; }

    /// Gives the buffer scale.
    [[nodiscard]] f32 scale() const override { return static_cast<f32>(scale_); }

    /// Sets the title of the toplevel.
    void set_title(const std::string& title) override;

    /// Asks the compositor for a full-screen window. A program cannot stay in front on Wayland, but a
    /// locked window asks the compositor to send it the hot keys of the desktop.
    void set_mode(WindowMode mode) override;

    /// Copies the frame into a free shared memory buffer and commits it.
    void present(const u32* pixels, int width, int height) override;

    /// Turns the input method on or off for this window and gives it the caret.
    void set_text_input(bool active, Rect caret) override;

    /// Drops the composed text of the input method.
    void reset_composition() override;

    /// Starts the AT-SPI adapter of AccessKit for the window. Wayland does not tell the position of a window, so
    /// the adapter gets no window bounds.
    void start_access(std::shared_ptr<AccessChannel> channel) {
#if defined(DC_UI_HAS_ACCESSKIT)
        if (channel) {
            access_ = std::make_unique<AccessKitAdapter>(nullptr, std::move(channel));
        }
#else
        (void)channel;
#endif
    }
    /// Shows the FileChooser portal. Without the xdg-foreign protocol the dialog has no parent window.
    void show_file_dialog(const FileDialogOptions& options, std::function<void(FileDialogResult)> done) override {
        portal_.show(options, {}, std::move(done));
    }
    /// Sends the tree or its changes to AT-SPI.
    void update_access(const AccessUpdate& update) override {
#if defined(DC_UI_HAS_ACCESSKIT)
        if (access_) {
            access_->update(update, static_cast<f32>(scale_));
        }
#else
        (void)update;
#endif
    }
    /// Tells the accessibility adapter that the window got or lost the keyboard focus.
    void set_access_focus(bool focused) {
#if defined(DC_UI_HAS_ACCESSKIT)
        if (access_) {
            access_->set_focused(focused);
        }
#else
        (void)focused;
#endif
    }

    /// Tells if the compositor sent the first configure.
    [[nodiscard]] bool configured() const noexcept { return configured_; }

    /// Gives the surface.
    [[nodiscard]] wl_surface* surface() const noexcept { return surface_; }

    /// Gives the receiver of the events.
    [[nodiscard]] WindowEvents& events() noexcept { return events_; }

    /// Tells if a widget that takes text has the focus.
    [[nodiscard]] bool text_active() const noexcept { return text_active_; }

    /// Gives the caret of that widget in surface coordinates.
    [[nodiscard]] const Rect& caret() const noexcept { return caret_; }

    /// Updates the scale from the outputs that the surface is on.
    void update_scale();

private:
    /// Stores the size of a toplevel configure. Zero means that the client picks the size.
    static void toplevel_configure(void* data, xdg_toplevel* toplevel, s32 width, s32 height, wl_array* states);
    /// Asks dc_ui if the window can close.
    static void toplevel_close(void* data, xdg_toplevel* toplevel);
    /// Ignores the bounds hint of the compositor.
    static void toplevel_bounds(void* data, xdg_toplevel* toplevel, s32 width, s32 height);
    /// Ignores the list of window manager features.
    static void toplevel_capabilities(void* data, xdg_toplevel* toplevel, wl_array* capabilities);
    /// Acknowledges a configure and applies the new size.
    static void surface_configure(void* data, xdg_surface* surface, u32 serial);
    /// Records an output that the surface is now on.
    static void surface_enter(void* data, wl_surface* surface, wl_output* output);
    /// Forgets an output that the surface left.
    static void surface_leave(void* data, wl_surface* surface, wl_output* output);
    /// Ignores the preferred scale of the compositor; the output scales give it.
    static void surface_preferred_scale(void* data, wl_surface* surface, s32 factor);
    /// Ignores the preferred transform of the compositor.
    static void surface_preferred_transform(void* data, wl_surface* surface, u32 transform);
    /// Gives a free buffer of a size, and makes one when all are busy.
    ShmBuffer* free_buffer(int width, int height);
    /// Destroys a buffer and unmaps its memory.
    static void destroy(ShmBuffer& b);

    WaylandPlatform& platform_;
#if defined(DC_UI_HAS_ACCESSKIT)
    std::unique_ptr<AccessKitAdapter> access_;
#endif
    PortalFileDialogs portal_;
    WindowEvents& events_;
    wl_surface* surface_{nullptr};
    xdg_surface* xdg_surface_{nullptr};
    xdg_toplevel* toplevel_{nullptr};
    zxdg_toplevel_decoration_v1* decoration_{nullptr};
    zwp_keyboard_shortcuts_inhibitor_v1* inhibitor_{nullptr};  ///< Exists while the mode is locked.
    std::vector<std::unique_ptr<ShmBuffer>> buffers_;
    std::vector<wl_output*> outputs_;
    Size size_;
    Size pending_{};
    Size normal_size_{};  ///< The size to use after full screen, or zero.
    WindowMode mode_{WindowMode::normal};
    Rect caret_{};
    int scale_{1};
    bool configured_{false};
    bool text_active_{false};
};

/// The connection to the compositor.
class WaylandPlatform final : public Platform {
public:
    /// Connects to the compositor of WAYLAND_DISPLAY and binds the globals.
    static Result<std::unique_ptr<Platform>> open();

    /// Destroys the input objects, the globals and the connection.
    ~WaylandPlatform() override;

    WaylandPlatform(const WaylandPlatform&) = delete;
    WaylandPlatform& operator=(const WaylandPlatform&) = delete;

    /// Asks the Settings portal of the desktop.
    [[nodiscard]] std::optional<Mode> system_mode() override { return portal_mode_.mode(); }

    /// Gives "wayland".
    [[nodiscard]] const char* name() const noexcept override { return "wayland"; }

    /// Makes a window and waits until the compositor configures it.
    Result<std::unique_ptr<NativeWindow>> create_window(const WindowOptions& options, WindowEvents& events) override;

    /// Waits for compositor events, a wake or the next key repeat, and handles them.
    void wait(f64 timeout) override;

    /// Writes a byte to the wake pipe.
    void wake() override;

    /// Gives true: the clipboard is the selection of the compositor.
    [[nodiscard]] bool has_clipboard() const noexcept override { return true; }

    /// Gives the text of the selection.
    [[nodiscard]] std::string clipboard_text() override;

    /// Reads the data of an offer in a type through a pipe, and waits up to paste_timeout_ms for it.
    [[nodiscard]] std::string read_offer(wl_data_offer* offer, const char* type);

    /// Tells the compositor if the window takes the dragged files at the last position.
    void answer_drag();

    /// Destroys the offer of the drag and forgets the drag.
    void end_drag();

    /// Offers text as the selection.
    void set_clipboard_text(const std::string& text) override;

    /// Sends the requests in the queue to the compositor.
    void flush() { wl_display_flush(display_); }

    /// Sends a request to the compositor and waits for the answers to all requests.
    void roundtrip() { wl_display_roundtrip(display_); }

    /// Gives the compositor global.
    [[nodiscard]] wl_compositor* compositor() const noexcept { return compositor_; }
    /// Gives the shared memory global.
    [[nodiscard]] wl_shm* shm() const noexcept { return shm_; }
    /// Gives the xdg-shell global.
    [[nodiscard]] xdg_wm_base* wm_base() const noexcept { return wm_base_; }
    /// Gives the decoration manager, or nullptr when the compositor has none.
    [[nodiscard]] zxdg_decoration_manager_v1* decorations() const noexcept { return decorations_; }
    /// Gives the manager that stops the hot keys of the desktop, or nullptr when the compositor has none.
    [[nodiscard]] zwp_keyboard_shortcuts_inhibit_manager_v1* inhibit_manager() const noexcept {
        return inhibit_manager_;
    }
    /// Gives the seat, or nullptr when the compositor has none.
    [[nodiscard]] wl_seat* seat() const noexcept { return seat_; }

    /// Gives the scale of an output, or 1.
    [[nodiscard]] int output_scale(wl_output* output) const noexcept;

    /// Sets the text input state for a window. It takes effect while the window has the keyboard focus.
    void update_text_input(WaylandWindow* window);

    /// Drops the composed text of the input method for a window.
    void reset_text_input(WaylandWindow* window);

    /// Forgets a window that is being destroyed.
    void forget(WaylandWindow* window);

private:
    /// An output and its scale.
    struct Output {
        wl_output* output{nullptr};
        u32 name{0};
        int scale{1};
    };

    /// Stores the connection and the wake pipe.
    WaylandPlatform(wl_display* display, std::array<int, 2> pipe) : display_(display), pipe_(pipe) {}

    /// Gives the window of a surface, or nullptr.
    [[nodiscard]] WaylandWindow* window_of(wl_surface* surface) const noexcept;
    /// Sets the cursor image for a pointer enter.
    void set_cursor(u32 serial);
    /// Sends a pointer event to the window under the pointer.
    void send_pointer(PointerType type, PointerButton button = PointerButton::none, Point wheel = {});
    /// Sends the events of a key press or release.
    void send_key(u32 key, bool down);
    /// Sends a key event to the focused window, through the Ctrl+Shift+U code point entry while a widget takes
    /// text.
    void deliver(const KeyEvent& k);
    /// Sends the repeats of the held key that are due.
    void run_key_repeat();
    /// Sends the composed and the final text of the input method after its done event.
    void apply_text_input();

    // The callbacks of the protocol objects. Each one handles one event.
    /// Binds a global that dc_ui uses.
    static void registry_global(void* data, wl_registry* registry, u32 name, const char* interface, u32 version);
    /// Forgets an output that went away.
    static void registry_remove(void* data, wl_registry* registry, u32 name);
    /// Answers the ping of the compositor.
    static void wm_base_ping(void* data, xdg_wm_base* base, u32 serial);
    /// Makes or destroys the pointer and the keyboard when the seat changes.
    static void seat_capabilities(void* data, wl_seat* seat, u32 capabilities);
    /// Ignores the name of the seat.
    static void seat_name(void* data, wl_seat* seat, const char* name);
    /// Stores the scale of an output.
    static void output_scale_event(void* data, wl_output* output, s32 factor);
    /// Ignores the position and the model of an output.
    static void output_geometry(void* data, wl_output* output, s32 x, s32 y, s32 width_mm, s32 height_mm, s32 subpixel,
                                const char* make, const char* model, s32 transform);
    /// Ignores the modes of an output.
    static void output_mode(void* data, wl_output* output, u32 flags, s32 width, s32 height, s32 refresh);
    /// Updates the scale of the windows after the output sent all its properties.
    static void output_done(void* data, wl_output* output);
    /// Ignores the name of an output.
    static void output_name(void* data, wl_output* output, const char* name);
    /// Ignores the description of an output.
    static void output_description(void* data, wl_output* output, const char* description);
    /// Stores the window under the pointer and sets the cursor.
    static void pointer_enter(void* data, wl_pointer* pointer, u32 serial, wl_surface* surface, wl_fixed_t x,
                              wl_fixed_t y);
    /// Sends a leave event.
    static void pointer_leave(void* data, wl_pointer* pointer, u32 serial, wl_surface* surface);
    /// Sends a move event.
    static void pointer_motion(void* data, wl_pointer* pointer, u32 time, wl_fixed_t x, wl_fixed_t y);
    /// Sends a button event.
    static void pointer_button(void* data, wl_pointer* pointer, u32 serial, u32 time, u32 button, u32 state);
    /// Sends a wheel event. Ten units of the axis are one line.
    static void pointer_axis(void* data, wl_pointer* pointer, u32 time, u32 axis, wl_fixed_t value);
    /// Ignores the end of a pointer frame: dc_ui handles each event at once.
    static void pointer_frame(void* data, wl_pointer* pointer);
    /// Ignores the source of the axis events.
    static void pointer_axis_source(void* data, wl_pointer* pointer, u32 source);
    /// Ignores the end of a scroll.
    static void pointer_axis_stop(void* data, wl_pointer* pointer, u32 time, u32 axis);
    /// Ignores the steps of a wheel; the axis values give the distance.
    static void pointer_axis_discrete(void* data, wl_pointer* pointer, u32 axis, s32 discrete);
    /// Loads the key map that the compositor sends in a file.
    static void keyboard_keymap(void* data, wl_keyboard* keyboard, u32 format, s32 fd, u32 size);
    /// Stores the window that has the keyboard focus.
    static void keyboard_enter(void* data, wl_keyboard* keyboard, u32 serial, wl_surface* surface, wl_array* keys);
    /// Forgets the keyboard focus and stops the key repeat.
    static void keyboard_leave(void* data, wl_keyboard* keyboard, u32 serial, wl_surface* surface);
    /// Sends a key event.
    static void keyboard_key(void* data, wl_keyboard* keyboard, u32 serial, u32 time, u32 key, u32 state);
    /// Stores the modifier state.
    static void keyboard_modifiers(void* data, wl_keyboard* keyboard, u32 serial, u32 depressed, u32 latched,
                                   u32 locked, u32 group);
    /// Stores the key repeat rate and delay.
    static void keyboard_repeat_info(void* data, wl_keyboard* keyboard, s32 rate, s32 delay);
    /// Records a MIME type of a new data offer.
    static void offer_type(void* data, wl_data_offer* offer, const char* mime_type);
    /// Ignores the drag-and-drop actions of an offer.
    static void offer_source_actions(void* data, wl_data_offer* offer, u32 actions);
    /// Ignores the chosen drag-and-drop action of an offer.
    static void offer_action(void* data, wl_data_offer* offer, u32 action);
    /// Listens to a new data offer.
    static void device_data_offer(void* data, wl_data_device* device, wl_data_offer* offer);
    /// Ignores drag-and-drop: dc_ui does not take drops yet.
    static void device_enter(void* data, wl_data_device* device, u32 serial, wl_surface* surface, wl_fixed_t x,
                             wl_fixed_t y, wl_data_offer* offer);
    /// Destroys the offer of a drag that left.
    static void device_leave(void* data, wl_data_device* device);
    /// Ignores the moves of a drag.
    static void device_motion(void* data, wl_data_device* device, u32 time, wl_fixed_t x, wl_fixed_t y);
    /// Ignores a drop.
    static void device_drop(void* data, wl_data_device* device);
    /// Stores the offer of the new selection.
    static void device_selection(void* data, wl_data_device* device, wl_data_offer* offer);
    /// Ignores the target that accepts the drag of a source.
    static void source_target(void* data, wl_data_source* source, const char* mime_type);
    /// Writes the selection text to a program that pastes it.
    static void source_send(void* data, wl_data_source* source, const char* mime_type, s32 fd);
    /// Destroys the source after another program took the selection.
    static void source_cancelled(void* data, wl_data_source* source);
    /// Ignores the drop of a drag.
    static void source_dnd_drop_performed(void* data, wl_data_source* source);
    /// Ignores the end of a drag.
    static void source_dnd_finished(void* data, wl_data_source* source);
    /// Ignores the action of a drag.
    static void source_action(void* data, wl_data_source* source, u32 action);
    /// Stores the surface that the input method works with.
    static void text_enter(void* data, zwp_text_input_v3* input, wl_surface* surface);
    /// Forgets the surface of the input method.
    static void text_leave(void* data, zwp_text_input_v3* input, wl_surface* surface);
    /// Stores the composed text until the done event.
    static void text_preedit(void* data, zwp_text_input_v3* input, const char* text, s32 cursor_begin, s32 cursor_end);
    /// Stores the final text until the done event.
    static void text_commit(void* data, zwp_text_input_v3* input, const char* text);
    /// Ignores a request to delete text around the caret: dc_ui does not give that text to the input method.
    static void text_delete_surrounding(void* data, zwp_text_input_v3* input, u32 before, u32 after);
    /// Applies the stored composed and final text.
    static void text_done(void* data, zwp_text_input_v3* input, u32 serial);

    wl_display* display_;
    std::array<int, 2> pipe_;
    wl_registry* registry_{nullptr};
    wl_compositor* compositor_{nullptr};
    wl_shm* shm_{nullptr};
    xdg_wm_base* wm_base_{nullptr};
    wl_seat* seat_{nullptr};
    wl_pointer* pointer_{nullptr};
    wl_keyboard* keyboard_{nullptr};
    wl_data_device_manager* data_manager_{nullptr};
    wl_data_device* data_device_{nullptr};
    zxdg_decoration_manager_v1* decorations_{nullptr};
    zwp_keyboard_shortcuts_inhibit_manager_v1* inhibit_manager_{nullptr};
    zwp_text_input_manager_v3* text_manager_{nullptr};
    zwp_text_input_v3* text_input_{nullptr};
    wl_cursor_theme* cursor_theme_{nullptr};
    int cursor_scale_{0};
    wl_surface* cursor_surface_{nullptr};
    std::vector<Output> outputs_;
    std::vector<WaylandWindow*> windows_;
    XkbKeyboard xkb_;
    WaylandWindow* pointer_focus_{nullptr};
    WaylandWindow* keyboard_focus_{nullptr};
    WaylandWindow* text_focus_{nullptr};
    Point pointer_position_{};
    u32 input_serial_{0};
    // Key repeat: the held key, the time of its next repeat, and the rate and delay from the compositor.
    u32 repeat_key_{0};
    f64 repeat_next_{std::numeric_limits<f64>::infinity()};
    s32 repeat_rate_{25};
    s32 repeat_delay_{600};
    // Clipboard: the offer of the current selection, if it has text, and the source of our own selection.
    wl_data_offer* selection_{nullptr};
    std::vector<std::pair<wl_data_offer*, std::string>> offer_types_;
    // Drags of files: the offers with text/uri-list, and the offer, window and state of the current drag.
    std::vector<wl_data_offer*> uri_offers_;
    wl_data_offer* drag_offer_{nullptr};
    WaylandWindow* drag_window_{nullptr};
    u32 drag_serial_{0};
    Point drag_position_{};
    bool drag_accept_{false};
    wl_data_source* source_{nullptr};
    std::string clip_text_;
    // Input method: the state between the events and the done event.
    std::string pending_preedit_;
    usize pending_cursor_{0};
    std::string pending_commit_;
    bool text_enabled_{false};
    CodePointEntry code_point_;

    friend class WaylandWindow;
    PortalSystemMode portal_mode_{[this] { report_system_mode(); }};  ///< The last member: its thread stops first.
};

// ---------------------------------------------------------------------------------------------------------------
// WaylandWindow

/// Makes the surface, the xdg roles and the decoration, and waits for the first configure.
WaylandWindow::WaylandWindow(WaylandPlatform& platform, WindowEvents& events, const WindowOptions& options)
    : platform_(platform), events_(events), size_(options.size) {
    static constexpr wl_surface_listener surface_listener{
        .enter = surface_enter,
        .leave = surface_leave,
        .preferred_buffer_scale = surface_preferred_scale,
        .preferred_buffer_transform = surface_preferred_transform,
    };
    static constexpr xdg_surface_listener xdg_listener{.configure = surface_configure};
    static constexpr xdg_toplevel_listener top_listener{
        .configure = toplevel_configure,
        .close = toplevel_close,
        .configure_bounds = toplevel_bounds,
        .wm_capabilities = toplevel_capabilities,
    };
    surface_ = wl_compositor_create_surface(platform.compositor());
    wl_surface_add_listener(surface_, &surface_listener, this);
    xdg_surface_ = xdg_wm_base_get_xdg_surface(platform.wm_base(), surface_);
    xdg_surface_add_listener(xdg_surface_, &xdg_listener, this);
    toplevel_ = xdg_surface_get_toplevel(xdg_surface_);
    xdg_toplevel_add_listener(toplevel_, &top_listener, this);
    // The app id is the name of the .desktop file, which tells the compositor the icon of the window.
    const std::string app_id = program_app_id();
    xdg_toplevel_set_app_id(toplevel_, app_id.c_str());
    xdg_toplevel_set_title(toplevel_, options.title.c_str());
    xdg_toplevel_set_min_size(toplevel_, static_cast<s32>(options.min_size.width),
                              static_cast<s32>(options.min_size.height));
    if (!options.resizable) {
        xdg_toplevel_set_min_size(toplevel_, static_cast<s32>(size_.width), static_cast<s32>(size_.height));
        xdg_toplevel_set_max_size(toplevel_, static_cast<s32>(size_.width), static_cast<s32>(size_.height));
    }
    if (platform.decorations() != nullptr) {
        // Ask for a title bar from the compositor. A compositor without the protocol shows no title bar.
        decoration_ = zxdg_decoration_manager_v1_get_toplevel_decoration(platform.decorations(), toplevel_);
        zxdg_toplevel_decoration_v1_set_mode(decoration_, ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
    }
    // The first commit has no buffer. The compositor answers with a configure, which the window must acknowledge
    // before it attaches a buffer.
    wl_surface_commit(surface_);
    for (int i = 0; i < 100 && !configured_; ++i) {
        platform.roundtrip();
    }
}

/// Destroys everything in the reverse order of creation.
WaylandWindow::~WaylandWindow() {
#if defined(DC_UI_HAS_ACCESSKIT)
    access_.reset();
#endif
    platform_.forget(this);
    for (auto& b : buffers_) {
        destroy(*b);
    }
    if (inhibitor_ != nullptr) {
        zwp_keyboard_shortcuts_inhibitor_v1_destroy(inhibitor_);
    }
    if (decoration_ != nullptr) {
        zxdg_toplevel_decoration_v1_destroy(decoration_);
    }
    xdg_toplevel_destroy(toplevel_);
    xdg_surface_destroy(xdg_surface_);
    wl_surface_destroy(surface_);
    platform_.roundtrip();
}

/// Sets the title.
void WaylandWindow::set_title(const std::string& title) {
    xdg_toplevel_set_title(toplevel_, title.c_str());
}

/// Keeps the size, because the compositor can ask the program to choose the size after full screen.
void WaylandWindow::set_mode(WindowMode mode) {
    const bool was_normal = mode_ == WindowMode::normal;
    mode_ = mode;
    if (mode != WindowMode::normal && was_normal) {
        normal_size_ = size_;
        xdg_toplevel_set_fullscreen(toplevel_, nullptr);
    } else if (mode == WindowMode::normal && !was_normal) {
        xdg_toplevel_unset_fullscreen(toplevel_);
    }
    if (mode == WindowMode::locked && inhibitor_ == nullptr && platform_.inhibit_manager() != nullptr &&
        platform_.seat() != nullptr) {
        inhibitor_ = zwp_keyboard_shortcuts_inhibit_manager_v1_inhibit_shortcuts(platform_.inhibit_manager(), surface_,
                                                                                 platform_.seat());
    } else if (mode != WindowMode::locked && inhibitor_ != nullptr) {
        zwp_keyboard_shortcuts_inhibitor_v1_destroy(inhibitor_);
        inhibitor_ = nullptr;
    }
}

/// Destroys the wl_buffer and unmaps the memory.
void WaylandWindow::destroy(ShmBuffer& b) {
    if (b.buffer != nullptr) {
        wl_buffer_destroy(b.buffer);
    }
    if (b.data != nullptr) {
        munmap(b.data, b.size);
    }
    b = ShmBuffer{};
}

/// Gives a free buffer of the size. Free buffers of another size are destroyed.
ShmBuffer* WaylandWindow::free_buffer(int width, int height) {
    for (auto& b : buffers_) {
        if (!b->busy && b->buffer != nullptr && (b->width != width || b->height != height)) {
            destroy(*b);
        }
    }
    for (auto& b : buffers_) {
        if (!b->busy && b->buffer != nullptr) {
            return b.get();
        }
    }
    /// Tells if a slot has no buffer.
    const auto empty = [](const auto& b) { return b->buffer == nullptr; };
    auto it = std::find_if(buffers_.begin(), buffers_.end(), empty);
    if (it == buffers_.end()) {
        buffers_.push_back(std::make_unique<ShmBuffer>());
        it = buffers_.end() - 1;
    }
    ShmBuffer& b = **it;
    const auto stride = static_cast<usize>(width) * 4;
    const usize size = stride * static_cast<usize>(height);
    const int fd = shared_memory(size);
    if (fd < 0) {
        return nullptr;
    }
    void* data = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (data == MAP_FAILED) {
        close(fd);
        return nullptr;
    }
    wl_shm_pool* pool = wl_shm_create_pool(platform_.shm(), fd, static_cast<s32>(size));
    b.buffer = wl_shm_pool_create_buffer(pool, 0, width, height, static_cast<s32>(stride), WL_SHM_FORMAT_XRGB8888);
    wl_shm_pool_destroy(pool);
    close(fd);
    wl_buffer_add_listener(b.buffer, &buffer_listener, &b);
    b.data = data;
    b.size = size;
    b.width = width;
    b.height = height;
    return &b;
}

/// Copies the frame into a buffer and commits it. XRGB8888 has the same memory order as 0xAARRGGBB values.
void WaylandWindow::present(const u32* pixels, int width, int height) {
    if (!configured_ || width < 1 || height < 1) {
        return;
    }
    ShmBuffer* b = free_buffer(width, height);
    if (b == nullptr) {
        return;
    }
    std::memcpy(b->data, pixels, b->size);
    b->busy = true;
    wl_surface_set_buffer_scale(surface_, scale_);
    wl_surface_attach(surface_, b->buffer, 0, 0);
    wl_surface_damage_buffer(surface_, 0, 0, width, height);
    wl_surface_commit(surface_);
    platform_.flush();
}

/// Stores the text input state and gives it to the platform.
void WaylandWindow::set_text_input(bool active, Rect caret) {
    text_active_ = active;
    caret_ = caret;
    platform_.update_text_input(this);
}

/// Asks the platform to drop the composed text.
void WaylandWindow::reset_composition() {
    platform_.reset_text_input(this);
}

/// Uses the largest scale of the outputs that the surface is on, and tells dc_ui when it changes.
void WaylandWindow::update_scale() {
    int scale = 1;
    for (wl_output* o : outputs_) {
        scale = std::max(scale, platform_.output_scale(o));
    }
    if (scale != scale_) {
        scale_ = scale;
        if (configured_) {
            events_.on_resize(size_, static_cast<f32>(scale_));
        }
    }
}

/// Stores the size that the compositor asks for.
void WaylandWindow::toplevel_configure(void* data, xdg_toplevel*, s32 width, s32 height, wl_array*) {
    auto* w = static_cast<WaylandWindow*>(data);
    w->pending_ = Size{static_cast<f32>(width), static_cast<f32>(height)};
}

/// Sends the close request.
void WaylandWindow::toplevel_close(void* data, xdg_toplevel*) {
    static_cast<WaylandWindow*>(data)->events_.on_close_request();
}

/// Ignores the bounds.
void WaylandWindow::toplevel_bounds(void*, xdg_toplevel*, s32, s32) {}

/// Ignores the capabilities.
void WaylandWindow::toplevel_capabilities(void*, xdg_toplevel*, wl_array*) {}

/// Acknowledges the configure. A size of zero keeps the current size. The first configure lets the window show.
void WaylandWindow::surface_configure(void* data, xdg_surface* surface, u32 serial) {
    auto* w = static_cast<WaylandWindow*>(data);
    xdg_surface_ack_configure(surface, serial);
    Size next = w->size_;
    if (w->pending_.width > 0 && w->pending_.height > 0) {
        next = w->pending_;
    } else if (w->mode_ == WindowMode::normal && w->normal_size_.width > 0) {
        next = std::exchange(w->normal_size_, Size{});
    }
    const bool first = !w->configured_;
    w->configured_ = true;
    if (first || !(next == w->size_)) {
        w->size_ = next;
        w->events_.on_resize(w->size_, static_cast<f32>(w->scale_));
    }
}

/// Adds an output and updates the scale.
void WaylandWindow::surface_enter(void* data, wl_surface*, wl_output* output) {
    auto* w = static_cast<WaylandWindow*>(data);
    w->outputs_.push_back(output);
    w->update_scale();
}

/// Removes an output and updates the scale.
void WaylandWindow::surface_leave(void* data, wl_surface*, wl_output* output) {
    auto* w = static_cast<WaylandWindow*>(data);
    std::erase(w->outputs_, output);
    w->update_scale();
}

/// Ignores the preferred scale.
void WaylandWindow::surface_preferred_scale(void*, wl_surface*, s32) {}

/// Ignores the preferred transform.
void WaylandWindow::surface_preferred_transform(void*, wl_surface*, u32) {}

// ---------------------------------------------------------------------------------------------------------------
// WaylandPlatform

/// Connects, binds the globals in two roundtrips (the second gets the seat and output properties), and checks
/// that the compositor has the globals that dc_ui needs.
Result<std::unique_ptr<Platform>> WaylandPlatform::open() {
    wl_display* display = wl_display_connect(nullptr);
    if (display == nullptr) {
        return fail(ErrorCode::unsupported, "Cannot connect to the Wayland compositor. Set WAYLAND_DISPLAY.");
    }
    std::array<int, 2> fds{};
    if (pipe2(fds.data(), O_CLOEXEC | O_NONBLOCK) != 0) {
        wl_display_disconnect(display);
        return fail(ErrorCode::io, std::string("Cannot make the wake pipe: ") + std::strerror(errno));
    }
    auto p = std::unique_ptr<WaylandPlatform>(new WaylandPlatform(display, fds));
    static constexpr wl_registry_listener registry_listener{.global = registry_global,
                                                            .global_remove = registry_remove};
    p->registry_ = wl_display_get_registry(display);
    wl_registry_add_listener(p->registry_, &registry_listener, p.get());
    wl_display_roundtrip(display);
    wl_display_roundtrip(display);
    if (p->compositor_ == nullptr || p->shm_ == nullptr || p->wm_base_ == nullptr) {
        return fail(ErrorCode::unsupported, "The Wayland compositor has no wl_compositor, wl_shm or xdg_wm_base.");
    }
    return std::unique_ptr<Platform>(std::move(p));
}

/// Destroys all protocol objects, then disconnects.
WaylandPlatform::~WaylandPlatform() {
    if (selection_ != nullptr) {
        wl_data_offer_destroy(selection_);
    }
    for (auto& [offer, type] : offer_types_) {
        if (offer != selection_) {
            wl_data_offer_destroy(offer);
        }
    }
    if (source_ != nullptr) {
        wl_data_source_destroy(source_);
    }
    if (text_input_ != nullptr) {
        zwp_text_input_v3_destroy(text_input_);
    }
    if (text_manager_ != nullptr) {
        zwp_text_input_manager_v3_destroy(text_manager_);
    }
    if (inhibit_manager_ != nullptr) {
        zwp_keyboard_shortcuts_inhibit_manager_v1_destroy(inhibit_manager_);
    }
    if (data_device_ != nullptr) {
        wl_data_device_release(data_device_);
    }
    if (data_manager_ != nullptr) {
        wl_data_device_manager_destroy(data_manager_);
    }
    if (cursor_surface_ != nullptr) {
        wl_surface_destroy(cursor_surface_);
    }
    if (cursor_theme_ != nullptr) {
        wl_cursor_theme_destroy(cursor_theme_);
    }
    if (pointer_ != nullptr) {
        wl_pointer_release(pointer_);
    }
    if (keyboard_ != nullptr) {
        wl_keyboard_release(keyboard_);
    }
    if (seat_ != nullptr) {
        wl_seat_release(seat_);
    }
    for (const Output& o : outputs_) {
        wl_output_release(o.output);
    }
    if (decorations_ != nullptr) {
        zxdg_decoration_manager_v1_destroy(decorations_);
    }
    if (wm_base_ != nullptr) {
        xdg_wm_base_destroy(wm_base_);
    }
    if (shm_ != nullptr) {
        wl_shm_destroy(shm_);
    }
    if (compositor_ != nullptr) {
        wl_compositor_destroy(compositor_);
    }
    wl_registry_destroy(registry_);
    wl_display_flush(display_);
    wl_display_disconnect(display_);
    close(pipe_[0]);
    close(pipe_[1]);
}

/// Binds the globals that dc_ui uses, each at the highest version that both sides know.
void WaylandPlatform::registry_global(void* data, wl_registry* registry, u32 name, const char* interface, u32 version) {
    auto* p = static_cast<WaylandPlatform*>(data);
    /// Binds the global at the lower of its version and the version that dc_ui knows.
    const auto bind = [&](const wl_interface* type, u32 known) {
        return wl_registry_bind(registry, name, type, std::min(version, known));
    };
    const std::string_view i = interface;
    if (i == wl_compositor_interface.name) {
        p->compositor_ = static_cast<wl_compositor*>(bind(&wl_compositor_interface, 4));
    } else if (i == wl_shm_interface.name) {
        p->shm_ = static_cast<wl_shm*>(bind(&wl_shm_interface, 2));
    } else if (i == xdg_wm_base_interface.name) {
        static constexpr xdg_wm_base_listener base_listener{.ping = wm_base_ping};
        p->wm_base_ = static_cast<xdg_wm_base*>(bind(&xdg_wm_base_interface, 5));
        xdg_wm_base_add_listener(p->wm_base_, &base_listener, p);
    } else if (i == wl_seat_interface.name && p->seat_ == nullptr) {
        static constexpr wl_seat_listener seat_listener{.capabilities = seat_capabilities, .name = seat_name};
        p->seat_ = static_cast<wl_seat*>(bind(&wl_seat_interface, 5));
        wl_seat_add_listener(p->seat_, &seat_listener, p);
    } else if (i == wl_output_interface.name) {
        static constexpr wl_output_listener output_listener{
            .geometry = output_geometry,
            .mode = output_mode,
            .done = output_done,
            .scale = output_scale_event,
            .name = output_name,
            .description = output_description,
        };
        auto* o = static_cast<wl_output*>(bind(&wl_output_interface, 4));
        p->outputs_.push_back(Output{o, name, 1});
        wl_output_add_listener(o, &output_listener, p);
    } else if (i == wl_data_device_manager_interface.name) {
        p->data_manager_ = static_cast<wl_data_device_manager*>(bind(&wl_data_device_manager_interface, 3));
    } else if (i == zxdg_decoration_manager_v1_interface.name) {
        p->decorations_ = static_cast<zxdg_decoration_manager_v1*>(bind(&zxdg_decoration_manager_v1_interface, 1));
    } else if (i == zwp_keyboard_shortcuts_inhibit_manager_v1_interface.name) {
        p->inhibit_manager_ = static_cast<zwp_keyboard_shortcuts_inhibit_manager_v1*>(
            bind(&zwp_keyboard_shortcuts_inhibit_manager_v1_interface, 1));
    } else if (i == zwp_text_input_manager_v3_interface.name) {
        p->text_manager_ = static_cast<zwp_text_input_manager_v3*>(bind(&zwp_text_input_manager_v3_interface, 1));
    }
    if (p->seat_ != nullptr && p->data_manager_ != nullptr && p->data_device_ == nullptr) {
        static constexpr wl_data_device_listener device_listener{
            .data_offer = device_data_offer,
            .enter = device_enter,
            .leave = device_leave,
            .motion = device_motion,
            .drop = device_drop,
            .selection = device_selection,
        };
        p->data_device_ = wl_data_device_manager_get_data_device(p->data_manager_, p->seat_);
        wl_data_device_add_listener(p->data_device_, &device_listener, p);
    }
    if (p->seat_ != nullptr && p->text_manager_ != nullptr && p->text_input_ == nullptr) {
        static constexpr zwp_text_input_v3_listener text_listener{
            .enter = text_enter,
            .leave = text_leave,
            .preedit_string = text_preedit,
            .commit_string = text_commit,
            .delete_surrounding_text = text_delete_surrounding,
            .done = text_done,
        };
        p->text_input_ = zwp_text_input_manager_v3_get_text_input(p->text_manager_, p->seat_);
        zwp_text_input_v3_add_listener(p->text_input_, &text_listener, p);
    }
}

/// Forgets an output that the compositor removed.
void WaylandPlatform::registry_remove(void* data, wl_registry*, u32 name) {
    auto* p = static_cast<WaylandPlatform*>(data);
    for (auto it = p->outputs_.begin(); it != p->outputs_.end(); ++it) {
        if (it->name == name) {
            wl_output_release(it->output);
            p->outputs_.erase(it);
            break;
        }
    }
}

/// Answers a ping.
void WaylandPlatform::wm_base_ping(void*, xdg_wm_base* base, u32 serial) {
    xdg_wm_base_pong(base, serial);
}

/// Makes the pointer and the keyboard when the seat has them, and releases them when it loses them.
void WaylandPlatform::seat_capabilities(void* data, wl_seat* seat, u32 capabilities) {
    auto* p = static_cast<WaylandPlatform*>(data);
    static constexpr wl_pointer_listener pointer_listener{
        .enter = pointer_enter,
        .leave = pointer_leave,
        .motion = pointer_motion,
        .button = pointer_button,
        .axis = pointer_axis,
        .frame = pointer_frame,
        .axis_source = pointer_axis_source,
        .axis_stop = pointer_axis_stop,
        .axis_discrete = pointer_axis_discrete,
        .axis_value120 = nullptr,
        .axis_relative_direction = nullptr,
    };
    static constexpr wl_keyboard_listener keyboard_listener{
        .keymap = keyboard_keymap,
        .enter = keyboard_enter,
        .leave = keyboard_leave,
        .key = keyboard_key,
        .modifiers = keyboard_modifiers,
        .repeat_info = keyboard_repeat_info,
    };
    const bool has_pointer = (capabilities & WL_SEAT_CAPABILITY_POINTER) != 0;
    const bool has_keyboard = (capabilities & WL_SEAT_CAPABILITY_KEYBOARD) != 0;
    if (has_pointer && p->pointer_ == nullptr) {
        p->pointer_ = wl_seat_get_pointer(seat);
        wl_pointer_add_listener(p->pointer_, &pointer_listener, p);
    } else if (!has_pointer && p->pointer_ != nullptr) {
        wl_pointer_release(p->pointer_);
        p->pointer_ = nullptr;
        p->pointer_focus_ = nullptr;
    }
    if (has_keyboard && p->keyboard_ == nullptr) {
        p->keyboard_ = wl_seat_get_keyboard(seat);
        wl_keyboard_add_listener(p->keyboard_, &keyboard_listener, p);
    } else if (!has_keyboard && p->keyboard_ != nullptr) {
        wl_keyboard_release(p->keyboard_);
        p->keyboard_ = nullptr;
        p->keyboard_focus_ = nullptr;
        p->repeat_key_ = 0;
    }
}

/// Ignores the seat name.
void WaylandPlatform::seat_name(void*, wl_seat*, const char*) {}

/// Stores the scale of an output.
void WaylandPlatform::output_scale_event(void* data, wl_output* output, s32 factor) {
    auto* p = static_cast<WaylandPlatform*>(data);
    for (Output& o : p->outputs_) {
        if (o.output == output) {
            o.scale = std::max(1, factor);
        }
    }
}

/// Ignores the geometry.
void WaylandPlatform::output_geometry(void*, wl_output*, s32, s32, s32, s32, s32, const char*, const char*, s32) {}

/// Ignores the mode.
void WaylandPlatform::output_mode(void*, wl_output*, u32, s32, s32, s32) {}

/// Updates the scale of each window.
void WaylandPlatform::output_done(void* data, wl_output*) {
    auto* p = static_cast<WaylandPlatform*>(data);
    for (WaylandWindow* w : p->windows_) {
        w->update_scale();
    }
}

/// Ignores the name.
void WaylandPlatform::output_name(void*, wl_output*, const char*) {}

/// Ignores the description.
void WaylandPlatform::output_description(void*, wl_output*, const char*) {}

/// Gives the scale of an output.
int WaylandPlatform::output_scale(wl_output* output) const noexcept {
    for (const Output& o : outputs_) {
        if (o.output == output) {
            return o.scale;
        }
    }
    return 1;
}

/// Gives the window of a surface.
WaylandWindow* WaylandPlatform::window_of(wl_surface* surface) const noexcept {
    for (WaylandWindow* w : windows_) {
        if (w->surface() == surface) {
            return w;
        }
    }
    return nullptr;
}

/// Makes a window and records it.
Result<std::unique_ptr<NativeWindow>> WaylandPlatform::create_window(const WindowOptions& options,
                                                                     WindowEvents& events) {
    auto w = std::make_unique<WaylandWindow>(*this, events, options);
    if (!w->configured()) {
        return fail(ErrorCode::io, "The Wayland compositor did not configure the window.");
    }
    w->start_access(events.access_channel());
    windows_.push_back(w.get());
    return std::unique_ptr<NativeWindow>(std::move(w));
}

/// Forgets a window and every focus on it.
void WaylandPlatform::forget(WaylandWindow* window) {
    std::erase(windows_, window);
    if (pointer_focus_ == window) {
        pointer_focus_ = nullptr;
    }
    if (keyboard_focus_ == window) {
        keyboard_focus_ = nullptr;
        repeat_key_ = 0;
    }
    if (text_focus_ == window) {
        text_focus_ = nullptr;
    }
    if (drag_window_ == window) {
        drag_window_ = nullptr;
    }
}

/// Reads compositor events with the prepare-read protocol, so that the poll also sees the wake pipe and the next
/// key repeat.
void WaylandPlatform::wait(f64 timeout) {
    while (wl_display_prepare_read(display_) != 0) {
        wl_display_dispatch_pending(display_);
    }
    wl_display_flush(display_);
    f64 limit = timeout;
    if (repeat_key_ != 0) {
        const f64 until_repeat = std::max(0.0, repeat_next_ - now_seconds());
        limit = limit < 0 ? until_repeat : std::min(limit, until_repeat);
    }
    const int ms = limit < 0 ? -1 : static_cast<int>(std::ceil(limit * 1000.0));
    std::array<pollfd, 2> fds{pollfd{wl_display_get_fd(display_), POLLIN, 0}, pollfd{pipe_[0], POLLIN, 0}};
    const int n = poll(fds.data(), fds.size(), ms);
    if (n > 0 && (fds[0].revents & POLLIN) != 0) {
        wl_display_read_events(display_);
    } else {
        wl_display_cancel_read(display_);
    }
    wl_display_dispatch_pending(display_);
    if (n > 0 && (fds[1].revents & POLLIN) != 0) {
        std::array<char, 64> drain{};
        while (read(pipe_[0], drain.data(), drain.size()) > 0) {
        }
    }
    run_key_repeat();
    if (wl_display_get_error(display_) != 0) {
        // The connection is gone: ask each window to close, so that the app can end.
        for (WaylandWindow* w : std::vector<WaylandWindow*>(windows_)) {
            w->events().on_close_request();
        }
    }
}

/// Wakes wait.
void WaylandPlatform::wake() {
    const char byte = 1;
    (void)!write(pipe_[1], &byte, 1);
}

// --- Pointer ---------------------------------------------------------------------------------------------------

/// Sets the default arrow cursor, from the cursor theme at the scale of the window.
void WaylandPlatform::set_cursor(u32 serial) {
    if (pointer_ == nullptr || pointer_focus_ == nullptr) {
        return;
    }
    const int scale = static_cast<int>(pointer_focus_->scale());
    if (cursor_theme_ == nullptr || cursor_scale_ != scale) {
        if (cursor_theme_ != nullptr) {
            wl_cursor_theme_destroy(cursor_theme_);
        }
        const char* size_text = std::getenv("XCURSOR_SIZE");
        const int size = size_text != nullptr && std::atoi(size_text) > 0 ? std::atoi(size_text) : 24;
        cursor_theme_ = wl_cursor_theme_load(std::getenv("XCURSOR_THEME"), size * scale, shm_);
        cursor_scale_ = scale;
    }
    if (cursor_theme_ == nullptr) {
        return;
    }
    wl_cursor* cursor = wl_cursor_theme_get_cursor(cursor_theme_, "default");
    if (cursor == nullptr) {
        cursor = wl_cursor_theme_get_cursor(cursor_theme_, "left_ptr");
    }
    if (cursor == nullptr || cursor->image_count == 0) {
        return;
    }
    wl_cursor_image* image = cursor->images[0];
    if (cursor_surface_ == nullptr) {
        cursor_surface_ = wl_compositor_create_surface(compositor_);
    }
    wl_surface_set_buffer_scale(cursor_surface_, scale);
    wl_surface_attach(cursor_surface_, wl_cursor_image_get_buffer(image), 0, 0);
    wl_surface_damage_buffer(cursor_surface_, 0, 0, static_cast<s32>(image->width), static_cast<s32>(image->height));
    wl_surface_commit(cursor_surface_);
    wl_pointer_set_cursor(pointer_, serial, cursor_surface_, static_cast<s32>(image->hotspot_x) / scale,
                          static_cast<s32>(image->hotspot_y) / scale);
}

/// Sends a pointer event with the stored position and the current modifiers.
void WaylandPlatform::send_pointer(PointerType type, PointerButton button, Point wheel) {
    if (pointer_focus_ == nullptr) {
        return;
    }
    PointerEvent e;
    e.type = type;
    e.position = pointer_position_;
    e.button = button;
    e.modifiers = xkb_.modifiers();
    e.wheel = wheel;
    pointer_focus_->events().on_pointer(e);
}

/// Stores the window and the position, and sets the cursor.
void WaylandPlatform::pointer_enter(void* data, wl_pointer*, u32 serial, wl_surface* surface, wl_fixed_t x,
                                    wl_fixed_t y) {
    auto* p = static_cast<WaylandPlatform*>(data);
    p->pointer_focus_ = p->window_of(surface);
    p->pointer_position_ = {static_cast<f32>(wl_fixed_to_double(x)), static_cast<f32>(wl_fixed_to_double(y))};
    p->set_cursor(serial);
    p->send_pointer(PointerType::move);
}

/// Sends a leave event and forgets the window.
void WaylandPlatform::pointer_leave(void* data, wl_pointer*, u32, wl_surface*) {
    auto* p = static_cast<WaylandPlatform*>(data);
    p->send_pointer(PointerType::leave);
    p->pointer_focus_ = nullptr;
}

/// Sends a move event at the new position.
void WaylandPlatform::pointer_motion(void* data, wl_pointer*, u32, wl_fixed_t x, wl_fixed_t y) {
    auto* p = static_cast<WaylandPlatform*>(data);
    p->pointer_position_ = {static_cast<f32>(wl_fixed_to_double(x)), static_cast<f32>(wl_fixed_to_double(y))};
    p->send_pointer(PointerType::move);
}

/// Sends a button event. The serial of a press lets the window set the selection.
void WaylandPlatform::pointer_button(void* data, wl_pointer*, u32 serial, u32, u32 button, u32 state) {
    auto* p = static_cast<WaylandPlatform*>(data);
    const PointerButton b = button == BTN_LEFT     ? PointerButton::left
                            : button == BTN_RIGHT  ? PointerButton::right
                            : button == BTN_MIDDLE ? PointerButton::middle
                                                   : PointerButton::none;
    if (b == PointerButton::none) {
        return;
    }
    const bool down = state == WL_POINTER_BUTTON_STATE_PRESSED;
    if (down) {
        p->input_serial_ = serial;
    }
    p->send_pointer(down ? PointerType::down : PointerType::up, b);
}

/// Sends a wheel event in lines.
void WaylandPlatform::pointer_axis(void* data, wl_pointer*, u32, u32 axis, wl_fixed_t value) {
    auto* p = static_cast<WaylandPlatform*>(data);
    const auto lines = static_cast<f32>(wl_fixed_to_double(value) / 10.0);
    const Point wheel = axis == WL_POINTER_AXIS_VERTICAL_SCROLL ? Point{0, lines} : Point{lines, 0};
    p->send_pointer(PointerType::wheel, PointerButton::none, wheel);
}

/// Ignores the frame.
void WaylandPlatform::pointer_frame(void*, wl_pointer*) {}

/// Ignores the axis source.
void WaylandPlatform::pointer_axis_source(void*, wl_pointer*, u32) {}

/// Ignores the axis stop.
void WaylandPlatform::pointer_axis_stop(void*, wl_pointer*, u32, u32) {}

/// Ignores the discrete steps.
void WaylandPlatform::pointer_axis_discrete(void*, wl_pointer*, u32, s32) {}

// --- Keyboard --------------------------------------------------------------------------------------------------

/// Maps the key map file and loads it.
void WaylandPlatform::keyboard_keymap(void* data, wl_keyboard*, u32 format, s32 fd, u32 size) {
    auto* p = static_cast<WaylandPlatform*>(data);
    if (format == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 && size > 0) {
        void* map = mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
        if (map != MAP_FAILED) {
            p->xkb_.set_keymap(std::string_view(static_cast<const char*>(map), size));
            munmap(map, size);
        }
    }
    close(fd);
}

/// Stores the focused window and gives the input method its state.
void WaylandPlatform::keyboard_enter(void* data, wl_keyboard*, u32 serial, wl_surface* surface, wl_array*) {
    auto* p = static_cast<WaylandPlatform*>(data);
    p->keyboard_focus_ = p->window_of(surface);
    p->input_serial_ = serial;
    if (p->keyboard_focus_ != nullptr) {
        p->keyboard_focus_->set_access_focus(true);
    }
}

/// Ends a dead key composition, stops the repeat and forgets the focus.
void WaylandPlatform::keyboard_leave(void* data, wl_keyboard*, u32, wl_surface*) {
    auto* p = static_cast<WaylandPlatform*>(data);
    const bool composing = p->xkb_.reset_compose();
    const bool entering = p->code_point_.active();
    (void)p->code_point_.cancel();
    if ((composing || entering) && p->keyboard_focus_ != nullptr) {
        p->keyboard_focus_->events().on_composition(CompositionEvent{});
    }
    if (p->keyboard_focus_ != nullptr) {
        p->keyboard_focus_->set_access_focus(false);
    }
    p->keyboard_focus_ = nullptr;
    p->repeat_key_ = 0;
}

/// Sends the events of a key and starts or stops the repeat.
void WaylandPlatform::keyboard_key(void* data, wl_keyboard*, u32 serial, u32, u32 key, u32 state) {
    auto* p = static_cast<WaylandPlatform*>(data);
    const bool down = state == WL_KEYBOARD_KEY_STATE_PRESSED;
    if (down) {
        p->input_serial_ = serial;
    }
    p->send_key(key, down);
}

/// Sends a key event, after the composition event of a dead key. A key that repeats starts the repeat timer.
void WaylandPlatform::send_key(u32 key, bool down) {
    if (keyboard_focus_ == nullptr) {
        return;
    }
    WindowEvents& events = keyboard_focus_->events();
    const KeyOutput out = xkb_.key(key, down);
    if (out.has_composition) {
        events.on_composition(out.composition);
    }
    if (out.has_key) {
        deliver(out.key);
    }
    if (down && out.repeats && repeat_rate_ > 0) {
        repeat_key_ = key;
        repeat_next_ = now_seconds() + static_cast<f64>(repeat_delay_) / 1000.0;
    } else if (!down && key == repeat_key_) {
        repeat_key_ = 0;
    }
}

/// Gives the key to the code point entry, and sends what it gives, or the key when it does not use it.
void WaylandPlatform::deliver(const KeyEvent& k) {
    WindowEvents& events = keyboard_focus_->events();
    if (keyboard_focus_->text_active() && pending_preedit_.empty()) {
        const CodePointEntry::Step step = code_point_.key(k);
        if (step.used) {
            if (step.has_composition) {
                events.on_composition(step.composition);
            }
            if (!step.commit.empty()) {
                KeyEvent text;
                text.text = step.commit;
                events.on_key(text);
            }
            return;
        }
    }
    events.on_key(k);
}

/// Sends the repeats that are due. After a long stall, it sends one repeat and not all the missed ones.
void WaylandPlatform::run_key_repeat() {
    if (repeat_key_ == 0 || keyboard_focus_ == nullptr) {
        return;
    }
    const f64 now = now_seconds();
    if (now < repeat_next_) {
        return;
    }
    const f64 interval = 1.0 / static_cast<f64>(repeat_rate_);
    const KeyOutput out = xkb_.key(repeat_key_, true);
    if (out.has_key) {
        deliver(out.key);
    }
    repeat_next_ = std::max(repeat_next_ + interval, now);
}

/// Stores the modifier state.
void WaylandPlatform::keyboard_modifiers(void* data, wl_keyboard*, u32, u32 depressed, u32 latched, u32 locked,
                                         u32 group) {
    static_cast<WaylandPlatform*>(data)->xkb_.update_modifiers(depressed, latched, locked, group);
}

/// Stores the repeat rate and delay. A rate of zero turns the repeat off.
void WaylandPlatform::keyboard_repeat_info(void* data, wl_keyboard*, s32 rate, s32 delay) {
    auto* p = static_cast<WaylandPlatform*>(data);
    p->repeat_rate_ = rate;
    p->repeat_delay_ = delay;
}

// --- Clipboard -------------------------------------------------------------------------------------------------

/// Records a text type of an offer.
void WaylandPlatform::offer_type(void* data, wl_data_offer* offer, const char* mime_type) {
    auto* p = static_cast<WaylandPlatform*>(data);
    const std::string_view type = mime_type;
    if (type == "text/uri-list") {
        p->uri_offers_.push_back(offer);
    }
    for (auto& [o, best] : p->offer_types_) {
        if (o != offer) {
            continue;
        }
        for (const char* t : text_types) {
            if (type == t) {
                // Keep the best type: the one that comes first in text_types.
                /// Gives the place of a type in text_types.
                const auto rank = [](std::string_view name) {
                    return std::find(text_types.begin(), text_types.end(), name) - text_types.begin();
                };
                if (best.empty() || rank(type) < rank(best)) {
                    best = std::string(type);
                }
            }
        }
    }
}

/// Ignores the actions.
void WaylandPlatform::offer_source_actions(void*, wl_data_offer*, u32) {}

/// Ignores the action.
void WaylandPlatform::offer_action(void*, wl_data_offer*, u32) {}

/// Listens to the types of a new offer.
void WaylandPlatform::device_data_offer(void* data, wl_data_device*, wl_data_offer* offer) {
    auto* p = static_cast<WaylandPlatform*>(data);
    static constexpr wl_data_offer_listener offer_listener{
        .offer = offer_type,
        .source_actions = offer_source_actions,
        .action = offer_action,
    };
    p->offer_types_.emplace_back(offer, std::string{});
    wl_data_offer_add_listener(offer, &offer_listener, p);
}

/// Starts a drag over a window: asks the widgets at the position and answers the compositor.
void WaylandPlatform::device_enter(void* data, wl_data_device*, u32 serial, wl_surface* surface, wl_fixed_t x,
                                   wl_fixed_t y, wl_data_offer* offer) {
    auto* p = static_cast<WaylandPlatform*>(data);
    p->end_drag();
    p->drag_offer_ = offer;
    p->drag_window_ = p->window_of(surface);
    p->drag_serial_ = serial;
    p->drag_position_ = {static_cast<f32>(wl_fixed_to_double(x)), static_cast<f32>(wl_fixed_to_double(y))};
    p->drag_accept_ = false;
    const bool files =
        offer != nullptr && std::find(p->uri_offers_.begin(), p->uri_offers_.end(), offer) != p->uri_offers_.end();
    if (files && p->drag_window_ != nullptr) {
        p->drag_accept_ =
            p->drag_window_->events().on_file_drop(FileDropEvent{DropPhase::enter, p->drag_position_, {}});
    } else {
        p->drag_window_ = nullptr;  // Not files: the widgets do not see the drag.
    }
    p->answer_drag();
}

/// Ends a drag that left the window or stopped.
void WaylandPlatform::device_leave(void* data, wl_data_device*) {
    auto* p = static_cast<WaylandPlatform*>(data);
    if (p->drag_window_ != nullptr) {
        p->drag_window_->events().on_file_drop(FileDropEvent{DropPhase::leave, p->drag_position_, {}});
    }
    p->end_drag();
}

/// Asks the widgets at the new position, and answers the compositor.
void WaylandPlatform::device_motion(void* data, wl_data_device*, u32, wl_fixed_t x, wl_fixed_t y) {
    auto* p = static_cast<WaylandPlatform*>(data);
    p->drag_position_ = {static_cast<f32>(wl_fixed_to_double(x)), static_cast<f32>(wl_fixed_to_double(y))};
    if (p->drag_window_ == nullptr) {
        return;
    }
    p->drag_accept_ = p->drag_window_->events().on_file_drop(FileDropEvent{DropPhase::move, p->drag_position_, {}});
    p->answer_drag();
}

/// Reads the dropped files and gives them to the widgets, then tells the compositor that the drop is done.
void WaylandPlatform::device_drop(void* data, wl_data_device*) {
    auto* p = static_cast<WaylandPlatform*>(data);
    if (p->drag_window_ == nullptr || p->drag_offer_ == nullptr) {
        p->end_drag();
        return;
    }
    WaylandWindow* window = p->drag_window_;
    FileDropEvent e;
    e.phase = DropPhase::drop;
    e.position = p->drag_position_;
    if (p->drag_accept_) {
        e.files = paths_from_uri_list(p->read_offer(p->drag_offer_, "text/uri-list"));
        if (wl_data_offer_get_version(p->drag_offer_) >= WL_DATA_OFFER_FINISH_SINCE_VERSION) {
            wl_data_offer_finish(p->drag_offer_);
        }
    }
    // The leave event that follows the drop must not send a leave after the drop.
    p->drag_window_ = nullptr;
    p->end_drag();
    if (e.files.empty()) {
        window->events().on_file_drop(FileDropEvent{DropPhase::leave, e.position, {}});
    } else {
        window->events().on_file_drop(e);
    }
}

/// Tells the compositor if the window takes the dragged files at the last position, with the copy action.
void WaylandPlatform::answer_drag() {
    if (drag_offer_ == nullptr) {
        return;
    }
    wl_data_offer_accept(drag_offer_, drag_serial_, drag_accept_ ? "text/uri-list" : nullptr);
    if (wl_data_offer_get_version(drag_offer_) >= WL_DATA_OFFER_SET_ACTIONS_SINCE_VERSION) {
        const u32 copy = WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY;
        wl_data_offer_set_actions(drag_offer_, drag_accept_ ? copy : 0, drag_accept_ ? copy : 0);
    }
    wl_display_flush(display_);
}

/// Destroys the offer of the drag, unless it is also the selection, and forgets the drag.
void WaylandPlatform::end_drag() {
    if (drag_offer_ != nullptr && drag_offer_ != selection_) {
        wl_data_offer* offer = drag_offer_;
        /// Tells if an entry is the offer of the drag.
        const auto is_drag = [offer](const auto& entry) { return entry.first == offer; };
        std::erase_if(offer_types_, is_drag);
        std::erase(uri_offers_, offer);
        wl_data_offer_destroy(offer);
    }
    drag_offer_ = nullptr;
    drag_window_ = nullptr;
    drag_accept_ = false;
}

/// Replaces the selection offer and destroys the offers that are no longer needed.
void WaylandPlatform::device_selection(void* data, wl_data_device*, wl_data_offer* offer) {
    auto* p = static_cast<WaylandPlatform*>(data);
    for (auto it = p->offer_types_.begin(); it != p->offer_types_.end();) {
        // Keep the offer of a drag that is still over a window.
        if (it->first != offer && it->first != p->drag_offer_) {
            std::erase(p->uri_offers_, it->first);
            wl_data_offer_destroy(it->first);
            it = p->offer_types_.erase(it);
        } else {
            ++it;
        }
    }
    p->selection_ = offer;
}

/// Reads the selection in its best text type. Our own selection is read from memory, because a read through the
/// compositor would wait for this thread.
std::string WaylandPlatform::clipboard_text() {
    if (source_ != nullptr || selection_ == nullptr) {
        return clip_text_;
    }
    std::string type;
    for (const auto& [offer, best] : offer_types_) {
        if (offer == selection_) {
            type = best;
        }
    }
    if (type.empty()) {
        return {};
    }
    return read_offer(selection_, type.c_str());
}

/// Reads the data of an offer in a type through a pipe, and waits up to paste_timeout_ms for it.
std::string WaylandPlatform::read_offer(wl_data_offer* offer, const char* type) {
    std::array<int, 2> fds{};
    if (pipe2(fds.data(), O_CLOEXEC) != 0) {
        return {};
    }
    wl_data_offer_receive(offer, type, fds[1]);
    close(fds[1]);
    wl_display_flush(display_);
    std::string text;
    const f64 end = now_seconds() + paste_timeout_ms / 1000.0;
    for (;;) {
        const f64 left = end - now_seconds();
        if (left <= 0) {
            break;
        }
        pollfd pfd{fds[0], POLLIN, 0};
        if (poll(&pfd, 1, static_cast<int>(std::ceil(left * 1000.0))) <= 0) {
            break;
        }
        std::array<char, 4096> buffer{};
        const ssize_t n = read(fds[0], buffer.data(), buffer.size());
        if (n <= 0) {
            break;
        }
        text.append(buffer.data(), static_cast<usize>(n));
    }
    close(fds[0]);
    return text;
}

/// Makes a data source with the text types and sets it as the selection, with the serial of the last input.
void WaylandPlatform::set_clipboard_text(const std::string& text) {
    clip_text_ = text;
    if (data_manager_ == nullptr || data_device_ == nullptr) {
        return;
    }
    static constexpr wl_data_source_listener source_listener{
        .target = source_target,
        .send = source_send,
        .cancelled = source_cancelled,
        .dnd_drop_performed = source_dnd_drop_performed,
        .dnd_finished = source_dnd_finished,
        .action = source_action,
    };
    if (source_ != nullptr) {
        wl_data_source_destroy(source_);
    }
    source_ = wl_data_device_manager_create_data_source(data_manager_);
    for (const char* t : text_types) {
        wl_data_source_offer(source_, t);
    }
    wl_data_source_add_listener(source_, &source_listener, this);
    wl_data_device_set_selection(data_device_, source_, input_serial_);
    wl_display_flush(display_);
}

/// Ignores the target.
void WaylandPlatform::source_target(void*, wl_data_source*, const char*) {}

/// Writes the text and closes the file. The pipe is blocking, so a large text waits for the reader.
void WaylandPlatform::source_send(void* data, wl_data_source*, const char*, s32 fd) {
    auto* p = static_cast<WaylandPlatform*>(data);
    usize done = 0;
    while (done < p->clip_text_.size()) {
        const ssize_t n = write(fd, p->clip_text_.data() + done, p->clip_text_.size() - done);
        if (n <= 0) {
            break;
        }
        done += static_cast<usize>(n);
    }
    close(fd);
}

/// Destroys the source: another program owns the selection now.
void WaylandPlatform::source_cancelled(void* data, wl_data_source* source) {
    auto* p = static_cast<WaylandPlatform*>(data);
    if (p->source_ == source) {
        p->source_ = nullptr;
    }
    wl_data_source_destroy(source);
}

/// Ignores the drop.
void WaylandPlatform::source_dnd_drop_performed(void*, wl_data_source*) {}

/// Ignores the end of a drag.
void WaylandPlatform::source_dnd_finished(void*, wl_data_source*) {}

/// Ignores the action.
void WaylandPlatform::source_action(void*, wl_data_source*, u32) {}

// --- Input method ----------------------------------------------------------------------------------------------

/// Enables the input method while the window has the text focus of the compositor and a widget takes text, and
/// gives it the caret.
void WaylandPlatform::update_text_input(WaylandWindow* window) {
    if (!window->text_active() && window == keyboard_focus_) {
        (void)code_point_.cancel();
    }
    if (text_input_ == nullptr || window != text_focus_) {
        return;
    }
    if (window->text_active()) {
        if (!text_enabled_) {
            zwp_text_input_v3_enable(text_input_);
            zwp_text_input_v3_set_content_type(text_input_, ZWP_TEXT_INPUT_V3_CONTENT_HINT_NONE,
                                               ZWP_TEXT_INPUT_V3_CONTENT_PURPOSE_NORMAL);
            text_enabled_ = true;
        }
        const Rect& c = window->caret();
        zwp_text_input_v3_set_cursor_rectangle(text_input_, static_cast<s32>(c.x), static_cast<s32>(c.y),
                                               static_cast<s32>(std::ceil(c.width)),
                                               static_cast<s32>(std::ceil(c.height)));
        zwp_text_input_v3_commit(text_input_);
    } else if (text_enabled_) {
        zwp_text_input_v3_disable(text_input_);
        zwp_text_input_v3_commit(text_input_);
        text_enabled_ = false;
    }
    wl_display_flush(display_);
}

/// Drops the composed text: a disable and an enable start a new composition. It also drops a dead key.
void WaylandPlatform::reset_text_input(WaylandWindow* window) {
    if (window == keyboard_focus_) {
        xkb_.reset_compose();
        (void)code_point_.cancel();
    }
    pending_preedit_.clear();
    pending_commit_.clear();
    if (text_input_ != nullptr && window == text_focus_ && text_enabled_) {
        zwp_text_input_v3_disable(text_input_);
        zwp_text_input_v3_commit(text_input_);
        text_enabled_ = false;
        update_text_input(window);
    }
}

/// Stores the window that the input method works with, and gives it the state of that window.
void WaylandPlatform::text_enter(void* data, zwp_text_input_v3*, wl_surface* surface) {
    auto* p = static_cast<WaylandPlatform*>(data);
    p->text_focus_ = p->window_of(surface);
    p->text_enabled_ = false;
    if (p->text_focus_ != nullptr) {
        p->update_text_input(p->text_focus_);
    }
}

/// Forgets the window of the input method. The compositor disables the input method itself.
void WaylandPlatform::text_leave(void* data, zwp_text_input_v3*, wl_surface*) {
    auto* p = static_cast<WaylandPlatform*>(data);
    if (p->text_focus_ != nullptr) {
        p->text_focus_->events().on_composition(CompositionEvent{});
    }
    p->text_focus_ = nullptr;
    p->text_enabled_ = false;
}

/// Stores the composed text and its caret. The caret begin is a byte offset, as in dc_ui.
void WaylandPlatform::text_preedit(void* data, zwp_text_input_v3*, const char* text, s32 cursor_begin, s32) {
    auto* p = static_cast<WaylandPlatform*>(data);
    p->pending_preedit_ = text != nullptr ? text : "";
    p->pending_cursor_ = cursor_begin < 0 ? p->pending_preedit_.size()
                                          : std::min(static_cast<usize>(cursor_begin), p->pending_preedit_.size());
}

/// Stores the final text.
void WaylandPlatform::text_commit(void* data, zwp_text_input_v3*, const char* text) {
    static_cast<WaylandPlatform*>(data)->pending_commit_ = text != nullptr ? text : "";
}

/// Ignores the delete request.
void WaylandPlatform::text_delete_surrounding(void*, zwp_text_input_v3*, u32, u32) {}

/// Applies the stored state.
void WaylandPlatform::text_done(void* data, zwp_text_input_v3*, u32) {
    static_cast<WaylandPlatform*>(data)->apply_text_input();
}

/// Sends the end of the old composition, the final text and the new composed text, in this order, as the
/// protocol says.
void WaylandPlatform::apply_text_input() {
    if (text_focus_ == nullptr) {
        pending_preedit_.clear();
        pending_commit_.clear();
        return;
    }
    WindowEvents& events = text_focus_->events();
    events.on_composition(CompositionEvent{});
    if (!pending_commit_.empty()) {
        KeyEvent k;
        k.text = pending_commit_;
        k.modifiers = xkb_.modifiers();
        events.on_key(k);
    }
    if (!pending_preedit_.empty()) {
        CompositionEvent e;
        e.text = pending_preedit_;
        e.caret = pending_cursor_;
        events.on_composition(e);
    }
    pending_preedit_.clear();
    pending_commit_.clear();
    // The caret may move after the commit; dc_ui sends the new rectangle after the next frame.
}

}  // namespace

/// Connects to the Wayland compositor.
Result<std::unique_ptr<Platform>> make_wayland_platform() {
    return WaylandPlatform::open();
}

}  // namespace dc::ui::detail
