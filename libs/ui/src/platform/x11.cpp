// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The X11 backend. It uses Xlib, an input method for UTF-8 text, and XPutImage to show the frames.

// The dc_ui headers come first, because Xlib defines macros such as None, Status and Success.
#if defined(DC_UI_HAS_ACCESSKIT)
#include <deckcast/base/text.hpp>
#include <deckcast/base/types.hpp>

#include "accesskit_bridge.hpp"
#endif
#include "code_point_entry.hpp"
#include "dead_keys.hpp"
#include "platform.hpp"
#include "portal.hpp"

#include <X11/XKBlib.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xresource.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <clocale>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace dc::ui::detail {

namespace {

/// Reads the Xft.dpi resource and gives the scale for it: 96 dpi is 1. Gives 1 when the resource is not set.
f32 read_scale(Display* display) {
    const char* resources = XResourceManagerString(display);
    if (resources == nullptr) {
        return 1.0f;
    }
    XrmInitialize();
    XrmDatabase db = XrmGetStringDatabase(resources);
    if (db == nullptr) {
        return 1.0f;
    }
    f32 scale = 1.0f;
    char* type = nullptr;
    XrmValue value{};
    if (XrmGetResource(db, "Xft.dpi", "Xft.Dpi", &type, &value) == True && value.addr != nullptr) {
        const f64 dpi = std::strtod(value.addr, nullptr);
        if (dpi > 0) {
            // Round to a quarter, so that 1.25, 1.5 and 2 stay exact.
            scale = static_cast<f32>(std::round(dpi / 96.0 * 4.0) / 4.0);
        }
    }
    XrmDestroyDatabase(db);
    return std::clamp(scale, 1.0f, 4.0f);
}

/// Changes an X key symbol to a Key.
Key map_key(KeySym sym) {
    switch (sym) {
        case XK_Tab:
        case XK_ISO_Left_Tab: return Key::tab;
        case XK_Return:
        case XK_KP_Enter: return Key::enter;
        case XK_space: return Key::space;
        case XK_Escape: return Key::escape;
        case XK_Left:
        case XK_KP_Left: return Key::left;
        case XK_Right:
        case XK_KP_Right: return Key::right;
        case XK_Up:
        case XK_KP_Up: return Key::up;
        case XK_Down:
        case XK_KP_Down: return Key::down;
        case XK_Home:
        case XK_KP_Home: return Key::home;
        case XK_End:
        case XK_KP_End: return Key::end;
        case XK_Page_Up:
        case XK_KP_Page_Up: return Key::page_up;
        case XK_Page_Down:
        case XK_KP_Page_Down: return Key::page_down;
        case XK_BackSpace: return Key::backspace;
        case XK_Delete:
        case XK_KP_Delete: return Key::del;
        case XK_F10: return Key::f10;
        case XK_Menu: return Key::menu;
        default: return Key::other;
    }
}

/// Changes an X modifier state to Modifiers flags.
u8 map_modifiers(unsigned int state) {
    unsigned int m = mod_none;
    if ((state & ShiftMask) != 0) {
        m |= mod_shift;
    }
    if ((state & ControlMask) != 0) {
        m |= mod_control;
    }
    if ((state & Mod1Mask) != 0) {
        m |= mod_alt;
    }
    if ((state & Mod4Mask) != 0) {
        m |= mod_super;
    }
    return static_cast<u8>(m);
}

/// Changes an X button number to a PointerButton.
PointerButton map_button(unsigned int button) {
    switch (button) {
        case Button1: return PointerButton::left;
        case Button2: return PointerButton::middle;
        case Button3: return PointerButton::right;
        default: return PointerButton::none;
    }
}

/// The GLX functions that dc_ui uses, loaded from libGL.so.1 at run time, so that dc_ui does not link to libGL.
/// The GLX types are opaque pointers, and the constants come from the GLX 1.4 and GLX_ARB_create_context
/// specifications.
struct Glx {
    using FbConfig = void*;
    using Context = void*;
    using ChooseFbConfig = FbConfig* (*)(Display*, int, const int*, int*);
    using GetFbConfigAttrib = int (*)(Display*, FbConfig, int, int*);
    using GetProcAddress = void (*(*)(const unsigned char*))();
    using CreateContextAttribs = Context (*)(Display*, FbConfig, Context, Bool, const int*);
    using MakeCurrent = Bool (*)(Display*, XID, Context);
    using SwapBuffers = void (*)(Display*, XID);
    using DestroyContext = void (*)(Display*, Context);

    static constexpr int x_renderable = 0x8012;
    static constexpr int drawable_type = 0x8010;
    static constexpr int window_bit = 0x1;
    static constexpr int render_type = 0x8011;
    static constexpr int rgba_bit = 0x1;
    static constexpr int double_buffer = 5;
    static constexpr int red_size = 8;
    static constexpr int green_size = 9;
    static constexpr int blue_size = 10;
    static constexpr int visual_id = 0x800B;
    static constexpr int context_major = 0x2091;
    static constexpr int context_minor = 0x2092;
    static constexpr int profile_mask = 0x9126;
    static constexpr int core_profile_bit = 0x1;

    void* library{nullptr};
    ChooseFbConfig choose_fb_config{nullptr};
    GetFbConfigAttrib get_fb_config_attrib{nullptr};
    GetProcAddress get_proc_address{nullptr};
    CreateContextAttribs create_context_attribs{nullptr};
    MakeCurrent make_current{nullptr};
    SwapBuffers swap_buffers{nullptr};
    DestroyContext destroy_context{nullptr};

    /// Tells if all functions are loaded.
    [[nodiscard]] bool ok() const noexcept {
        return choose_fb_config != nullptr && get_fb_config_attrib != nullptr && get_proc_address != nullptr &&
               create_context_attribs != nullptr && make_current != nullptr && swap_buffers != nullptr &&
               destroy_context != nullptr;
    }
};

/// Gives the address of a symbol as a function pointer of type F, or nullptr.
template <class F>
F symbol(void* library, const char* name) {
    void* p = dlsym(library, name);
    F fn = nullptr;
    static_assert(sizeof(fn) == sizeof(p));
    std::memcpy(&fn, &p, sizeof(fn));
    return fn;
}

/// The X error code of the last trapped error, or 0. trap_errors sets the handler.
int g_x_error = 0;

/// Stores an X error code instead of stopping the program.
int store_x_error(Display*, XErrorEvent* event) {
    g_x_error = event->error_code;
    return 0;
}

/// A GLX context for an X11 window.
class GlxContext final : public GlContext {
public:
    /// Stores the context.
    GlxContext(const Glx& glx, Display* display, ::Window window, Glx::Context context)
        : glx_(glx), display_(display), window_(window), context_(context) {}

    /// Releases and destroys the context.
    ~GlxContext() override {
        glx_.make_current(display_, None, nullptr);
        glx_.destroy_context(display_, context_);
    }

    /// Makes the context current on the window.
    bool make_current() override { return glx_.make_current(display_, window_, context_) == True; }

    /// Swaps the buffers of the window.
    void swap_buffers() override { glx_.swap_buffers(display_, window_); }

    /// Gives a GL function from glXGetProcAddressARB.
    void* proc_address(const char* name) override {
        auto fn = glx_.get_proc_address(reinterpret_cast<const unsigned char*>(name));
        void* p = nullptr;
        static_assert(sizeof(fn) == sizeof(p));
        std::memcpy(&p, &fn, sizeof(p));
        return p;
    }

