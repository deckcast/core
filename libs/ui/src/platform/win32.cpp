// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The Win32 backend. It uses per-monitor DPI awareness where Windows has it, SetDIBitsToDevice to show the frames of
// the CPU renderer, and WGL for the OpenGL contexts of the GPU renderer. The functions that only new Windows versions
// have are loaded at run time, so the same build runs on old versions too.

// The dc_ui headers come first, because windows.h defines many macros.
#include <deckcast/base/types.hpp>

#include "code_point_entry.hpp"
#include "platform.hpp"
#include "system_keys.hpp"
#include "win32_file_dialog.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <windowsx.h>
// imm.h and shellapi.h need the types of windows.h.
#include <imm.h>
#include <shellapi.h>

#if defined(DC_UI_HAS_ACCESSKIT)
#include "accesskit_bridge.hpp"
#endif

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <thread>

namespace dc::ui::detail {

namespace {

/// The name of the window class.
constexpr wchar_t class_name[] = L"DeckCastWindow";
/// WM_DPICHANGED, which old SDKs do not define.
constexpr UINT msg_dpi_changed = 0x02E0;
/// WM_MOUSEHWHEEL, which old SDKs do not define.
constexpr UINT msg_mouse_hwheel = 0x020E;

/// Loads a function from a module, or gives nullptr when the module does not have it.
template <class F>
F load(const wchar_t* module, const char* name) {
    HMODULE m = GetModuleHandleW(module);
    if (m == nullptr) {
        return nullptr;
    }
    FARPROC proc = GetProcAddress(m, name);
    F fn = nullptr;
    static_assert(sizeof(fn) == sizeof(proc));
    std::memcpy(&fn, &proc, sizeof(fn));
    return fn;
}

/// The attribute of DwmSetWindowAttribute for a dark title bar. Old SDKs do not define it.
constexpr DWORD dwm_dark_frame = 20;
using DwmSetWindowAttributeFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);

/// Gives DwmSetWindowAttribute, or nullptr on a Windows version with no dwmapi.dll. The library stays loaded.
DwmSetWindowAttributeFn dwm_set_attribute() {
    static const auto fn = LoadLibraryW(L"dwmapi.dll") != nullptr
                               ? load<DwmSetWindowAttributeFn>(L"dwmapi.dll", "DwmSetWindowAttribute")
                               : nullptr;
    return fn;
}

/// Reads the app mode of the user from "Settings, Personalization, Colors". Gives no value before Windows 10 1607,
/// which has no such setting.
std::optional<Mode> read_system_mode() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", 0,
                      KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) {
        return std::nullopt;
    }
    DWORD light = 0;
    DWORD size = sizeof(light);
    DWORD type = 0;
    const LSTATUS read =
        RegQueryValueExW(key, L"AppsUseLightTheme", nullptr, &type, reinterpret_cast<BYTE*>(&light), &size);
    RegCloseKey(key);
    if (read != ERROR_SUCCESS || type != REG_DWORD) {
        return std::nullopt;
    }
    return light != 0 ? Mode::light : Mode::dark;
}

using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
using CreateContextAttribsFn = HGLRC(WINAPI*)(HDC, HGLRC, const int*);

// The WGL_ARB_create_context constants.
constexpr int wgl_context_major = 0x2091;
constexpr int wgl_context_minor = 0x2092;
constexpr int wgl_profile_mask = 0x9126;
constexpr int wgl_core_profile_bit = 0x1;

/// A WGL context for a window. The window class has CS_OWNDC, so the device context stays valid.
class WglContext final : public GlContext {
public:
    /// Stores the window, its device context and the GL context.
    WglContext(HWND hwnd, HDC dc, HGLRC rc) : hwnd_(hwnd), dc_(dc), rc_(rc) {}

    /// Releases and deletes the GL context.
    ~WglContext() override {
        if (wglGetCurrentContext() == rc_) {
            wglMakeCurrent(nullptr, nullptr);
        }
        wglDeleteContext(rc_);
        ReleaseDC(hwnd_, dc_);
    }

    /// Makes the context current on the device context of the window.
    bool make_current() override { return wglGetCurrentContext() == rc_ || wglMakeCurrent(dc_, rc_) != FALSE; }

    /// Shows the back buffer.
    void swap_buffers() override { SwapBuffers(dc_); }

    /// Gives a GL function: wglGetProcAddress for GL 1.2 and later, and opengl32.dll for GL 1.1.
    void* proc_address(const char* name) override {
        PROC p = wglGetProcAddress(name);
        const auto value = reinterpret_cast<INT_PTR>(p);
        if (value == 0 || value == 1 || value == 2 || value == 3 || value == -1) {
            p = GetProcAddress(GetModuleHandleW(L"opengl32.dll"), name);
        }
        void* out = nullptr;
        static_assert(sizeof(out) == sizeof(p));
        std::memcpy(&out, &p, sizeof(out));
        return out;
    }

    /// Gives the device context, which ThorVG uses with wglMakeCurrent.
    [[nodiscard]] void* tvg_surface() const override { return dc_; }

    /// Gives the GL context.
    [[nodiscard]] void* tvg_context() const override { return rc_; }

private:
    HWND hwnd_;
    HDC dc_;
    HGLRC rc_;
};
using AdjustWindowRectExForDpiFn = BOOL(WINAPI*)(LPRECT, DWORD, BOOL, DWORD, UINT);
using SetProcessDpiAwarenessContextFn = BOOL(WINAPI*)(HANDLE);
using SetProcessDpiAwareFn = BOOL(WINAPI*)();

