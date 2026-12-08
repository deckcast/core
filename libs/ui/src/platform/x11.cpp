// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The X11 backend. It uses Xlib, an input method for UTF-8 text, and XPutImage to show the frames.

// The dc_ui headers come first, because Xlib defines macros such as None, Status and Success.
#include "platform.hpp"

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
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

namespace dc::ui::detail {

namespace {

/// Reads the Xft.dpi resource and gives the scale for it: 96 dpi is 1. Gives 1 when the resource is not set.
float read_scale(Display* display) {
    const char* resources = XResourceManagerString(display);
    if (resources == nullptr) {
        return 1.0f;
    }
    XrmInitialize();
    XrmDatabase db = XrmGetStringDatabase(resources);
    if (db == nullptr) {
        return 1.0f;
    }
    float scale = 1.0f;
    char* type = nullptr;
    XrmValue value{};
    if (XrmGetResource(db, "Xft.dpi", "Xft.Dpi", &type, &value) == True && value.addr != nullptr) {
        const double dpi = std::strtod(value.addr, nullptr);
        if (dpi > 0) {
            // Round to a quarter, so that 1.25, 1.5 and 2 stay exact.
            scale = static_cast<float>(std::round(dpi / 96.0 * 4.0) / 4.0);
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
std::uint8_t map_modifiers(unsigned int state) {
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
    return static_cast<std::uint8_t>(m);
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
int physical(float logical, float scale) {
    return std::max(1, static_cast<int>(std::lround(logical * scale)));
}

class X11Platform;

/// An X11 window.
class X11Window final : public NativeWindow {
public:
    /// Stores the window and its connection.
    X11Window(X11Platform& platform, ::Window window, XIC ic, WindowEvents& events, Size size, float scale)
        : platform_(platform), window_(window), ic_(ic), events_(events), size_(size), scale_(scale) {}

    /// Destroys the input context and the window.
    ~X11Window() override;

    /// Gives the size of the content area in logical pixels.
    [[nodiscard]] Size size() const override { return size_; }

    /// Gives the scale.
    [[nodiscard]] float scale() const override { return scale_; }

    /// Sets the window title as UTF-8 and as the old string property.
    void set_title(const std::string& title) override;

    /// Copies the frame into an XImage and sends it to the server.
    void present(const std::uint32_t* pixels, int width, int height) override;

    /// Makes a GLX context with OpenGL 3.3 core for the window.
    Result<std::unique_ptr<GlContext>> create_gl_context() override;

    /// Handles one X event for this window.
    void handle(XEvent& event);

    /// Gives the X window id.
    [[nodiscard]] ::Window id() const noexcept { return window_; }

private:
    /// Sends a pointer event at a physical position.
    void pointer(PointerType type, int x, int y, unsigned int state, PointerButton button = PointerButton::none,
                 Point wheel = {});

    X11Platform& platform_;
    ::Window window_;
    XIC ic_;
    WindowEvents& events_;
    Size size_;
    float scale_;
    std::vector<std::uint32_t> buffer_;
};

/// Converts Latin-1 text, the encoding of the STRING target, to UTF-8.
std::string latin1_to_utf8(const unsigned char* data, std::size_t size) {
    std::string out;
    out.reserve(size);
    for (std::size_t i = 0; i < size; ++i) {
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
    for (std::size_t i = 0; i < text.size();) {
        const auto c = static_cast<unsigned char>(text[i]);
        if (c < 0x80) {
            out += static_cast<char>(c);
            ++i;
            continue;
        }
        std::size_t len = 1;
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

    /// Gives "x11".
    [[nodiscard]] const char* name() const noexcept override { return "x11"; }

    /// Makes an X window with the WM_DELETE_WINDOW protocol, size hints and an input context.
    Result<std::unique_ptr<NativeWindow>> create_window(const WindowOptions& options, WindowEvents& events) override;

    /// Waits for X events or a wake, then handles all X events in the queue.
    void wait(double timeout) override;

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
    Atom wm_delete_{None};
    Atom utf8_string_{None};
    Atom net_wm_name_{None};
    Atom clipboard_{None};
    Atom targets_{None};
    Atom incr_{None};
    Atom clip_property_{None};
    ::Window clip_window_{None};
    std::string clip_text_;
    Visual* visual_{nullptr};
    int depth_{0};
    GC gc_{nullptr};
    float scale_{1};
    std::vector<X11Window*> windows_;
    Glx glx_;
    bool glx_tried_{false};

    friend class X11Window;
};

/// Opens the display, checks that the visual is 24-bit or 32-bit true color, and opens the input method.
Result<std::unique_ptr<Platform>> X11Platform::open() {
    Display* display = XOpenDisplay(nullptr);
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
    // A hidden window owns the selection, so the clipboard works while any window, or none, is open.
    p->clip_window_ = XCreateSimpleWindow(display, RootWindow(display, screen), 0, 0, 1, 1, 0, 0, 0);
    // Send one key press for a held key, not a release and a press for each repeat.
    XkbSetDetectableAutoRepeat(display, True, nullptr);
    XSetLocaleModifiers("");
    p->im_ = XOpenIM(display, nullptr, nullptr, nullptr);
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

    XIC ic = nullptr;
    if (im_ != nullptr) {
        ic = XCreateIC(im_, XNInputStyle, XIMPreeditNothing | XIMStatusNothing, XNClientWindow, window, XNFocusWindow,
                       window, nullptr);
    }
    auto native = std::make_unique<X11Window>(*this, window, ic, events, options.size, scale_);
    native->set_title(options.title);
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
void X11Platform::wait(double timeout) {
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

/// Destroys the input context and the window, and removes the window from the platform list.
X11Window::~X11Window() {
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

/// Copies the frame into a buffer that X owns for the call, and sends it with XPutImage.
void X11Window::present(const std::uint32_t* pixels, int width, int height) {
    const auto count = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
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
    e.position = {static_cast<float>(x) / scale_, static_cast<float>(y) / scale_};
    e.button = button;
    e.modifiers = map_modifiers(state);
    e.wheel = wheel;
    events_.on_pointer(e);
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
            const Size s{static_cast<float>(event.xconfigure.width) / scale_,
                         static_cast<float>(event.xconfigure.height) / scale_};
            if (!(s == size_)) {
                size_ = s;
                events_.on_resize(size_, scale_);
            }
            break;
        }
        case ClientMessage:
            if (static_cast<Atom>(event.xclient.data.l[0]) == platform_.delete_atom()) {
                events_.on_close_request();
            }
            break;
        case FocusIn:
            if (ic_ != nullptr) {
                XSetICFocus(ic_);
            }
            break;
        case FocusOut:
            if (ic_ != nullptr) {
                XUnsetICFocus(ic_);
            }
            break;
        case MotionNotify: pointer(PointerType::move, event.xmotion.x, event.xmotion.y, event.xmotion.state); break;
        case LeaveNotify:
            pointer(PointerType::leave, event.xcrossing.x, event.xcrossing.y, event.xcrossing.state);
            break;
        case ButtonPress:
        case ButtonRelease: {
            const XButtonEvent& b = event.xbutton;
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
                    k.text.assign(text.data(), static_cast<std::size_t>(n));
                }
            } else {
                sym = XLookupKeysym(&event.xkey, 0);
            }
            k.key = map_key(sym);
            // The key without modifiers gives the character for shortcuts. Latin key symbols are ASCII values.
            const KeySym plain = XLookupKeysym(&event.xkey, 0);
            if ((plain >= XK_a && plain <= XK_z) || (plain >= XK_0 && plain <= XK_9)) {
                k.character = static_cast<char>(plain);
            }
            events_.on_key(k);
            break;
        }
        default: break;
    }
}

}  // namespace

/// Connects to the X server.
Result<std::unique_ptr<Platform>> make_platform() {
    return X11Platform::open();
}

}  // namespace dc::ui::detail