    /// Gives the GLX context.
    [[nodiscard]] void* tvg_context() const override { return context_; }

private:
    const Glx& glx_;
    Display* display_;
    ::Window window_;
    Glx::Context context_;
};

/// Gives the number of physical pixels for a logical length.
int physical(f32 logical, f32 scale) {
    return std::max(1, static_cast<int>(std::lround(logical * scale)));
}

class X11Platform;

/// An X11 window.
/// Appends one Unicode code point to UTF-8 text, with put_utf8() of dc_base. Values that are not code points become
/// U+FFFD.
void append_utf8(std::string& out, char32_t c) {
    const bool valid = c <= 0x10FFFF && (c < 0xD800 || c > 0xDFFF);
    text::put_utf8(out, valid ? static_cast<u32>(c) : text::kReplacementChar);
}

/// Gives the characters of an input method text: wide characters, or multi-byte text in the locale encoding.
std::u32string ime_text(const XIMText* text) {
    std::u32string out;
    if (text == nullptr) {
        return out;
    }
    if (text->encoding_is_wchar != 0) {
        if (text->string.wide_char != nullptr) {
            for (unsigned short i = 0; i < text->length; ++i) {
                out += static_cast<char32_t>(text->string.wide_char[i]);
            }
        }
        return out;
    }
    if (text->string.multi_byte == nullptr) {
        return out;
    }
    std::mbstate_t state{};
    const char* src = text->string.multi_byte;
    usize left = std::strlen(src);
    while (left > 0) {
        wchar_t wc = 0;
        const usize n = std::mbrtowc(&wc, src, left, &state);
        if (n == 0 || n == static_cast<usize>(-1) || n == static_cast<usize>(-2)) {
            break;
        }
        out += static_cast<char32_t>(wc);
        src += n;
        left -= n;
    }
    return out;
}

/// The atoms of the XDND protocol, with which other programs drag files onto a window.
struct DndAtoms {
    Atom aware{None};        ///< XdndAware: the property that says that a window takes drops.
    Atom enter{None};        ///< XdndEnter: a drag came into the window.
    Atom position{None};     ///< XdndPosition: the drag moved.
    Atom status{None};       ///< XdndStatus: the answer to a position, with the accept flag.
    Atom leave{None};        ///< XdndLeave: the drag left or stopped.
    Atom drop{None};         ///< XdndDrop: the user released the drag.
    Atom finished{None};     ///< XdndFinished: the answer to a drop.
    Atom selection{None};    ///< XdndSelection: the selection that holds the dragged data.
    Atom action_copy{None};  ///< XdndActionCopy: the only action that dc_ui does.
    Atom type_list{None};    ///< XdndTypeList: the property of the source with more than three types.
    Atom uri_list{None};     ///< text/uri-list: the type of dragged files.
    Atom property{None};     ///< DC_UI_DROP: the property that gets the converted data.
};

/// The XDND protocol version that dc_ui speaks.
constexpr long kXdndVersion = 5;

class X11Window final : public NativeWindow {
public:
    /// Stores the window and its connection.
    X11Window(X11Platform& platform, ::Window window, XIC ic, WindowEvents& events, Size size, f32 scale)
        : platform_(platform), window_(window), ic_(ic), events_(events), size_(size), scale_(scale) {}

    /// Destroys the input context and the window.
    ~X11Window() override;

    /// Gives the size of the content area in logical pixels.
    [[nodiscard]] Size size() const override { return size_; }

    /// Gives the scale.
    [[nodiscard]] f32 scale() const override { return scale_; }

    /// Sets the window title as UTF-8 and as the old string property.
    void set_title(const std::string& title) override;

    /// Asks the window manager for a full-screen window. Without a window manager, it changes the size itself.
    void set_mode(WindowMode mode) override;

    /// Copies the frame into an XImage and sends it to the server.
    void present(const u32* pixels, int width, int height) override;

    /// Makes a GLX context with OpenGL 3.3 core for the window.
    Result<std::unique_ptr<GlContext>> create_gl_context() override;

    /// Handles one X event for this window.
    void handle(XEvent& event);

    /// Handles the XDND client messages of a drag of files from another program.
    void handle_dnd(const XClientMessageEvent& message);

    /// Reads the dropped files from the XdndSelection conversion, sends the drop and tells the source.
    void finish_drop(const XSelectionEvent& event);

    /// Sends an XDND client message to the source window of the drag.
    void send_dnd(Atom type, long l1, long l2, long l3, long l4);

    /// Handles a key press that the input method used. It shows the accent of a dead key as composed text.
    void filtered_key(XEvent& event);

    /// Makes the input context. With callbacks, the input method sends its composed text to the window, which
    /// shows it at the caret.
    void open_input_context(XIM im, bool callbacks);

    /// Turns the input method on or off and moves its candidate window to the caret.
    void set_text_input(bool active, Rect caret) override;

    /// Drops the composed text of the input method.
    void reset_composition() override;

#if defined(DC_UI_HAS_ACCESSKIT)
    /// Starts the AT-SPI adapter of AccessKit for the window.
    void start_access(std::shared_ptr<AccessChannel> channel) {
        if (channel) {
            access_ = std::make_unique<AccessKitAdapter>(nullptr, std::move(channel));
            report_bounds();
        }
    }
    /// Sends the tree or its changes to AT-SPI.
    void update_access(const AccessUpdate& update) override {
        if (access_) {
            access_->update(update, scale_);
        }
    }
#endif

    /// Gives the X window id.
    [[nodiscard]] ::Window id() const noexcept { return window_; }

    /// Shows the FileChooser portal over this window.
    void show_file_dialog(const FileDialogOptions& options, std::function<void(FileDialogResult)> done) override {
        char parent[32];
        std::snprintf(parent, sizeof(parent), "x11:%lx", static_cast<unsigned long>(window_));
        portal_.show(options, parent, std::move(done));
    }

    /// Tells the accessibility adapter where the window is on the screen.
    void report_bounds();
    /// Tells the accessibility adapter that the window got or lost the keyboard focus.
    void set_access_focus(bool focused);

private:
    /// Sends a pointer event at a physical position.
    void pointer(PointerType type, int x, int y, unsigned int state, PointerButton button = PointerButton::none,
                 Point wheel = {});
    /// Sets the focus of the input context: on while the window has the focus and a widget takes text.
    void update_ic_focus();
    /// Sends the composed text of the input method to dc_ui.
    void send_preedit();
    /// Ends the composition of a dead key, when one is shown.
    void end_dead_key();
    /// Gives a key to the Ctrl+Shift+U code point entry and sends what it gives. Returns true when it used the key.
    bool code_point(const KeyEvent& k);
    /// Gives the window of an input method callback.
    static X11Window* from(XPointer client) noexcept { return reinterpret_cast<X11Window*>(client); }
    /// Is called when the input method starts to compose. Gives -1: the composed text has no length limit.
    static int preedit_start(XIC ic, XPointer client, XPointer data);
    /// Is called when the input method stops composing. Xlib declares the first parameter as XIM, but gives the
    /// XIC.
    static void preedit_done(XIM ic, XPointer client, XPointer data);
    /// Is called when the composed text changes.
    static void preedit_draw(XIM ic, XPointer client, XPointer data);
    /// Is called when the caret in the composed text moves.
    static void preedit_caret(XIM ic, XPointer client, XPointer data);

    /// Asks the window manager to add or remove a state of the window, for example "_NET_WM_STATE_ABOVE".
    void change_state(const char* state, bool add);

    /// Takes all keys of the display while the mode is locked, so that the hot keys of the window manager do not
    /// work. The server refuses while the window is not visible or a different program has the keys, so the window
    /// tries again at the next event that can change this.
    void capture_keyboard();