/// The DPI functions of user32, loaded once.
struct DpiApi {
    GetDpiForWindowFn get_dpi_for_window{load<GetDpiForWindowFn>(L"user32.dll", "GetDpiForWindow")};
    AdjustWindowRectExForDpiFn adjust_for_dpi{
        load<AdjustWindowRectExForDpiFn>(L"user32.dll", "AdjustWindowRectExForDpi")};
};

/// Gives the DPI functions.
const DpiApi& dpi_api() {
    static const DpiApi api;
    return api;
}

/// Makes the process DPI aware: per monitor on Windows 10, or for the system on Vista and later.
void make_dpi_aware() {
    if (auto set_context = load<SetProcessDpiAwarenessContextFn>(L"user32.dll", "SetProcessDpiAwarenessContext")) {
        // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 is the handle value -4.
        if (set_context(reinterpret_cast<HANDLE>(static_cast<INT_PTR>(-4))) != FALSE) {
            return;
        }
    }
    if (auto set_aware = load<SetProcessDpiAwareFn>(L"user32.dll", "SetProcessDPIAware")) {
        set_aware();
    }
}

/// Gives the DPI of a window, or of the screen on old Windows versions.
UINT window_dpi(HWND hwnd) {
    if (dpi_api().get_dpi_for_window != nullptr) {
        return dpi_api().get_dpi_for_window(hwnd);
    }
    HDC dc = GetDC(nullptr);
    const int dpi = GetDeviceCaps(dc, LOGPIXELSX);
    ReleaseDC(nullptr, dc);
    return dpi > 0 ? static_cast<UINT>(dpi) : 96u;
}

/// Gives the outer window size for a client size in physical pixels.
SIZE outer_size(int width, int height, DWORD style, UINT dpi) {
    RECT r{0, 0, width, height};
    if (dpi_api().adjust_for_dpi != nullptr) {
        dpi_api().adjust_for_dpi(&r, style, FALSE, 0, dpi);
    } else {
        AdjustWindowRectEx(&r, style, FALSE, 0);
    }
    return SIZE{r.right - r.left, r.bottom - r.top};
}

/// Changes UTF-8 to UTF-16.
std::wstring widen(const std::string& text) {
    if (text.empty()) {
        return {};
    }
    const int n = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring wide(static_cast<usize>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), n);
    return wide;
}

/// Changes UTF-16 to UTF-8.
std::string narrow(const wchar_t* text, int length) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, text, length, nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<usize>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, length, out.data(), n, nullptr, nullptr);
    return out;
}

/// Gives the modifier keys that are held now.
u8 current_modifiers() {
    unsigned int m = mod_none;
    if (GetKeyState(VK_SHIFT) < 0) {
        m |= mod_shift;
    }
    if (GetKeyState(VK_CONTROL) < 0) {
        m |= mod_control;
    }
    if (GetKeyState(VK_MENU) < 0) {
        m |= mod_alt;
    }
    if (GetKeyState(VK_LWIN) < 0 || GetKeyState(VK_RWIN) < 0) {
        m |= mod_super;
    }
    return static_cast<u8>(m);
}

/// Changes a virtual-key code to a Key.
Key map_key(WPARAM vk) {
    switch (vk) {
        case VK_TAB: return Key::tab;
        case VK_RETURN: return Key::enter;
        case VK_SPACE: return Key::space;
        case VK_ESCAPE: return Key::escape;
        case VK_LEFT: return Key::left;
        case VK_RIGHT: return Key::right;
        case VK_UP: return Key::up;
        case VK_DOWN: return Key::down;
        case VK_HOME: return Key::home;
        case VK_END: return Key::end;
        case VK_PRIOR: return Key::page_up;
        case VK_NEXT: return Key::page_down;
        case VK_BACK: return Key::backspace;
        case VK_DELETE: return Key::del;
        case VK_F10: return Key::f10;
        case VK_APPS: return Key::menu;
        default: return Key::other;
    }
}

/// Stops the system keys, for example Alt+Tab and the Windows key, while the object exists. Windows removes a hook
/// that answers too slowly, so the hook has its own thread and a slow frame does not open the lock. Ctrl+Alt+Del
/// cannot be stopped, and Windows+L can need a policy. See docs/kiosk.md.
class KeyboardCapture {
public:
    /// Starts the thread and waits until the hook is active.
    KeyboardCapture() {
        std::promise<DWORD> ready;
        auto id = ready.get_future();
        thread_ = std::thread([&ready] { run(ready); });
        thread_id_ = id.get();
    }

    /// Removes the hook and stops the thread.
    ~KeyboardCapture() {
        PostThreadMessageW(thread_id_, WM_QUIT, 0, 0);
        thread_.join();
    }

    KeyboardCapture(const KeyboardCapture&) = delete;
    KeyboardCapture& operator=(const KeyboardCapture&) = delete;

private:
    /// Sets the hook and runs the message loop that a low-level hook needs.
    /// @param ready Gets the id of the thread when the hook is active and the thread can receive WM_QUIT.
    static void run(std::promise<DWORD>& ready) {
        MSG msg;
        PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);  // Makes the message queue.
        HHOOK hook = SetWindowsHookExW(WH_KEYBOARD_LL, filter, GetModuleHandleW(nullptr), 0);
        ready.set_value(GetCurrentThreadId());  // The constructor returns now, so "ready" is not valid after this line.
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        }
        if (hook != nullptr) {
            UnhookWindowsHookEx(hook);
        }
    }

    /// Stops a system key when it goes down. A key that goes up always continues, so that no key stays down.
    static LRESULT CALLBACK filter(int code, WPARAM wparam, LPARAM lparam) {
        if (code == HC_ACTION && (wparam == WM_KEYDOWN || wparam == WM_SYSKEYDOWN)) {
            const auto& key = *reinterpret_cast<const KBDLLHOOKSTRUCT*>(lparam);
            const HeldKeys held{.alt = (key.flags & LLKHF_ALTDOWN) != 0,
                                .ctrl = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0};
            if (is_windows_system_key(key.vkCode, held)) {
                return 1;
            }
        }
        return CallNextHookEx(nullptr, code, wparam, lparam);
    }

    std::thread thread_;
    DWORD thread_id_{0};
};