    X11Platform& platform_;
    ::Window window_;
    WindowMode mode_{WindowMode::normal};
    Size normal_size_{};  ///< The size before the window covered the screen, when there is no window manager.
    XIC ic_;
    PortalFileDialogs portal_;
    std::u32string preedit_;
    usize preedit_caret_{0};
    bool callbacks_{false};
#if defined(DC_UI_HAS_ACCESSKIT)
    std::unique_ptr<AccessKitAdapter> access_;
#endif
    bool has_focus_{false};
    bool captured_{false};  ///< True while this window has all keys of the display.
    bool text_active_{false};
    bool dead_pending_{false};
    CodePointEntry code_point_;
    WindowEvents& events_;
    Size size_;
    f32 scale_;
    std::vector<u32> buffer_;
    ::Window dnd_source_{None};  ///< The window of the program that drags files over this window, or None.
    bool dnd_files_{false};      ///< The drag offers text/uri-list.
    bool dnd_entered_{false};    ///< The enter step went to the widgets.
    bool dnd_accept_{false};     ///< A widget at the last position takes files.
    Point dnd_position_{};       ///< The last position, in logical pixels.
};

/// Converts Latin-1 text, the encoding of the STRING target, to UTF-8.
std::string latin1_to_utf8(const unsigned char* data, usize size) {
    std::string out;
    out.reserve(size);
    for (usize i = 0; i < size; ++i) {
        const unsigned char c = data[i];
        if (c < 0x80) {
            out += static_cast<char>(c);
        } else {
            out += static_cast<char>(0xC0 | (c >> 6));
            out += static_cast<char>(0x80 | (c & 0x3F));
        }
    }
    return out;
}

/// Converts UTF-8 text to Latin-1 for the STRING target. Characters that Latin-1 does not have become '?'.
std::string utf8_to_latin1(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    for (usize i = 0; i < text.size();) {
        const auto c = static_cast<unsigned char>(text[i]);
        if (c < 0x80) {
            out += static_cast<char>(c);
            ++i;
            continue;
        }
        usize len = 1;
        if ((c & 0xE0) == 0xC0) {
            len = 2;
        } else if ((c & 0xF0) == 0xE0) {
            len = 3;
        } else if ((c & 0xF8) == 0xF0) {
            len = 4;
        }
        if (len == 2 && i + 1 < text.size() && c <= 0xC3) {
            out += static_cast<char>(((c & 0x1F) << 6) | (static_cast<unsigned char>(text[i + 1]) & 0x3F));
        } else {
            out += '?';
        }
        i += len;
    }
    return out;
}

/// The connection to the X server.
class X11Platform final : public Platform {
public:
    /// Opens the display and the wake pipe.
    static Result<std::unique_ptr<Platform>> open();

    /// Closes the input method, the clipboard window, the display and the pipe.
    ~X11Platform() override {
        if (im_ != nullptr) {
            XCloseIM(im_);
        }
        if (clip_window_ != None) {
            XDestroyWindow(display_, clip_window_);
        }
        XCloseDisplay(display_);
        // libGL stays loaded until the process ends. GLX keeps a close hook on each display, and Mesa does not
        // support unloading its drivers while the process runs.
        close(pipe_[0]);
        close(pipe_[1]);
    }

    /// Asks the Settings portal of the desktop.
    [[nodiscard]] std::optional<Mode> system_mode() override { return portal_mode_.mode(); }

    /// Gives "x11".
    [[nodiscard]] const char* name() const noexcept override { return "x11"; }

    /// Makes an X window with the WM_DELETE_WINDOW protocol, size hints and an input context.
    Result<std::unique_ptr<NativeWindow>> create_window(const WindowOptions& options, WindowEvents& events) override;

    /// Waits for X events or a wake, then handles all X events in the queue.
    void wait(f64 timeout) override;

    /// Writes a byte to the wake pipe.
    void wake() override {
        const char byte = 1;
        // A full pipe already wakes the loop, so a failed write needs no handling.
        [[maybe_unused]] const ssize_t n = write(pipe_[1], &byte, 1);
    }

    /// Tells that the backend uses the CLIPBOARD selection of the X server.
    [[nodiscard]] bool has_clipboard() const noexcept override { return clip_window_ != None; }

    /// Gives the text of the CLIPBOARD selection. It asks the owner for UTF8_STRING, then for STRING, and waits up
    /// to 500 ms for each answer.
    [[nodiscard]] std::string clipboard_text() override;

    /// Takes the CLIPBOARD selection with the text. The platform answers the requests of other programs in drain.
    void set_clipboard_text(const std::string& text) override;

    /// Removes a window from the list. X11Window calls it when it is destroyed.
    void forget(const X11Window* window) { std::erase(windows_, window); }

    /// Gives the display.
    [[nodiscard]] Display* display() const noexcept { return display_; }

    /// Gives the WM_DELETE_WINDOW atom.
    [[nodiscard]] Atom delete_atom() const noexcept { return wm_delete_; }

    /// Gives the atoms of the XDND protocol.
    [[nodiscard]] const DndAtoms& dnd() const noexcept { return dnd_; }

    /// Gives the default visual.
    [[nodiscard]] Visual* visual() const noexcept { return visual_; }

    /// Gives the depth of the default visual.
    [[nodiscard]] int depth() const noexcept { return depth_; }

    /// Gives the graphics context for XPutImage.
    [[nodiscard]] GC gc() const noexcept { return gc_; }

    /// Loads the GLX functions the first time, and gives them.
    const Glx& glx();

private:
    /// Stores the display and the pipe.
    X11Platform(Display* display, std::array<int, 2> pipe) : display_(display), pipe_(pipe) {}

    /// Handles all X events in the queue.
    void drain();

    /// Answers a request from another program for the text of the selection that this program owns.
    void answer_selection_request(const XSelectionRequestEvent& request);

    /// Asks the selection owner to convert the selection to a target, and gives the text. Gives nothing when the
    /// owner does not answer in time, has no such target, or sends the text in INCR parts.
    [[nodiscard]] std::optional<std::string> convert_selection(Atom target);

    Display* display_;
    std::array<int, 2> pipe_;
    XIM im_{nullptr};
    bool im_callbacks_{false};
    Atom wm_delete_{None};
    Atom utf8_string_{None};
    Atom net_wm_name_{None};
    Atom clipboard_{None};
    Atom targets_{None};
    Atom incr_{None};
    Atom clip_property_{None};
    DndAtoms dnd_;
    ::Window clip_window_{None};
    std::string clip_text_;
    Visual* visual_{nullptr};
    int depth_{0};
    GC gc_{nullptr};
    f32 scale_{1};
    std::vector<X11Window*> windows_;
    Glx glx_;
    bool glx_tried_{false};