/// A Win32 window.
class Win32Window final : public NativeWindow {
public:
    /// Stores the receiver, the platform and the options.
    Win32Window(WindowEvents& events, const Platform& platform, const WindowOptions& options)
        : events_(events), platform_(platform), size_(options.size), min_size_(options.min_size) {}

    /// Frees the accessibility adapter and destroys the window.
    ~Win32Window() override {
#if defined(DC_UI_HAS_ACCESSKIT)
        access_.reset();  // The adapter removes its subclass before the window goes.
#endif
        if (hwnd_ != nullptr) {
            SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0);
            DestroyWindow(hwnd_);
        }
    }

    /// Makes the window, sizes it for its DPI and shows it.
    bool create(HINSTANCE instance, const WindowOptions& options);

    /// Gives the size of the content area in logical pixels.
    [[nodiscard]] Size size() const override { return size_; }

    /// Gives the scale.
    [[nodiscard]] f32 scale() const override { return scale_; }

    /// Sets the window title.
    void set_title(const std::string& title) override { SetWindowTextW(hwnd_, widen(title).c_str()); }

    /// Makes the title bar dark or light. Windows before 10 20H1 keeps its light title bar.
    void set_frame_mode(Mode mode) override;

    /// Removes the frame of the window and covers the monitor, or gives the old frame and place back.
    void set_mode(WindowMode mode) override;

    /// Copies the frame to the window with SetDIBitsToDevice.
    void present(const u32* pixels, int width, int height) override;

    /// Turns the input method on or off and moves its windows to the caret.
    void set_text_input(bool active, Rect caret) override;

    /// Drops the composed text of the input method and forgets a pending dead key.
    void reset_composition() override;

#if defined(DC_UI_HAS_ACCESSKIT)
    /// Sends the tree or its changes to UI Automation.
    void update_access(const AccessUpdate& update) override {
        if (access_) {
            access_->update(update, scale_);
        }
    }
#endif

    /// Shows the common item dialog over this window. It returns when the dialog closes.
    void show_file_dialog(const FileDialogOptions& options, std::function<void(FileDialogResult)> done) override {
        done(show_win32_file_dialog(hwnd_, options));
    }

    /// Sets a double-buffered pixel format and makes an OpenGL 3.3 core context with WGL_ARB_create_context.
    Result<std::unique_ptr<GlContext>> create_gl_context() override;

    /// Receives the messages of all DeckCast windows and sends them to their Win32Window.
    static LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);

private:
    /// Handles one message for this window.
    LRESULT handle(UINT msg, WPARAM wparam, LPARAM lparam);
    /// Gives the files of a WM_DROPFILES message to the widgets, and frees the drop.
    void drop_files(HDROP drop);

    /// Sends a pointer event at a client position in physical pixels.
    void pointer(PointerType type, int x, int y, PointerButton button = PointerButton::none, Point wheel = {});

    /// Stores the size of the client area and tells the receiver.
    void update_size();

    /// Puts the composition window and the candidate window of the input method at the caret.
    void place_ime();

    /// Handles WM_IME_COMPOSITION: sends the final text and the composed text.
    void ime_composition(LPARAM changes);

    /// Ends the composition of a dead key, when one is shown.
    void end_dead_key();

    /// Handles the keys of a code point entry: Alt and the + key of the number pad start it, hexadecimal digits add
    /// to it, and Alt going up puts the character in. Gives true when the entry used the key.
    bool alt_code_key(UINT msg, WPARAM key);

    /// Tells if a key is a number pad key that is held with Alt, which Windows uses for a decimal Alt code. The
    /// widgets do not get these keys, because with Num Lock off they are arrow keys.
    [[nodiscard]] static bool alt_numpad_key(UINT msg, WPARAM key, LPARAM flags) noexcept;

    /// Sends the composition and the text of a step of the code point entry.
    void apply(const CodePointEntry::Step& step);

    /// Puts the window over the full monitor that it is on, in front of all others when the mode is locked.
    void cover_monitor();

    HWND hwnd_{nullptr};
    std::unique_ptr<KeyboardCapture> capture_;  ///< Stops the system keys while the mode is locked.
#if defined(DC_UI_HAS_ACCESSKIT)
    std::unique_ptr<AccessKitAdapter> access_;
#endif
    DWORD style_{0};
    DWORD normal_style_{0};           ///< The style for WindowMode::normal.
    WINDOWPLACEMENT normal_place_{};  ///< The place before the window covered the monitor.
    WindowMode mode_{WindowMode::normal};
    WindowEvents& events_;
    const Platform& platform_;
    Size size_;
    Size min_size_;
    f32 scale_{1};
    bool tracking_{false};
    bool ready_{false};
    wchar_t high_surrogate_{0};
    Rect caret_{};
    bool text_active_{false};
    bool dead_pending_{false};
    bool swallow_char_{false};
    CodePointEntry code_point_;
};

/// Makes the window at the default place, sizes it for the DPI of its monitor, and shows it.
bool Win32Window::create(HINSTANCE instance, const WindowOptions& options) {
    style_ = WS_OVERLAPPEDWINDOW;
    if (!options.resizable) {
        style_ &= ~static_cast<DWORD>(WS_THICKFRAME | WS_MAXIMIZEBOX);
    }
    normal_style_ = style_;
    const std::wstring title = widen(options.title);
    hwnd_ = CreateWindowExW(0, class_name, title.c_str(), style_, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
                            CW_USEDEFAULT, nullptr, nullptr, instance, this);
    if (hwnd_ == nullptr) {
        return false;
    }
    const UINT dpi = window_dpi(hwnd_);
    scale_ = static_cast<f32>(dpi) / 96.0f;
    const SIZE outer = outer_size(static_cast<int>(std::lround(options.size.width * scale_)),
                                  static_cast<int>(std::lround(options.size.height * scale_)), style_, dpi);
    SetWindowPos(hwnd_, nullptr, 0, 0, outer.cx, outer.cy, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    ready_ = true;
    update_size();
    // The input method is off until a widget that takes text has the focus, so that it does not take the keys of
    // shortcuts.
    ImmAssociateContextEx(hwnd_, nullptr, 0);
    // Take files that the user drags from Explorer. WM_DROPFILES gives them on the drop.
    DragAcceptFiles(hwnd_, TRUE);
#if defined(DC_UI_HAS_ACCESSKIT)
    // The UI Automation adapter subclasses the window, so it must come before the window is shown.
    if (auto channel = events_.access_channel()) {
        access_ = std::make_unique<AccessKitAdapter>(hwnd_, std::move(channel));
    }
#endif
    ShowWindow(hwnd_, SW_SHOW);
    return true;
}

/// Windows 10 paints a title bar again only when the window gets or loses the focus, so the function sends that
/// message for the title bar only.
void Win32Window::set_frame_mode(Mode mode) {
    const auto set_attribute = dwm_set_attribute();
    if (set_attribute == nullptr) {
        return;
    }
    const BOOL dark = mode == Mode::dark ? TRUE : FALSE;
    if (FAILED(set_attribute(hwnd_, dwm_dark_frame, &dark, sizeof(dark)))) {
        return;
    }
    const BOOL active = GetActiveWindow() == hwnd_ ? TRUE : FALSE;
    DefWindowProcW(hwnd_, WM_NCACTIVATE, active == FALSE ? TRUE : FALSE, 0);
    DefWindowProcW(hwnd_, WM_NCACTIVATE, static_cast<WPARAM>(active), 0);
}

/// Keeps the place of the normal window, also when it is maximized.
void Win32Window::set_mode(WindowMode mode) {
    const bool was_normal = mode_ == WindowMode::normal;
    mode_ = mode;
    if (mode != WindowMode::locked) {
        capture_.reset();
    } else if (!capture_) {
        capture_ = std::make_unique<KeyboardCapture>();
    }
    if (mode != WindowMode::normal) {
        if (was_normal) {
            normal_place_.length = sizeof(normal_place_);
            GetWindowPlacement(hwnd_, &normal_place_);
            style_ = WS_POPUP;
            SetWindowLongPtrW(hwnd_, GWL_STYLE, static_cast<LONG_PTR>(style_ | WS_VISIBLE));
        }
        cover_monitor();
        return;
    }
    if (was_normal) {
        return;
    }
    style_ = normal_style_;
    SetWindowLongPtrW(hwnd_, GWL_STYLE, static_cast<LONG_PTR>(style_ | WS_VISIBLE));
    SetWindowPlacement(hwnd_, &normal_place_);
    SetWindowPos(hwnd_, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED);
}

/// Uses the full monitor and not the work area, so that the taskbar is behind the window.
void Win32Window::cover_monitor() {
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &info) == FALSE) {
        return;
    }
    const RECT& r = info.rcMonitor;
    SetWindowPos(hwnd_, mode_ == WindowMode::locked ? HWND_TOPMOST : HWND_NOTOPMOST, r.left, r.top, r.right - r.left,
                 r.bottom - r.top, SWP_FRAMECHANGED);
}

/// Copies the frame to the client area. The pixels are top-down 32-bit BGRA, which is the DIB format.
void Win32Window::present(const u32* pixels, int width, int height) {
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;  // A negative height is a top-down bitmap.
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    HDC dc = GetDC(hwnd_);
    SetDIBitsToDevice(dc, 0, 0, static_cast<DWORD>(width), static_cast<DWORD>(height), 0, 0, 0,
                      static_cast<UINT>(height), pixels, &info, DIB_RGB_COLORS);
    ReleaseDC(hwnd_, dc);
}

/// Sets the pixel format, makes a temporary context to get wglCreateContextAttribsARB, and makes the 3.3 context.
Result<std::unique_ptr<GlContext>> Win32Window::create_gl_context() {
    HDC dc = GetDC(hwnd_);
    PIXELFORMATDESCRIPTOR pfd{};
    pfd.nSize = sizeof(pfd);
    pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    pfd.iLayerType = PFD_MAIN_PLANE;
    const int format = ChoosePixelFormat(dc, &pfd);
    if (format == 0 || SetPixelFormat(dc, format, &pfd) == FALSE) {
        ReleaseDC(hwnd_, dc);
        return fail(ErrorCode::unsupported, "The window has no OpenGL pixel format.");
    }
    HGLRC legacy = wglCreateContext(dc);
    if (legacy == nullptr || wglMakeCurrent(dc, legacy) == FALSE) {
        if (legacy != nullptr) {
            wglDeleteContext(legacy);
        }
        ReleaseDC(hwnd_, dc);
        return fail(ErrorCode::unsupported, "The driver cannot make an OpenGL context.");
    }
    PROC proc = wglGetProcAddress("wglCreateContextAttribsARB");
    CreateContextAttribsFn create = nullptr;
    static_assert(sizeof(create) == sizeof(proc));
    std::memcpy(&create, &proc, sizeof(create));
    const int attribs[] = {wgl_context_major, 3, wgl_context_minor, 3, wgl_profile_mask, wgl_core_profile_bit, 0};
    HGLRC rc = create != nullptr ? create(dc, nullptr, attribs) : nullptr;
    wglMakeCurrent(nullptr, nullptr);
    wglDeleteContext(legacy);
    if (rc == nullptr) {
        ReleaseDC(hwnd_, dc);
        return fail(ErrorCode::unsupported, "The driver cannot make an OpenGL 3.3 core context.");
    }
    return std::unique_ptr<GlContext>(std::make_unique<WglContext>(hwnd_, dc, rc));
}