    friend class X11Window;
    PortalSystemMode portal_mode_{[this] { report_system_mode(); }};  ///< The last member: its thread stops first.
};

/// Opens the display, checks that the visual is 24-bit or 32-bit true color, and opens the input method.
Result<std::unique_ptr<Platform>> X11Platform::open() {
    // An X server resets when its last client leaves, and refuses connections for a short time while it resets.
    // Try again for up to 100 ms before the connection counts as failed.
    Display* display = XOpenDisplay(nullptr);
    for (int attempt = 0; display == nullptr && attempt < 5 && std::getenv("DISPLAY") != nullptr; ++attempt) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        display = XOpenDisplay(nullptr);
    }
    if (display == nullptr) {
        return fail(ErrorCode::unsupported, "Cannot open the X display. Set DISPLAY to an X server.");
    }
    const int screen = DefaultScreen(display);
    Visual* visual = DefaultVisual(display, screen);
    const int depth = DefaultDepth(display, screen);
    if ((depth != 24 && depth != 32) || visual->red_mask != 0xFF0000 || visual->green_mask != 0x00FF00 ||
        visual->blue_mask != 0x0000FF) {
        XCloseDisplay(display);
        return fail(ErrorCode::unsupported, "The X display does not use 24-bit RGB true color.");
    }
    std::array<int, 2> fds{};
    if (pipe(fds.data()) != 0) {
        XCloseDisplay(display);
        return fail(ErrorCode::io, std::string("Cannot make the wake pipe: ") + std::strerror(errno));
    }
    for (int fd : fds) {
        fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
        fcntl(fd, F_SETFD, FD_CLOEXEC);
    }
    auto p = std::unique_ptr<X11Platform>(new X11Platform(display, fds));
    p->visual_ = visual;
    p->depth_ = depth;
    p->gc_ = DefaultGC(display, screen);
    p->scale_ = read_scale(display);
    p->wm_delete_ = XInternAtom(display, "WM_DELETE_WINDOW", False);
    p->utf8_string_ = XInternAtom(display, "UTF8_STRING", False);
    p->net_wm_name_ = XInternAtom(display, "_NET_WM_NAME", False);
    p->clipboard_ = XInternAtom(display, "CLIPBOARD", False);
    p->targets_ = XInternAtom(display, "TARGETS", False);
    p->incr_ = XInternAtom(display, "INCR", False);
    p->clip_property_ = XInternAtom(display, "DC_UI_CLIPBOARD", False);
    p->dnd_ = {XInternAtom(display, "XdndAware", False),      XInternAtom(display, "XdndEnter", False),
               XInternAtom(display, "XdndPosition", False),   XInternAtom(display, "XdndStatus", False),
               XInternAtom(display, "XdndLeave", False),      XInternAtom(display, "XdndDrop", False),
               XInternAtom(display, "XdndFinished", False),   XInternAtom(display, "XdndSelection", False),
               XInternAtom(display, "XdndActionCopy", False), XInternAtom(display, "XdndTypeList", False),
               XInternAtom(display, "text/uri-list", False),  XInternAtom(display, "DC_UI_DROP", False)};
    // A hidden window owns the selection, so the clipboard works while any window, or none, is open.
    p->clip_window_ = XCreateSimpleWindow(display, RootWindow(display, screen), 0, 0, 1, 1, 0, 0, 0);
    // Send one key press for a held key, not a release and a press for each repeat.
    XkbSetDetectableAutoRepeat(display, True, nullptr);
    // The input method loads the compose table of the locale. When the app keeps the C locale, use the locale of
    // the user for the character type, as other toolkits do. An app that set a locale keeps it.
    const char* ctype = std::setlocale(LC_CTYPE, nullptr);
    if (ctype == nullptr || std::strcmp(ctype, "C") == 0 || std::strcmp(ctype, "POSIX") == 0) {
        std::setlocale(LC_CTYPE, "");
    }
    XSetLocaleModifiers("");
    p->im_ = XOpenIM(display, nullptr, nullptr, nullptr);
    if (p->im_ == nullptr) {
        // The input method of XMODIFIERS is not running. The local input method still does dead keys.
        XSetLocaleModifiers("@im=none");
        p->im_ = XOpenIM(display, nullptr, nullptr, nullptr);
    }
    if (p->im_ != nullptr) {
        XIMStyles* styles = nullptr;
        if (XGetIMValues(p->im_, XNQueryInputStyle, &styles, nullptr) == nullptr && styles != nullptr) {
            for (unsigned short i = 0; i < styles->count_styles; ++i) {
                if (styles->supported_styles[i] == (XIMPreeditCallbacks | XIMStatusNothing)) {
                    p->im_callbacks_ = true;
                }
            }
            XFree(styles);
        }
    }
    return std::unique_ptr<Platform>(std::move(p));
}

/// Makes and maps a window, and waits until the server shows it.
Result<std::unique_ptr<NativeWindow>> X11Platform::create_window(const WindowOptions& options, WindowEvents& events) {
    const int screen = DefaultScreen(display_);
    const auto w = static_cast<unsigned int>(physical(options.size.width, scale_));
    const auto h = static_cast<unsigned int>(physical(options.size.height, scale_));
    XSetWindowAttributes attrs{};
    attrs.background_pixmap = None;
    attrs.event_mask = ExposureMask | KeyPressMask | KeyReleaseMask | ButtonPressMask | ButtonReleaseMask |
                       PointerMotionMask | LeaveWindowMask | StructureNotifyMask | FocusChangeMask;
    const ::Window window = XCreateWindow(display_, RootWindow(display_, screen), 0, 0, w, h, 0, depth_, InputOutput,
                                          visual_, CWBackPixmap | CWEventMask, &attrs);
    if (window == None) {
        return fail(ErrorCode::io, "Cannot make an X window.");
    }
    Atom protocols[] = {wm_delete_};
    XSetWMProtocols(display_, window, protocols, 1);
    // Tell other programs that the window takes drags of files.
    const long xdnd_version = kXdndVersion;
    XChangeProperty(display_, window, dnd_.aware, XA_ATOM, 32, PropModeReplace,
                    reinterpret_cast<const unsigned char*>(&xdnd_version), 1);

    XSizeHints* hints = XAllocSizeHints();
    if (hints != nullptr) {
        hints->flags = PMinSize;
        hints->min_width = physical(options.min_size.width, scale_);
        hints->min_height = physical(options.min_size.height, scale_);
        if (!options.resizable) {
            hints->flags |= PMaxSize;
            hints->max_width = static_cast<int>(w);
            hints->max_height = static_cast<int>(h);
        }
        XSetWMNormalHints(display_, window, hints);
        XFree(hints);
    }
    // WM_CLASS agrees with StartupWMClass of the .desktop file, which tells the desktop the icon of the window.
    if (XClassHint* class_hint = XAllocClassHint(); class_hint != nullptr) {
        std::string app_id = program_app_id();
        class_hint->res_name = app_id.data();
        class_hint->res_class = app_id.data();
        XSetClassHint(display_, window, class_hint);
        XFree(class_hint);
    }

    auto native = std::make_unique<X11Window>(*this, window, nullptr, events, options.size, scale_);
    if (im_ != nullptr) {
        native->open_input_context(im_, im_callbacks_);
    }
    native->set_title(options.title);
#if defined(DC_UI_HAS_ACCESSKIT)
    native->start_access(events.access_channel());
#endif
    windows_.push_back(native.get());
    XMapWindow(display_, window);
    XFlush(display_);
    return std::unique_ptr<NativeWindow>(std::move(native));
}

/// Loads libGL.so.1 and the GLX functions once.
const Glx& X11Platform::glx() {
    if (glx_tried_) {
        return glx_;
    }
    glx_tried_ = true;
    glx_.library = dlopen("libGL.so.1", RTLD_LAZY | RTLD_LOCAL);
    if (glx_.library == nullptr) {
        return glx_;
    }
    glx_.choose_fb_config = symbol<Glx::ChooseFbConfig>(glx_.library, "glXChooseFBConfig");
    glx_.get_fb_config_attrib = symbol<Glx::GetFbConfigAttrib>(glx_.library, "glXGetFBConfigAttrib");
    glx_.get_proc_address = symbol<Glx::GetProcAddress>(glx_.library, "glXGetProcAddressARB");
    glx_.make_current = symbol<Glx::MakeCurrent>(glx_.library, "glXMakeCurrent");
    glx_.swap_buffers = symbol<Glx::SwapBuffers>(glx_.library, "glXSwapBuffers");
    glx_.destroy_context = symbol<Glx::DestroyContext>(glx_.library, "glXDestroyContext");
    if (glx_.get_proc_address != nullptr) {
        auto fn = glx_.get_proc_address(reinterpret_cast<const unsigned char*>("glXCreateContextAttribsARB"));
        static_assert(sizeof(fn) == sizeof(glx_.create_context_attribs));
        std::memcpy(&glx_.create_context_attribs, &fn, sizeof(fn));
    }
    return glx_;
}

/// Handles all X events in the queue and sends each to its window.
void X11Platform::drain() {
    while (XPending(display_) > 0) {
        XEvent event{};
        XNextEvent(display_, &event);
        if (XFilterEvent(&event, None) == True) {
            if (event.type == KeyPress) {
                for (X11Window* w : windows_) {
                    if (w->id() == event.xany.window) {
                        w->filtered_key(event);
                        break;
                    }
                }
            }
            continue;
        }
        if (event.xany.window == clip_window_) {
            if (event.type == SelectionRequest) {
                answer_selection_request(event.xselectionrequest);
            } else if (event.type == SelectionClear) {
                clip_text_.clear();
            }
            continue;
        }
        for (X11Window* w : windows_) {
            if (w->id() == event.xany.window) {
                w->handle(event);
                break;
            }
        }
    }
}