/// Reads the client size, changes it to logical pixels, and tells the receiver.
void Win32Window::update_size() {
    RECT r{};
    GetClientRect(hwnd_, &r);
    if (r.right <= 0 || r.bottom <= 0) {
        return;  // The window is minimized.
    }
    size_ = {static_cast<f32>(r.right) / scale_, static_cast<f32>(r.bottom) / scale_};
    if (ready_) {
        events_.on_resize(size_, scale_);
    }
}

/// Sends a pointer event with the position changed to logical pixels.
void Win32Window::pointer(PointerType type, int x, int y, PointerButton button, Point wheel) {
    PointerEvent e;
    e.type = type;
    e.position = {static_cast<f32>(x) / scale_, static_cast<f32>(y) / scale_};
    e.button = button;
    e.modifiers = current_modifiers();
    e.wheel = wheel;
    events_.on_pointer(e);
}

/// Stores the Win32Window in the window on WM_NCCREATE, then sends each message to it.
LRESULT CALLBACK Win32Window::window_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lparam);
        auto* self = static_cast<Win32Window*>(cs->lpCreateParams);
        self->hwnd_ = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    auto* self = reinterpret_cast<Win32Window*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self == nullptr) {
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
    return self->handle(msg, wparam, lparam);
}

/// Gives the files that the user dropped from Explorer to the widget under the drop point. Windows gives no
/// positions during the drag, so the widgets get only the drop.
void Win32Window::drop_files(HDROP drop) {
    POINT at{};
    DragQueryPoint(drop, &at);
    FileDropEvent e;
    e.phase = DropPhase::drop;
    e.position = {static_cast<f32>(at.x) / scale_, static_cast<f32>(at.y) / scale_};
    const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
    for (UINT i = 0; i < count; ++i) {
        const UINT length = DragQueryFileW(drop, i, nullptr, 0);
        std::wstring name(length, L'\0');
        if (DragQueryFileW(drop, i, name.data(), length + 1) == length) {
            e.files.emplace_back(name);
        }
    }
    DragFinish(drop);
    if (!e.files.empty()) {
        events_.on_file_drop(e);
    }
}