/// Takes the CLIPBOARD selection and keeps the text for the requests of other programs.
void X11Platform::set_clipboard_text(const std::string& text) {
    clip_text_ = text;
    XSetSelectionOwner(display_, clipboard_, clip_window_, CurrentTime);
    XFlush(display_);
}

/// Gives the text of the CLIPBOARD selection: the stored text when this program owns it, otherwise the answer of
/// the owner.
std::string X11Platform::clipboard_text() {
    const ::Window owner = XGetSelectionOwner(display_, clipboard_);
    if (owner == None) {
        return {};
    }
    if (owner == clip_window_) {
        return clip_text_;
    }
    if (auto text = convert_selection(utf8_string_)) {
        return *text;
    }
    return convert_selection(XA_STRING).value_or(std::string{});
}

/// Sends XConvertSelection and waits for the SelectionNotify event of the clipboard window. Other events stay in
/// the queue for the next drain.
std::optional<std::string> X11Platform::convert_selection(Atom target) {
    XDeleteProperty(display_, clip_window_, clip_property_);
    XConvertSelection(display_, clipboard_, target, clip_property_, clip_window_, CurrentTime);
    XFlush(display_);
    constexpr int wait_ms = 500;
    constexpr int step_ms = 10;
    XEvent event{};
    bool answered = false;
    for (int waited = 0; waited <= wait_ms; waited += step_ms) {
        if (XCheckTypedWindowEvent(display_, clip_window_, SelectionNotify, &event) == True) {
            answered = true;
            break;
        }
        pollfd fd{ConnectionNumber(display_), POLLIN, 0};
        poll(&fd, 1, step_ms);
    }
    if (!answered || event.xselection.property == None) {
        return std::nullopt;
    }
    Atom type = None;
    int format = 0;
    unsigned long count = 0;
    unsigned long remaining = 0;
    unsigned char* data = nullptr;
    // Read the whole property in one call: the length is in 32-bit units.
    const int status = XGetWindowProperty(display_, clip_window_, clip_property_, 0, 0x1FFFFFFF, True, AnyPropertyType,
                                          &type, &format, &count, &remaining, &data);
    if (status != Success || data == nullptr) {
        return std::nullopt;
    }
    std::optional<std::string> text;
    if (type == incr_) {
        // A very large selection comes in INCR parts. dc_ui does not read them, so the paste gives no text.
    } else if (type == utf8_string_ && format == 8) {
        text = std::string(reinterpret_cast<const char*>(data), count);
    } else if (type == XA_STRING && format == 8) {
        text = latin1_to_utf8(data, count);
    }
    XFree(data);
    return text;
}

/// Answers TARGETS with the list of targets, and UTF8_STRING or STRING with the text. Other targets, and text that
/// is too large for one request, get a refusal (property None).
void X11Platform::answer_selection_request(const XSelectionRequestEvent& request) {
    XSelectionEvent reply{};
    reply.type = SelectionNotify;
    reply.display = request.display;
    reply.requestor = request.requestor;
    reply.selection = request.selection;
    reply.target = request.target;
    reply.time = request.time;
    // Old clients send the property None and expect the target as the property.
    const Atom property = request.property == None ? request.target : request.property;
    reply.property = None;
    long max_bytes = XExtendedMaxRequestSize(display_);
    if (max_bytes == 0) {
        max_bytes = XMaxRequestSize(display_);
    }
    max_bytes = max_bytes * 4 - 1024;
    if (request.selection == clipboard_) {
        if (request.target == targets_) {
            const std::array<Atom, 3> list{targets_, utf8_string_, XA_STRING};
            XChangeProperty(display_, request.requestor, property, XA_ATOM, 32, PropModeReplace,
                            reinterpret_cast<const unsigned char*>(list.data()), static_cast<int>(list.size()));
            reply.property = property;
        } else if (request.target == utf8_string_ || request.target == XA_STRING) {
            const std::string data = request.target == XA_STRING ? utf8_to_latin1(clip_text_) : clip_text_;
            if (static_cast<long>(data.size()) <= max_bytes) {
                XChangeProperty(display_, request.requestor, property, request.target, 8, PropModeReplace,
                                reinterpret_cast<const unsigned char*>(data.data()), static_cast<int>(data.size()));
                reply.property = property;
            }
        }
    }
    XEvent out{};
    out.xselection = reply;
    XSendEvent(display_, request.requestor, False, NoEventMask, &out);
    XFlush(display_);
}

/// Waits on the X connection and the wake pipe with poll, then handles the events.
void X11Platform::wait(f64 timeout) {
    XFlush(display_);
    if (XPending(display_) == 0) {
        std::array<pollfd, 2> fds{};
        fds[0].fd = ConnectionNumber(display_);
        fds[0].events = POLLIN;
        fds[1].fd = pipe_[0];
        fds[1].events = POLLIN;
        const int ms = timeout < 0 ? -1 : static_cast<int>(std::ceil(timeout * 1000.0));
        if (poll(fds.data(), fds.size(), ms) > 0 && (fds[1].revents & POLLIN) != 0) {
            std::array<char, 64> sink{};
            while (read(pipe_[0], sink.data(), sink.size()) > 0) {
            }
        }
    }
    drain();
}

/// Tells the accessibility adapter where the window is on the screen, in physical pixels. X11 does not tell the
/// size of the frame of the window manager, so the outer bounds are the inner bounds.
void X11Window::report_bounds() {
#if defined(DC_UI_HAS_ACCESSKIT)
    if (!access_) {
        return;
    }
    Display* d = platform_.display();
    int x = 0;
    int y = 0;
    ::Window child = 0;
    if (XTranslateCoordinates(d, window_, DefaultRootWindow(d), 0, 0, &x, &y, &child) != 0) {
        const Rect inner{static_cast<f32>(x), static_cast<f32>(y), size_.width * scale_, size_.height * scale_};
        access_->set_window_bounds(inner, inner);
    }
#endif
}

/// Tells the accessibility adapter that the window got or lost the keyboard focus.
void X11Window::set_access_focus(bool focused) {
#if defined(DC_UI_HAS_ACCESSKIT)
    if (access_) {
        access_->set_focused(focused);
    }
#else
    (void)focused;
#endif
}

/// Frees the accessibility adapter, destroys the input context and the window, and removes the window from the
/// platform list.
X11Window::~X11Window() {
#if defined(DC_UI_HAS_ACCESSKIT)
    access_.reset();
#endif
    platform_.forget(this);
    if (ic_ != nullptr) {
        XDestroyIC(ic_);
    }
    XDestroyWindow(platform_.display(), window_);
    XFlush(platform_.display());
}

/// Sets _NET_WM_NAME as UTF-8 and WM_NAME for old window managers.
void X11Window::set_title(const std::string& title) {
    Display* d = platform_.display();
    XStoreName(d, window_, title.c_str());
    XChangeProperty(d, window_, platform_.net_wm_name_, platform_.utf8_string_, 8, PropModeReplace,
                    reinterpret_cast<const unsigned char*>(title.data()), static_cast<int>(title.size()));
}

/// Sends the request to the root window, as the Extended Window Manager Hints say.
void X11Window::change_state(const char* state, bool add) {
    Display* d = platform_.display();
    XEvent request{};
    request.xclient.type = ClientMessage;
    request.xclient.window = window_;
    request.xclient.message_type = XInternAtom(d, "_NET_WM_STATE", False);
    request.xclient.format = 32;
    request.xclient.data.l[0] = add ? 1 : 0;
    request.xclient.data.l[1] = static_cast<long>(XInternAtom(d, state, False));
    request.xclient.data.l[3] = 1;  // The request comes from a normal program.
    XSendEvent(d, DefaultRootWindow(d), False, SubstructureNotifyMask | SubstructureRedirectMask, &request);
}