/// Changes one window message to dc_ui events.
LRESULT Win32Window::handle(UINT msg, WPARAM wparam, LPARAM lparam) {
    switch (msg) {
        case WM_CLOSE: events_.on_close_request(); return 0;
        case WM_DROPFILES: drop_files(reinterpret_cast<HDROP>(wparam)); return 0;
        case WM_ERASEBKGND: return 1;  // The frame covers the whole client area.
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            BeginPaint(hwnd_, &ps);
            EndPaint(hwnd_, &ps);
            if (ready_) {
                events_.on_expose();
            }
            return 0;
        }
        case WM_SIZE:
            if (wparam != SIZE_MINIMIZED) {
                update_size();
            }
            return 0;
        case msg_dpi_changed: {
            scale_ = static_cast<f32>(HIWORD(wparam)) / 96.0f;
            if (mode_ == WindowMode::normal) {
                const auto* r = reinterpret_cast<const RECT*>(lparam);
                SetWindowPos(hwnd_, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
            } else {
                cover_monitor();
            }
            update_size();
            return 0;
        }
        case WM_SETTINGCHANGE:
            // Windows sends this text to each window after the user changed the app mode.
            if (lparam != 0 && std::wcscmp(reinterpret_cast<const wchar_t*>(lparam), L"ImmersiveColorSet") == 0) {
                platform_.report_system_mode();
            }
            break;
        case WM_DISPLAYCHANGE:
            if (mode_ != WindowMode::normal) {
                cover_monitor();  // The monitor has a new resolution, or is gone.
            }
            return 0;
        case WM_GETMINMAXINFO: {
            auto* info = reinterpret_cast<MINMAXINFO*>(lparam);
            const SIZE min = outer_size(static_cast<int>(std::lround(min_size_.width * scale_)),
                                        static_cast<int>(std::lround(min_size_.height * scale_)), style_,
                                        static_cast<UINT>(std::lround(scale_ * 96.0f)));
            info->ptMinTrackSize = POINT{min.cx, min.cy};
            return 0;
        }
        case WM_MOUSEMOVE:
            if (!tracking_) {
                TRACKMOUSEEVENT tme{};
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = hwnd_;
                tracking_ = TrackMouseEvent(&tme) != FALSE;
            }
            pointer(PointerType::move, GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
            return 0;
        case WM_MOUSELEAVE:
            tracking_ = false;
            pointer(PointerType::leave, 0, 0);
            return 0;
        case WM_LBUTTONDOWN:
        case WM_RBUTTONDOWN:
        case WM_MBUTTONDOWN: {
            const PointerButton b = msg == WM_LBUTTONDOWN   ? PointerButton::left
                                    : msg == WM_RBUTTONDOWN ? PointerButton::right
                                                            : PointerButton::middle;
            SetCapture(hwnd_);
            pointer(PointerType::down, GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam), b);
            return 0;
        }
        case WM_LBUTTONUP:
        case WM_RBUTTONUP:
        case WM_MBUTTONUP: {
            const PointerButton b = msg == WM_LBUTTONUP   ? PointerButton::left
                                    : msg == WM_RBUTTONUP ? PointerButton::right
                                                          : PointerButton::middle;
            if ((wparam & (MK_LBUTTON | MK_RBUTTON | MK_MBUTTON)) == 0) {
                ReleaseCapture();
            }
            pointer(PointerType::up, GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam), b);
            return 0;
        }
        case WM_MOUSEWHEEL:
        case msg_mouse_hwheel: {
            // The wheel position is in screen coordinates.
            POINT p{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
            ScreenToClient(hwnd_, &p);
            const f32 lines = static_cast<f32>(GET_WHEEL_DELTA_WPARAM(wparam)) / static_cast<f32>(WHEEL_DELTA);
            // Windows gives positive values for up and for right. dc_ui uses positive y for down.
            const Point wheel = msg == WM_MOUSEWHEEL ? Point{0, -lines} : Point{lines, 0};
            pointer(PointerType::wheel, p.x, p.y, PointerButton::none, wheel);
            return 0;
        }
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN:
        case WM_KEYUP:
        case WM_SYSKEYUP: {
            if (alt_code_key(msg, wparam)) {
                return 0;
            }
            if (alt_numpad_key(msg, wparam, lparam)) {
                break;  // Windows makes the character of a decimal Alt code from these keys.
            }
            KeyEvent k;
            k.type = (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) ? KeyType::down : KeyType::up;
            k.key = map_key(wparam);
            k.modifiers = current_modifiers();
            if (wparam >= 'A' && wparam <= 'Z') {
                k.character = static_cast<char>(wparam - 'A' + 'a');
            } else if (wparam >= '0' && wparam <= '9') {
                k.character = static_cast<char>(wparam);
            }
            events_.on_key(k);
            if ((msg == WM_SYSKEYDOWN || msg == WM_SYSKEYUP) && wparam != VK_F10) {
                break;  // Let Windows handle Alt+F4 and the window menu. F10 stays here for the menu bar.
            }
            return 0;
        }
        case WM_DEADCHAR: {
            // A dead key: show its accent as composed text until the next character comes.
            const auto unit = static_cast<wchar_t>(wparam);
            dead_pending_ = true;
            CompositionEvent e;
            e.text = narrow(&unit, 1);
            e.caret = e.text.size();
            events_.on_composition(e);
            return 0;
        }
        case WM_IME_SETCONTEXT:
            // dc_ui shows the composed text in the widget, so Windows must not show its own composition window.
            lparam &= ~static_cast<LPARAM>(ISC_SHOWUICOMPOSITIONWINDOW);
            break;
        case WM_IME_STARTCOMPOSITION: place_ime(); return 0;
        case WM_IME_COMPOSITION: ime_composition(lparam); return 0;
        case WM_IME_ENDCOMPOSITION: events_.on_composition(CompositionEvent{}); return 0;
        case WM_KILLFOCUS:
            if (dead_pending_) {
                end_dead_key();
            }
            break;
        case WM_SYSCHAR:
            if (code_point_.active() || swallow_char_) {
                swallow_char_ = false;
                return 0;  // Alt with a hexadecimal letter must not look for a menu mnemonic.
            }
            break;
        case WM_CHAR: {
            if (code_point_.active() || swallow_char_) {
                // The character that Windows makes when Alt goes up after a code point entry.
                swallow_char_ = false;
                return 0;
            }
            if (dead_pending_) {
                end_dead_key();
            }
            const auto unit = static_cast<wchar_t>(wparam);
            if (unit >= 0xD800 && unit <= 0xDBFF) {
                high_surrogate_ = unit;
                return 0;
            }
            if (unit < 0x20 || unit == 0x7F) {
                return 0;  // Control characters come from keys such as Tab, Enter and Backspace.
            }
            KeyEvent k;
            k.modifiers = current_modifiers();
            if (unit >= 0xDC00 && unit <= 0xDFFF && high_surrogate_ != 0) {
                const wchar_t pair[2] = {high_surrogate_, unit};
                k.text = narrow(pair, 2);
            } else {
                k.text = narrow(&unit, 1);
            }
            high_surrogate_ = 0;
            events_.on_key(k);
            return 0;
        }
        default: break;
    }
    return DefWindowProcW(hwnd_, msg, wparam, lparam);
}

/// Turns the input method on with the default context of the thread, or off with no context.
void Win32Window::set_text_input(bool active, Rect caret) {
    if (active != text_active_) {
        text_active_ = active;
        ImmAssociateContextEx(hwnd_, nullptr, active ? IACE_DEFAULT : 0);
        if (!active) {
            (void)code_point_.cancel();
        }
    }
    caret_ = caret;
    if (active) {
        place_ime();
    }
}

/// Cancels the composition string of the input method.
void Win32Window::reset_composition() {
    dead_pending_ = false;
    (void)code_point_.cancel();
    HIMC imc = ImmGetContext(hwnd_);
    if (imc != nullptr) {
        ImmNotifyIME(imc, NI_COMPOSITIONSTR, CPS_CANCEL, 0);
        ImmReleaseContext(hwnd_, imc);
    }
}