/// A display for one program can have no window manager. Then there is one window, and it takes the full screen.
void X11Window::set_mode(WindowMode mode) {
    Display* d = platform_.display();
    const bool was_normal = mode_ == WindowMode::normal;
    mode_ = mode;
    Atom type = None;
    int format = 0;
    unsigned long count = 0;
    unsigned long rest = 0;
    unsigned char* data = nullptr;
    XGetWindowProperty(d, DefaultRootWindow(d), XInternAtom(d, "_NET_SUPPORTING_WM_CHECK", False), 0, 1, False,
                       XA_WINDOW, &type, &format, &count, &rest, &data);
    if (data != nullptr) {
        XFree(data);
    }
    if (type != None) {
        change_state("_NET_WM_STATE_FULLSCREEN", mode != WindowMode::normal);
        change_state("_NET_WM_STATE_ABOVE", mode == WindowMode::locked);
    } else if (mode != WindowMode::normal && was_normal) {
        normal_size_ = size_;
        const int screen = DefaultScreen(d);
        XMoveResizeWindow(d, window_, 0, 0, static_cast<unsigned int>(DisplayWidth(d, screen)),
                          static_cast<unsigned int>(DisplayHeight(d, screen)));
    } else if (mode == WindowMode::normal && !was_normal) {
        XResizeWindow(d, window_, static_cast<unsigned int>(std::lround(normal_size_.width * scale_)),
                      static_cast<unsigned int>(std::lround(normal_size_.height * scale_)));
    }
    if (mode == WindowMode::locked) {
        capture_keyboard();
    } else if (captured_) {
        XUngrabKeyboard(d, CurrentTime);
        captured_ = false;
    }
    XFlush(d);
}

/// The keys of the other windows of this program still go to those windows.
void X11Window::capture_keyboard() {
    if (mode_ == WindowMode::locked && !captured_) {
        captured_ =
            XGrabKeyboard(platform_.display(), window_, True, GrabModeAsync, GrabModeAsync, CurrentTime) == GrabSuccess;
    }
}

/// Copies the frame into a buffer that X owns for the call, and sends it with XPutImage.
void X11Window::present(const u32* pixels, int width, int height) {
    const auto count = static_cast<usize>(width) * static_cast<usize>(height);
    buffer_.assign(pixels, pixels + count);
    Display* d = platform_.display();
    XImage* image = XCreateImage(d, platform_.visual(), static_cast<unsigned int>(platform_.depth()), ZPixmap, 0,
                                 reinterpret_cast<char*>(buffer_.data()), static_cast<unsigned int>(width),
                                 static_cast<unsigned int>(height), 32, width * 4);
    if (image == nullptr) {
        return;
    }
    image->byte_order = LSBFirst;
    XPutImage(d, window_, platform_.gc(), image, 0, 0, 0, 0, static_cast<unsigned int>(width),
              static_cast<unsigned int>(height));
    image->data = nullptr;  // The buffer belongs to this window, not to the XImage.
    XDestroyImage(image);
    XFlush(d);
}

/// Finds a GLX frame buffer configuration with the visual of the window, and makes a 3.3 core context for it.
Result<std::unique_ptr<GlContext>> X11Window::create_gl_context() {
    const Glx& glx = platform_.glx();
    if (!glx.ok()) {
        return fail(ErrorCode::unsupported, "libGL.so.1 with GLX 1.4 and GLX_ARB_create_context is not available.");
    }
    Display* d = platform_.display();
    const int attribs[] = {Glx::x_renderable,
                           True,
                           Glx::drawable_type,
                           Glx::window_bit,
                           Glx::render_type,
                           Glx::rgba_bit,
                           Glx::double_buffer,
                           True,
                           Glx::red_size,
                           8,
                           Glx::green_size,
                           8,
                           Glx::blue_size,
                           8,
                           None};
    int count = 0;
    Glx::FbConfig* configs = glx.choose_fb_config(d, DefaultScreen(d), attribs, &count);
    Glx::FbConfig config = nullptr;
    const auto wanted = static_cast<int>(XVisualIDFromVisual(platform_.visual()));
    for (int i = 0; i < count; ++i) {
        int id = 0;
        if (glx.get_fb_config_attrib(d, configs[i], Glx::visual_id, &id) == 0 && id == wanted) {
            config = configs[i];
            break;
        }
    }
    if (configs != nullptr) {
        XFree(configs);
    }
    if (config == nullptr) {
        return fail(ErrorCode::unsupported, "No GLX configuration matches the visual of the window.");
    }

    const int context_attribs[] = {Glx::context_major,    3,   Glx::context_minor, 3, Glx::profile_mask,
                                   Glx::core_profile_bit, None};
    // A failed context request is an X error. Store it instead of stopping the program.
    XSync(d, False);
    g_x_error = 0;
    auto* const old_handler = XSetErrorHandler(&store_x_error);
    Glx::Context context = glx.create_context_attribs(d, config, nullptr, True, context_attribs);
    XSync(d, False);
    XSetErrorHandler(old_handler);
    if (context == nullptr || g_x_error != 0) {
        if (context != nullptr) {
            glx.destroy_context(d, context);
        }
        return fail(ErrorCode::unsupported, "The driver cannot make an OpenGL 3.3 core context.");
    }
    return std::unique_ptr<GlContext>(std::make_unique<GlxContext>(glx, d, window_, context));
}

/// Sends a pointer event with the position changed to logical pixels.
void X11Window::pointer(PointerType type, int x, int y, unsigned int state, PointerButton button, Point wheel) {
    PointerEvent e;
    e.type = type;
    e.position = {static_cast<f32>(x) / scale_, static_cast<f32>(y) / scale_};
    e.button = button;
    e.modifiers = map_modifiers(state);
    e.wheel = wheel;
    events_.on_pointer(e);
}

/// Makes the input context, with callbacks for the composed text when the input method has them.
void X11Window::open_input_context(XIM im, bool callbacks) {
    if (callbacks) {
        XICCallback start{reinterpret_cast<XPointer>(this), &X11Window::preedit_start};
        XIMCallback done{reinterpret_cast<XPointer>(this), &X11Window::preedit_done};
        XIMCallback draw{reinterpret_cast<XPointer>(this), &X11Window::preedit_draw};
        XIMCallback caret{reinterpret_cast<XPointer>(this), &X11Window::preedit_caret};
        XVaNestedList preedit =
            XVaCreateNestedList(0, XNPreeditStartCallback, &start, XNPreeditDoneCallback, &done, XNPreeditDrawCallback,
                                &draw, XNPreeditCaretCallback, &caret, nullptr);
        ic_ = XCreateIC(im, XNInputStyle, XIMPreeditCallbacks | XIMStatusNothing, XNClientWindow, window_,
                        XNFocusWindow, window_, XNPreeditAttributes, preedit, nullptr);
        XFree(preedit);
        callbacks_ = ic_ != nullptr;
    }
    if (ic_ == nullptr) {
        ic_ = XCreateIC(im, XNInputStyle, XIMPreeditNothing | XIMStatusNothing, XNClientWindow, window_, XNFocusWindow,
                        window_, nullptr);
    }
}

/// Gives the input context the focus only while the window has the focus and a widget takes text, so that the
/// input method does not take the keys of shortcuts.
void X11Window::update_ic_focus() {
    if (ic_ == nullptr) {
        return;
    }
    if (has_focus_ && text_active_) {
        XSetICFocus(ic_);
    } else {
        XUnsetICFocus(ic_);
    }
}

/// Turns text input on or off, and gives the caret to the input method for its candidate window.
void X11Window::set_text_input(bool active, Rect caret) {
    if (active != text_active_) {
        text_active_ = active;
        update_ic_focus();
        if (!active) {
            (void)code_point_.cancel();
        }
    }
    if (ic_ != nullptr && active) {
        XPoint spot{static_cast<short>(physical(caret.x, scale_)),
                    static_cast<short>(physical(caret.bottom(), scale_))};
        XVaNestedList attrs = XVaCreateNestedList(0, XNSpotLocation, &spot, nullptr);
        XSetICValues(ic_, XNPreeditAttributes, attrs, nullptr);
        XFree(attrs);
    }
}