/// Puts the composition window at the caret, and the candidate window below the caret, not over it.
void Win32Window::place_ime() {
    HIMC imc = ImmGetContext(hwnd_);
    if (imc == nullptr) {
        return;
    }
    /// Changes a logical length to physical pixels.
    const auto px = [this](f32 v) { return static_cast<LONG>(std::lround(v * scale_)); };
    const LONG left = px(caret_.x);
    const LONG top = px(caret_.y);
    const LONG right = px(caret_.right());
    const LONG bottom = px(caret_.bottom());
    COMPOSITIONFORM composition{};
    composition.dwStyle = CFS_POINT;
    composition.ptCurrentPos = POINT{left, top};
    ImmSetCompositionWindow(imc, &composition);
    CANDIDATEFORM candidate{};
    candidate.dwIndex = 0;
    candidate.dwStyle = CFS_EXCLUDE;
    candidate.ptCurrentPos = POINT{left, bottom};
    candidate.rcArea = RECT{left, top, right, bottom};
    ImmSetCandidateWindow(imc, &candidate);
    ImmReleaseContext(hwnd_, imc);
}

/// Reads the final text and the composed text of the input method. The final text goes to dc_ui as typed text,
/// after the end of the composition.
void Win32Window::ime_composition(LPARAM changes) {
    HIMC imc = ImmGetContext(hwnd_);
    if (imc == nullptr) {
        return;
    }
    /// Reads a string of the input method context as UTF-16.
    const auto read = [imc](DWORD kind) {
        const LONG bytes = ImmGetCompositionStringW(imc, kind, nullptr, 0);
        std::wstring text;
        if (bytes > 0) {
            text.resize(static_cast<usize>(bytes) / sizeof(wchar_t));
            ImmGetCompositionStringW(imc, kind, text.data(), static_cast<DWORD>(bytes));
        }
        return text;
    };
    if ((changes & GCS_RESULTSTR) != 0) {
        const std::wstring result = read(GCS_RESULTSTR);
        events_.on_composition(CompositionEvent{});
        if (!result.empty()) {
            KeyEvent k;
            k.text = narrow(result.data(), static_cast<int>(result.size()));
            events_.on_key(k);
        }
    }
    if ((changes & GCS_COMPSTR) != 0) {
        const std::wstring text = read(GCS_COMPSTR);
        LONG cursor = static_cast<LONG>(text.size());
        if ((changes & GCS_CURSORPOS) != 0) {
            cursor = std::clamp(ImmGetCompositionStringW(imc, GCS_CURSORPOS, nullptr, 0), 0L,
                                static_cast<LONG>(text.size()));
        }
        CompositionEvent e;
        e.text = narrow(text.data(), static_cast<int>(cursor));
        e.caret = e.text.size();
        e.text += narrow(text.data() + cursor, static_cast<int>(text.size()) - static_cast<int>(cursor));
        events_.on_composition(e);
        place_ime();
    }
    ImmReleaseContext(hwnd_, imc);
}

/// Runs the Alt code point entry while a widget takes text.
bool Win32Window::alt_code_key(UINT msg, WPARAM key) {
    const bool down = msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN;
    if (down) {
        swallow_char_ = false;
    }
    if (!code_point_.active()) {
        const bool alt = GetKeyState(VK_MENU) < 0 && GetKeyState(VK_CONTROL) >= 0;
        if (down && text_active_ && alt && key == VK_ADD) {
            apply(code_point_.begin("U+"));
            return true;
        }
        return false;
    }
    if (!down) {
        if (key == VK_MENU) {
            apply(code_point_.finish());
            swallow_char_ = true;
        }
        return true;
    }
    if (key >= VK_NUMPAD0 && key <= VK_NUMPAD9) {
        apply(code_point_.digit(static_cast<char>('0' + (key - VK_NUMPAD0))));
    } else if ((key >= '0' && key <= '9') || (key >= 'A' && key <= 'F')) {
        apply(code_point_.digit(static_cast<char>(key)));
    } else if (key == VK_BACK) {
        apply(code_point_.backspace());
    } else if (key == VK_ESCAPE) {
        apply(code_point_.cancel());
    }
    return true;
}

/// Finds the number pad keys: the digits, and the keys that are arrows with Num Lock off, which have no extended
/// flag (bit 24).
bool Win32Window::alt_numpad_key(UINT msg, WPARAM key, LPARAM flags) noexcept {
    if ((msg != WM_SYSKEYDOWN && msg != WM_SYSKEYUP) || GetKeyState(VK_CONTROL) < 0) {
        return false;
    }
    if (key >= VK_NUMPAD0 && key <= VK_NUMPAD9) {
        return true;
    }
    const bool extended = (flags & (LPARAM{1} << 24)) != 0;
    switch (key) {
        case VK_INSERT:
        case VK_END:
        case VK_DOWN:
        case VK_NEXT:
        case VK_LEFT:
        case VK_CLEAR:
        case VK_RIGHT:
        case VK_HOME:
        case VK_UP:
        case VK_PRIOR: return !extended;
        default: return false;
    }
}

/// Sends the composition, then the character.
void Win32Window::apply(const CodePointEntry::Step& step) {
    if (step.has_composition) {
        events_.on_composition(step.composition);
    }
    if (!step.commit.empty()) {
        KeyEvent k;
        k.text = step.commit;
        events_.on_key(k);
    }
}

/// Ends the composition of a dead key.
void Win32Window::end_dead_key() {
    dead_pending_ = false;
    events_.on_composition(CompositionEvent{});
}

/// The connection to the Win32 window manager of this thread.
class Win32Platform final : public Platform {
public:
    /// Registers the window class and makes the wake event.
    Win32Platform() : instance_(GetModuleHandleW(nullptr)), wake_event_(CreateEventW(nullptr, FALSE, FALSE, nullptr)) {
        static const bool dpi_aware = [] {
            make_dpi_aware();
            return true;
        }();
        (void)dpi_aware;
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_OWNDC;  // OpenGL needs a device context that stays the same.
        wc.lpfnWndProc = &Win32Window::window_proc;
        wc.hInstance = instance_;
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));  // IDC_ARROW
        // Icon 1 is the app icon that dc_add_app_icon puts into the program file. Without it, Windows shows its
        // default icon.
        wc.hIcon = LoadIconW(instance_, MAKEINTRESOURCEW(1));
        wc.hIconSm =
            static_cast<HICON>(LoadImageW(instance_, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                          GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
        wc.lpszClassName = class_name;
        RegisterClassExW(&wc);  // Fails with ERROR_CLASS_ALREADY_EXISTS for a second App, which is correct.
    }

    /// Closes the clipboard window and the wake event.
    ~Win32Platform() override {
        if (clip_window_ != nullptr) {
            DestroyWindow(clip_window_);
        }
        if (wake_event_ != nullptr) {
            CloseHandle(wake_event_);
        }
    }

    /// Tells that the backend uses the clipboard of Windows.
    [[nodiscard]] bool has_clipboard() const noexcept override { return true; }

    /// Gives the CF_UNICODETEXT text of the clipboard as UTF-8. Line ends CR LF become LF.
    [[nodiscard]] std::string clipboard_text() override {
        if (!open_clipboard()) {
            return {};
        }
        std::string text;
        if (HANDLE data = GetClipboardData(CF_UNICODETEXT); data != nullptr) {
            if (const auto* wide = static_cast<const wchar_t*>(GlobalLock(data)); wide != nullptr) {
                text = narrow(wide, static_cast<int>(wcslen(wide)));
                GlobalUnlock(data);
            }
        }
        CloseClipboard();
        std::string out;
        out.reserve(text.size());
        for (usize i = 0; i < text.size(); ++i) {
            if (!(text[i] == '\r' && i + 1 < text.size() && text[i + 1] == '\n')) {
                out += text[i];
            }
        }
        return out;
    }

    /// Puts UTF-8 text on the clipboard as CF_UNICODETEXT. Line ends LF become CR LF, as Windows programs expect.
    void set_clipboard_text(const std::string& text) override {
        std::string crlf;
        crlf.reserve(text.size());
        for (usize i = 0; i < text.size(); ++i) {
            if (text[i] == '\n' && (i == 0 || text[i - 1] != '\r')) {
                crlf += '\r';
            }
            crlf += text[i];
        }
        const std::wstring wide = widen(crlf);
        const usize bytes = (wide.size() + 1) * sizeof(wchar_t);
        HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (memory == nullptr) {
            return;
        }
        if (void* p = GlobalLock(memory); p != nullptr) {
            std::memcpy(p, wide.c_str(), bytes);
            GlobalUnlock(memory);
        }
        if (!open_clipboard()) {
            GlobalFree(memory);
            return;
        }
        EmptyClipboard();
        if (SetClipboardData(CF_UNICODETEXT, memory) == nullptr) {
            GlobalFree(memory);  // The system did not take the memory.
        }
        CloseClipboard();
    }

    /// Reads the app mode of Windows. The windows report the changes.
    [[nodiscard]] std::optional<Mode> system_mode() override { return read_system_mode(); }

    /// Gives "win32".
    [[nodiscard]] const char* name() const noexcept override { return "win32"; }

    /// Makes and shows a window.
    Result<std::unique_ptr<NativeWindow>> create_window(const WindowOptions& options, WindowEvents& events) override {
        auto w = std::make_unique<Win32Window>(events, *this, options);
        if (!w->create(instance_, options)) {
            return fail(ErrorCode::io, "CreateWindowExW failed with error " + std::to_string(GetLastError()) + ".");
        }
        return std::unique_ptr<NativeWindow>(std::move(w));
    }

    /// Waits for a message or the wake event, then sends all messages in the queue to their windows.
    void wait(f64 timeout) override {
        MSG msg{};
        if (PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE) == FALSE) {
            const DWORD ms = timeout < 0 ? INFINITE : static_cast<DWORD>(std::ceil(timeout * 1000.0));
            MsgWaitForMultipleObjectsEx(1, &wake_event_, ms, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        }
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE) != FALSE) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    /// Sets the wake event. Any thread can call it.
    void wake() override { SetEvent(wake_event_); }

private:
    /// Opens the clipboard for the hidden clipboard window. Another program can hold the clipboard for a short time,
    /// so it tries 10 times, 5 ms apart.
    bool open_clipboard() {
        if (clip_window_ == nullptr) {
            // A message-only window owns the clipboard: SetClipboardData fails when no window opened it.
            clip_window_ =
                CreateWindowExW(0, L"STATIC", nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, instance_, nullptr);
        }
        for (int i = 0; i < 10; ++i) {
            if (OpenClipboard(clip_window_) != FALSE) {
                return true;
            }
            Sleep(5);
        }
        return false;
    }

    HINSTANCE instance_;
    HANDLE wake_event_;
    HWND clip_window_{nullptr};
};

}  // namespace

/// Connects to the window manager.
Result<std::unique_ptr<Platform>> make_platform() {
    return std::unique_ptr<Platform>(std::make_unique<Win32Platform>());
}

}  // namespace dc::ui::detail