/// Resets the input context, which drops its composed text, and forgets a pending dead key.
void X11Window::reset_composition() {
    (void)code_point_.cancel();
    preedit_.clear();
    preedit_caret_ = 0;
    dead_pending_ = false;
    if (ic_ != nullptr) {
        char* rest = Xutf8ResetIC(ic_);
        if (rest != nullptr) {
            XFree(rest);
        }
    }
}

/// Sends the composed text with the caret as a byte offset.
void X11Window::send_preedit() {
    CompositionEvent e;
    for (usize i = 0; i < preedit_.size(); ++i) {
        if (i == preedit_caret_) {
            e.caret = e.text.size();
        }
        append_utf8(e.text, preedit_[i]);
    }
    if (preedit_caret_ >= preedit_.size()) {
        e.caret = e.text.size();
    }
    events_.on_composition(e);
}

/// Runs the code point entry and sends its composition and its character.
bool X11Window::code_point(const KeyEvent& k) {
    const CodePointEntry::Step step = code_point_.key(k);
    if (!step.used) {
        return false;
    }
    if (step.has_composition) {
        events_.on_composition(step.composition);
    }
    if (!step.commit.empty()) {
        KeyEvent text;
        text.text = step.commit;
        events_.on_key(text);
    }
    return true;
}

/// Ends the composition of a dead key.
void X11Window::end_dead_key() {
    dead_pending_ = false;
    events_.on_composition(CompositionEvent{});
}

/// Shows the accent of a dead key, or a dot for the Compose key, while the local input method keeps the sequence.
/// An input method with callbacks shows its own composed text. The key press that the input method sends at the end
/// of the sequence ends the composition in handle.
void X11Window::filtered_key(XEvent& event) {
    if (callbacks_ || !text_active_) {
        return;
    }
    std::array<char, 16> text{};
    KeySym sym = NoSymbol;
    XLookupString(&event.xkey, text.data(), static_cast<int>(text.size()) - 1, &sym, nullptr);
    if (const char* accent = dead_key_accent(static_cast<u32>(sym))) {
        dead_pending_ = true;
        CompositionEvent e;
        e.text = accent;
        e.caret = e.text.size();
        events_.on_composition(e);
    }
}

/// Starts a composition. The composed text has no length limit.
int X11Window::preedit_start(XIC, XPointer client, XPointer) {
    X11Window* w = from(client);
    w->preedit_.clear();
    w->preedit_caret_ = 0;
    return -1;
}

/// Ends the composition.
void X11Window::preedit_done(XIM, XPointer client, XPointer) {
    X11Window* w = from(client);
    w->preedit_.clear();
    w->preedit_caret_ = 0;
    w->events_.on_composition(CompositionEvent{});
}

/// Replaces a part of the composed text, as the input method says, and sends the new text.
void X11Window::preedit_draw(XIM, XPointer client, XPointer data) {
    X11Window* w = from(client);
    const auto* d = reinterpret_cast<const XIMPreeditDrawCallbackStruct*>(data);
    if (d == nullptr) {
        return;
    }
    const usize first = std::min(static_cast<usize>(std::max(d->chg_first, 0)), w->preedit_.size());
    const usize length = std::min(static_cast<usize>(std::max(d->chg_length, 0)), w->preedit_.size() - first);
    // A text with no characters but with feedback changes only the look of the characters, which dc_ui ignores.
    const bool look_only = d->text != nullptr && d->text->encoding_is_wchar == 0 &&
                           d->text->string.multi_byte == nullptr && d->text->length > 0;
    if (!look_only) {
        w->preedit_.replace(first, length, ime_text(d->text));
    }
    w->preedit_caret_ = std::min(static_cast<usize>(std::max(d->caret, 0)), w->preedit_.size());
    w->send_preedit();
}

/// Moves the caret in the composed text and sends the text again.
void X11Window::preedit_caret(XIM, XPointer client, XPointer data) {
    X11Window* w = from(client);
    auto* c = reinterpret_cast<XIMPreeditCaretCallbackStruct*>(data);
    if (c == nullptr) {
        return;
    }
    usize caret = w->preedit_caret_;
    switch (c->direction) {
        case XIMAbsolutePosition: caret = static_cast<usize>(std::max(c->position, 0)); break;
        case XIMForwardChar: ++caret; break;
        case XIMBackwardChar: caret = caret > 0 ? caret - 1 : 0; break;
        case XIMLineStart: caret = 0; break;
        case XIMLineEnd: caret = w->preedit_.size(); break;
        default: break;
    }
    w->preedit_caret_ = std::min(caret, w->preedit_.size());
    c->position = static_cast<int>(w->preedit_caret_);
    w->send_preedit();
}

/// Sends an XDND client message to the source window of the drag. The first value is always this window.
void X11Window::send_dnd(Atom type, long l1, long l2, long l3, long l4) {
    Display* d = platform_.display();
    XEvent reply{};
    reply.xclient.type = ClientMessage;
    reply.xclient.display = d;
    reply.xclient.window = dnd_source_;
    reply.xclient.message_type = type;
    reply.xclient.format = 32;
    reply.xclient.data.l[0] = static_cast<long>(window_);
    reply.xclient.data.l[1] = l1;
    reply.xclient.data.l[2] = l2;
    reply.xclient.data.l[3] = l3;
    reply.xclient.data.l[4] = l4;
    XSendEvent(d, dnd_source_, False, NoEventMask, &reply);
    XFlush(d);
}

/// Handles the XDND client messages: enter reads the types, position asks the widgets and answers with a status,
/// leave ends the drag, and drop asks the source for the files.
void X11Window::handle_dnd(const XClientMessageEvent& message) {
    const DndAtoms& a = platform_.dnd();
    Display* d = platform_.display();
    const auto source = static_cast<::Window>(message.data.l[0]);
    if (message.message_type == a.enter) {
        dnd_source_ = source;
        dnd_entered_ = false;
        dnd_accept_ = false;
        dnd_files_ = false;
        const auto version = static_cast<unsigned long>(message.data.l[1]) >> 24;
        if (version > static_cast<unsigned long>(kXdndVersion)) {
            dnd_source_ = None;  // A newer protocol: ignore the drag, as the protocol asks.
            return;
        }
        if ((message.data.l[1] & 1) != 0) {
            // More than three types: read them from the XdndTypeList property of the source.
            Atom type = None;
            int format = 0;
            unsigned long count = 0;
            unsigned long after = 0;
            unsigned char* data = nullptr;
            if (XGetWindowProperty(d, source, a.type_list, 0, 1024, False, XA_ATOM, &type, &format, &count, &after,
                                   &data) == Success &&
                data != nullptr) {
                const auto* atoms = reinterpret_cast<const Atom*>(data);
                dnd_files_ = std::find(atoms, atoms + count, a.uri_list) != atoms + count;
            }
            if (data != nullptr) {
                XFree(data);
            }
        } else {
            for (int i = 2; i <= 4; ++i) {
                dnd_files_ = dnd_files_ || static_cast<Atom>(message.data.l[i]) == a.uri_list;
            }
        }
        return;
    }
    if (source != dnd_source_ || dnd_source_ == None) {
        return;
    }
    if (message.message_type == a.position) {
        const auto packed = static_cast<unsigned long>(message.data.l[2]);
        const int root_x = static_cast<int>((packed >> 16) & 0xFFFF);
        const int root_y = static_cast<int>(packed & 0xFFFF);
        int x = 0;
        int y = 0;
        ::Window child = None;
        XTranslateCoordinates(d, DefaultRootWindow(d), window_, root_x, root_y, &x, &y, &child);
        dnd_position_ = {static_cast<f32>(x) / scale_, static_cast<f32>(y) / scale_};
        if (dnd_files_) {
            FileDropEvent e;
            e.phase = dnd_entered_ ? DropPhase::move : DropPhase::enter;
            e.position = dnd_position_;
            dnd_accept_ = events_.on_file_drop(e);
            dnd_entered_ = true;
        }
        // Bit 1 asks for a position message on each move, so that the widget under the pointer can change.
        send_dnd(a.status, (dnd_accept_ ? 1 : 0) | 2, 0, 0, dnd_accept_ ? static_cast<long>(a.action_copy) : None);
        return;
    }
    if (message.message_type == a.leave) {
        if (dnd_entered_) {
            events_.on_file_drop(FileDropEvent{DropPhase::leave, dnd_position_, {}});
        }
        dnd_source_ = None;
        dnd_entered_ = false;
        return;
    }
    if (message.message_type == a.drop) {
        if (!dnd_accept_) {
            if (dnd_entered_) {
                events_.on_file_drop(FileDropEvent{DropPhase::leave, dnd_position_, {}});
            }
            send_dnd(a.finished, 0, None, 0, 0);
            dnd_source_ = None;
            dnd_entered_ = false;
            return;
        }
        // The answer comes as a SelectionNotify event, which finish_drop handles.
        const auto time = static_cast<Time>(message.data.l[2]);
        XConvertSelection(d, a.selection, a.uri_list, a.property, window_, time);
        XFlush(d);
    }
}

/// Reads the text/uri-list that the source put in the property, sends the drop and tells the source that it ended.
void X11Window::finish_drop(const XSelectionEvent& event) {
    if (dnd_source_ == None) {
        return;
    }
    const DndAtoms& a = platform_.dnd();
    Display* d = platform_.display();
    std::string list;
    if (event.property != None) {
        Atom type = None;
        int format = 0;
        unsigned long count = 0;
        unsigned long after = 0;
        unsigned char* data = nullptr;
        // Up to 4 MB of URIs: many thousand files.
        if (XGetWindowProperty(d, window_, event.property, 0, 1L << 20, True, AnyPropertyType, &type, &format, &count,
                               &after, &data) == Success &&
            data != nullptr && format == 8) {
            list.assign(reinterpret_cast<const char*>(data), count);
        }
        if (data != nullptr) {
            XFree(data);
        }
    }
    FileDropEvent e;
    e.phase = DropPhase::drop;
    e.position = dnd_position_;
    e.files = paths_from_uri_list(list);
    const bool done = !e.files.empty() && events_.on_file_drop(e);
    if (e.files.empty()) {
        events_.on_file_drop(FileDropEvent{DropPhase::leave, dnd_position_, {}});
    }
    send_dnd(a.finished, done ? 1 : 0, done ? static_cast<long>(a.action_copy) : None, 0, 0);
    dnd_source_ = None;
    dnd_entered_ = false;
}

/// Changes one X event to dc_ui events.
void X11Window::handle(XEvent& event) {
    switch (event.type) {
        case Expose:
            if (event.xexpose.count == 0) {
                events_.on_expose();
            }
            break;
        case ConfigureNotify: {
            const Size s{static_cast<f32>(event.xconfigure.width) / scale_,
                         static_cast<f32>(event.xconfigure.height) / scale_};
            if (!(s == size_)) {
                size_ = s;
                events_.on_resize(size_, scale_);
            }
            report_bounds();
            break;
        }
        case ClientMessage:
            if (event.xclient.message_type == platform_.dnd().enter ||
                event.xclient.message_type == platform_.dnd().position ||
                event.xclient.message_type == platform_.dnd().leave ||
                event.xclient.message_type == platform_.dnd().drop) {
                handle_dnd(event.xclient);
            } else if (static_cast<Atom>(event.xclient.data.l[0]) == platform_.delete_atom()) {
                events_.on_close_request();
            }
            break;
        case SelectionNotify:
            if (event.xselection.selection == platform_.dnd().selection) {
                finish_drop(event.xselection);
            }
            break;
        case MapNotify: capture_keyboard(); break;
        case FocusIn:
            has_focus_ = true;
            capture_keyboard();
            update_ic_focus();
            set_access_focus(true);
            break;
        case FocusOut:
            if (captured_ && event.xfocus.mode != NotifyUngrab) {
                break;  // The keys still come to this window.
            }
            if (code_point_.active() || dead_pending_) {
                (void)code_point_.cancel();
                dead_pending_ = false;
                events_.on_composition(CompositionEvent{});
            }
            has_focus_ = false;
            update_ic_focus();
            set_access_focus(false);
            break;
        case MotionNotify: pointer(PointerType::move, event.xmotion.x, event.xmotion.y, event.xmotion.state); break;
        case LeaveNotify:
            pointer(PointerType::leave, event.xcrossing.x, event.xcrossing.y, event.xcrossing.state);
            break;
        case ButtonPress:
        case ButtonRelease: {
            const XButtonEvent& b = event.xbutton;
            capture_keyboard();
            if (b.button >= 4 && b.button <= 7) {
                // Buttons 4 to 7 are the wheel. Send one wheel event for each press.
                if (event.type == ButtonPress) {
                    const Point wheel = b.button == 4   ? Point{0, -1}
                                        : b.button == 5 ? Point{0, 1}
                                        : b.button == 6 ? Point{-1, 0}
                                                        : Point{1, 0};
                    pointer(PointerType::wheel, b.x, b.y, b.state, PointerButton::none, wheel);
                }
                break;
            }
            pointer(event.type == ButtonPress ? PointerType::down : PointerType::up, b.x, b.y, b.state,
                    map_button(b.button));
            break;
        }
        case KeyPress:
        case KeyRelease: {
            KeyEvent k;
            k.type = event.type == KeyPress ? KeyType::down : KeyType::up;
            k.modifiers = map_modifiers(event.xkey.state);
            KeySym sym = NoSymbol;
            if (event.type == KeyPress) {
                std::array<char, 64> text{};
                int n = 0;
                if (ic_ != nullptr) {
                    Status status = 0;
                    n = Xutf8LookupString(ic_, &event.xkey, text.data(), static_cast<int>(text.size()) - 1, &sym,
                                          &status);
                    if (status != XLookupChars && status != XLookupBoth) {
                        n = 0;
                    }
                    if (status != XLookupKeySym && status != XLookupBoth) {
                        sym = XLookupKeysym(&event.xkey, 0);
                    }
                } else {
                    n = XLookupString(&event.xkey, text.data(), static_cast<int>(text.size()) - 1, &sym, nullptr);
                }
                // Keep printable text only. Control characters come from keys such as Tab and Enter.
                if (n > 0 && static_cast<unsigned char>(text[0]) >= 0x20 && text[0] != 0x7F) {
                    k.text.assign(text.data(), static_cast<usize>(n));
                }
            } else {
                sym = XLookupKeysym(&event.xkey, 0);
            }
            k.key = map_key(sym);
            // A key after a dead key ends the composition of the accent. The key gives the composed letter, or
            // the input method gives it in a key press of its own.
            if (event.type == KeyPress && dead_pending_ && (!k.text.empty() || IsModifierKey(sym) == 0)) {
                end_dead_key();
            }
            // The key without modifiers gives the character for shortcuts. Latin key symbols are ASCII values.
            const KeySym plain = XLookupKeysym(&event.xkey, 0);
            if ((plain >= XK_a && plain <= XK_z) || (plain >= XK_0 && plain <= XK_9)) {
                k.character = static_cast<char>(plain);
            }
            if (text_active_ && preedit_.empty() && code_point(k)) {
                break;
            }
            events_.on_key(k);
            break;
        }
        default: break;
    }
}

}  // namespace

/// Connects to the X server.
Result<std::unique_ptr<Platform>> make_x11_platform() {
    return X11Platform::open();
}

}  // namespace dc::ui::detail
