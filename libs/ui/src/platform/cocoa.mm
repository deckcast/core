// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The Cocoa backend for macOS. Each window has a layer-backed view, and each frame becomes the contents of the layer
// as a CGImage. The file uses automatic reference counting (ARC).

#include <deckcast/base/types.hpp>

#include "platform.hpp"

#if defined(DC_UI_HAS_ACCESSKIT)
#include "accesskit_bridge.hpp"
#endif

#import <Carbon/Carbon.h>
#import <Cocoa/Cocoa.h>
#import <QuartzCore/QuartzCore.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using dc::f32;
using dc::f64;

namespace dc::ui::detail {
class CocoaWindow;
}

/// The content view of a DeckCast window. It sends the mouse and key events to its CocoaWindow. As a text input
/// client, it gets the composed text of input methods and of dead keys, and sends it on.
@interface DCView : NSView <NSTextInputClient>
@property(nonatomic, assign) dc::ui::detail::CocoaWindow* owner;
/// True while a widget that takes text has the focus. Only then do the keys go to the input method.
@property(nonatomic, assign) BOOL textActive;
/// The caret of that widget, in view coordinates.
@property(nonatomic, assign) NSRect caretRect;
/// The text that the input method composes, or nil.
@property(nonatomic, copy) NSString* marked;
@end

/// The delegate of a DeckCast window. It sends the close, resize and scale events to its CocoaWindow.
@interface DCWindowDelegate : NSObject <NSWindowDelegate>
@property(nonatomic, assign) dc::ui::detail::CocoaWindow* owner;
@end

/// The delegate of the application. It gives the files that macOS asks the program to open to its platform.
@interface DCAppDelegate : NSObject <NSApplicationDelegate>
@property(nonatomic, assign) dc::ui::detail::Platform* platform;
@end

@implementation DCAppDelegate

/// Runs for a double click in the Finder, "Open with", and a drop on the Dock icon.
- (void)application:(NSApplication*)application openURLs:(NSArray<NSURL*>*)urls {
    (void)application;
    std::vector<std::filesystem::path> files;
    for (NSURL* url in urls) {
        if (url.fileURL) {
            files.emplace_back(url.fileSystemRepresentation);
        }
    }
    if (self.platform != nullptr && !files.empty()) {
        self.platform->report_open_files(std::move(files));
    }
}

@end

/// The observer of the appearance of the app: it reports each change to its platform.
@interface DCAppearanceObserver : NSObject
@property(nonatomic, assign) const dc::ui::detail::Platform* platform;
@end

@implementation DCAppearanceObserver

/// Runs after the user changed the appearance in the settings of macOS.
- (void)observeValueForKeyPath:(NSString*)path
                      ofObject:(id)object
                        change:(NSDictionary<NSKeyValueChangeKey, id>*)change
                       context:(void*)context {
    (void)path;
    (void)object;
    (void)change;
    (void)context;
    if (self.platform != nullptr) {
        self.platform->report_system_mode();
    }
}

@end

/// The window class of DeckCast windows. AccessKit adds the focus forwarder of VoiceOver to this class only, not to
/// every NSWindow of the app.
@interface DCWindow : NSWindow
@end

@implementation DCWindow

/// A window with no frame does not take keys without this function.
- (BOOL)canBecomeKeyWindow {
    return YES;
}

/// A window with no frame does not become the main window without this function.
- (BOOL)canBecomeMainWindow {
    return YES;
}

@end

namespace dc::ui::detail {

namespace {

/// The subtype of the event that wakes the event loop.
constexpr short wake_subtype = 0x4443;

/// Changes Cocoa modifier flags to Modifiers flags. Command is Control for shortcuts, and also Super.
u8 map_modifiers(NSEventModifierFlags flags) {
    unsigned int m = mod_none;
    if ((flags & NSEventModifierFlagShift) != 0) {
        m |= mod_shift;
    }
    if ((flags & NSEventModifierFlagCommand) != 0) {
        m |= mod_control | mod_super;
    }
    if ((flags & NSEventModifierFlagOption) != 0) {
        m |= mod_alt;
    }
    return static_cast<u8>(m);
}

/// Changes a macOS virtual key code to a Key.
Key map_key(unsigned short code) {
    switch (code) {
        case 48: return Key::tab;
        case 36:
        case 76: return Key::enter;
        case 49: return Key::space;
        case 53: return Key::escape;
        case 123: return Key::left;
        case 124: return Key::right;
        case 125: return Key::down;
        case 126: return Key::up;
        case 115: return Key::home;
        case 119: return Key::end;
        case 116: return Key::page_up;
        case 121: return Key::page_down;
        case 51: return Key::backspace;
        case 117: return Key::del;
        case 109: return Key::f10;
        default: return Key::other;
    }
}

/// Makes an NSString from UTF-8 text.
NSString* to_ns(const std::string& text) {
    return [NSString stringWithUTF8String:text.c_str()];
}

/// Gives the extensions of all filters, without the dot, when every pattern has the form "*.ext". Else gives an empty
/// list, which allows all files: the panels have no filter menu, so they allow the union of the filters.
std::vector<std::string> filter_extensions(const std::vector<FileFilter>& filters) {
    std::vector<std::string> list;
    for (const FileFilter& f : filters) {
        if (f.patterns.empty()) {
            return {};
        }
        for (const std::string& p : f.patterns) {
            if (p.size() < 3 || p.compare(0, 2, "*.") != 0 || p.find_first_of("*?", 2) != std::string::npos) {
                return {};
            }
            list.push_back(p.substr(2));
        }
    }
    return list;
}

/// Sets the file types that a panel allows. An empty list allows all files.
void set_allowed_types(NSSavePanel* panel, const std::vector<std::string>& extensions) {
    if (extensions.empty()) {
        return;
    }
    if (@available(macOS 11.0, *)) {
        NSMutableArray<UTType*>* types = [NSMutableArray array];
        for (const std::string& e : extensions) {
            if (UTType* t = [UTType typeWithFilenameExtension:to_ns(e)]) {
                [types addObject:t];
            }
        }
        panel.allowedContentTypes = types;
    } else {
        NSMutableArray<NSString*>* types = [NSMutableArray array];
        for (const std::string& e : extensions) {
            [types addObject:to_ns(e)];
        }
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        panel.allowedFileTypes = types;
#pragma clang diagnostic pop
    }
}

}  // namespace

/// A Cocoa window.
class CocoaWindow final : public NativeWindow {
public:
    /// Makes the window, its view and its delegate, and shows it.
    CocoaWindow(WindowEvents& events, const WindowOptions& options) : events_(events), size_(options.size) {
        NSWindowStyleMask style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable;
        if (options.resizable) {
            style |= NSWindowStyleMaskResizable;
        }
        const NSRect frame = NSMakeRect(0, 0, options.size.width, options.size.height);
        window_ = [[DCWindow alloc] initWithContentRect:frame styleMask:style backing:NSBackingStoreBuffered defer:NO];
        window_.releasedWhenClosed = NO;
        window_.contentMinSize = NSMakeSize(options.min_size.width, options.min_size.height);
        window_.acceptsMouseMovedEvents = YES;
        view_ = [[DCView alloc] initWithFrame:frame];
        view_.owner = this;
        view_.wantsLayer = YES;
        view_.layer.contentsGravity = kCAGravityResize;
        view_.layerContentsRedrawPolicy = NSViewLayerContentsRedrawNever;
        window_.contentView = view_;
        // Take files that the user drags from the Finder or another app.
        [view_ registerForDraggedTypes:@[ NSPasteboardTypeFileURL ]];
        delegate_ = [[DCWindowDelegate alloc] init];
        delegate_.owner = this;
        window_.delegate = delegate_;
        [window_ makeFirstResponder:view_];
        set_title(options.title);
        scale_ = static_cast<f32>(window_.backingScaleFactor);
#if defined(DC_UI_HAS_ACCESSKIT)
        // The NSAccessibility adapter subclasses the content view, so it comes before the window is shown.
        if (auto channel = events_.access_channel()) {
            static std::once_flag forwarder;
            /// Adds the focus forwarder to DCWindow, one time for the app.
            std::call_once(forwarder, [] { accesskit_macos_add_focus_forwarder_to_window_class("DCWindow"); });
            access_ = std::make_unique<AccessKitAdapter>((__bridge void*)window_, std::move(channel));
        }
#endif
        [window_ center];
        [window_ makeKeyAndOrderFront:nil];
        // activate replaces this call on macOS 14, but older versions do not have it.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        [NSApp activateIgnoringOtherApps:YES];
#pragma clang diagnostic pop
    }

    /// Frees the accessibility adapter, unlinks the view and the delegate, and closes the window.
    ~CocoaWindow() override {
        if (mode_ != WindowMode::normal) {
            NSApp.presentationOptions = NSApplicationPresentationDefault;
        }
        capture_hot_keys(false);
#if defined(DC_UI_HAS_ACCESSKIT)
        access_.reset();
#endif
        view_.owner = nullptr;
        delegate_.owner = nullptr;
        window_.delegate = nil;
        [window_ close];
    }

    /// Gives the size of the content area in logical pixels (points).
    [[nodiscard]] Size size() const override { return size_; }

    /// Gives the backing scale factor.
    [[nodiscard]] f32 scale() const override { return scale_; }

    /// Sets the window title.
    void set_title(const std::string& title) override { window_.title = [NSString stringWithUTF8String:title.c_str()]; }

    /// Uses the dark or the light title bar of macOS for this window only, so that the app keeps the system appearance.
    void set_frame_mode(Mode mode) override {
        window_.appearance =
            [NSAppearance appearanceNamed:mode == Mode::dark ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua];
    }

    /// Removes the frame of the window and covers its screen, or gives the old frame and place back. It does not use
    /// the full-screen space of macOS, because that change is slow and does not lock the screen.
    void set_mode(WindowMode mode) override {
        const bool was_normal = mode_ == WindowMode::normal;
        mode_ = mode;
        capture_hot_keys(mode == WindowMode::locked);
        if (mode == WindowMode::normal) {
            NSApp.presentationOptions = NSApplicationPresentationDefault;
            if (!was_normal) {
                window_.styleMask = normal_style_;
                [window_ setFrame:normal_frame_ display:YES];
            }
        } else {
            if (was_normal) {
                normal_style_ = window_.styleMask;
                normal_frame_ = window_.frame;
                window_.styleMask = NSWindowStyleMaskBorderless;
            }
            NSApplicationPresentationOptions options =
                NSApplicationPresentationAutoHideDock | NSApplicationPresentationAutoHideMenuBar;
            if (mode == WindowMode::locked) {
                options = NSApplicationPresentationHideDock | NSApplicationPresentationHideMenuBar |
                          NSApplicationPresentationDisableProcessSwitching | NSApplicationPresentationDisableForceQuit |
                          NSApplicationPresentationDisableSessionTermination |
                          NSApplicationPresentationDisableHideApplication;
            }
            NSApp.presentationOptions = options;
            NSScreen* screen = window_.screen != nil ? window_.screen : NSScreen.mainScreen;
            [window_ setFrame:screen.frame display:YES];
        }
        [window_ makeKeyAndOrderFront:nil];
        [window_ makeFirstResponder:view_];  // The change of the style can remove it.
    }

    /// Makes a CGImage from the frame and sets it as the contents of the view layer.
    void present(const u32* pixels, int width, int height) override {
        const auto bytes = static_cast<usize>(width) * static_cast<usize>(height) * 4;
        CFDataRef data = CFDataCreate(nullptr, reinterpret_cast<const UInt8*>(pixels), static_cast<CFIndex>(bytes));
        CGDataProviderRef provider = CGDataProviderCreateWithCFData(data);
        CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        // 0xAARRGGBB in little-endian memory is B, G, R, A. The alpha byte is not used, because the frame is opaque.
        const CGBitmapInfo info = static_cast<CGBitmapInfo>(kCGBitmapByteOrder32Little) |
                                  static_cast<CGBitmapInfo>(kCGImageAlphaNoneSkipFirst);
        CGImageRef image =
            CGImageCreate(static_cast<usize>(width), static_cast<usize>(height), 8, 32, static_cast<usize>(width) * 4,
                          space, info, provider, nullptr, false, kCGRenderingIntentDefault);
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        view_.layer.contentsScale = scale_;
        view_.layer.contents = (__bridge id)image;
        [CATransaction commit];
        CGImageRelease(image);
        CGColorSpaceRelease(space);
        CGDataProviderRelease(provider);
        CFRelease(data);
    }

    /// Sends a mouse event with the position in view coordinates. The view is flipped, so y grows down.
    void mouse(NSEvent* event, PointerType type, PointerButton button = PointerButton::none, Point wheel = {}) {
        const NSPoint p = [view_ convertPoint:event.locationInWindow fromView:nil];
        PointerEvent e;
        e.type = type;
        e.position = {static_cast<f32>(p.x), static_cast<f32>(p.y)};
        e.button = button;
        e.modifiers = map_modifiers(event.modifierFlags);
        e.wheel = wheel;
        events_.on_pointer(e);
    }

    /// Sends a key event. With with_text, the event has the text of the key when it is printable. Without, the input
    /// method sends the text later.
    void key(NSEvent* event, KeyType type, bool with_text) {
        KeyEvent k;
        k.type = type;
        k.key = map_key(event.keyCode);
        k.modifiers = map_modifiers(event.modifierFlags);
        NSString* plain = event.charactersIgnoringModifiers.lowercaseString;
        if (plain.length == 1) {
            const unichar c = [plain characterAtIndex:0];
            if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
                k.character = static_cast<char>(c);
            }
        }
        if (type == KeyType::down && with_text) {
            NSString* chars = event.characters;
            if (chars.length > 0) {
                const unichar first = [chars characterAtIndex:0];
                // Skip control characters and the private-use characters of the function keys.
                if (first >= 0x20 && first != 0x7F && !(first >= 0xF700 && first <= 0xF8FF)) {
                    k.text = chars.UTF8String;
                }
            }
        }
        events_.on_key(k);
    }

    /// Sends text from the input method as typed text. Control characters and the private-use characters of the
    /// function keys are not text.
    void text(NSString* chars) {
        if (chars.length == 0) {
            return;
        }
        const unichar first = [chars characterAtIndex:0];
        if (first < 0x20 || first == 0x7F || (first >= 0xF700 && first <= 0xF8FF)) {
            return;
        }
        KeyEvent k;
        k.text = chars.UTF8String;
        events_.on_key(k);
    }

    /// Sends composed text to the receiver.
    void composition(const CompositionEvent& event) { events_.on_composition(event); }

    /// Turns the input method on or off and stores the caret for the candidate window.
    void set_text_input(bool active, Rect caret) override {
        if (!active && view_.marked != nil) {
            view_.marked = nil;
            [view_.inputContext discardMarkedText];
        }
        view_.textActive = active ? YES : NO;
        view_.caretRect = NSMakeRect(caret.x, caret.y, caret.width, caret.height);
        [view_.inputContext invalidateCharacterCoordinates];
    }

    /// Drops the composed text of the input method.
    void reset_composition() override {
        view_.marked = nil;
        [view_.inputContext discardMarkedText];
    }

    /// Shows the open or save panel as a sheet on this window. The done function runs when the sheet closes.
    void show_file_dialog(const FileDialogOptions& options, std::function<void(FileDialogResult)> done) override {
        @autoreleasepool {
            const FileDialogMode mode = options.mode;
            NSSavePanel* panel = nil;
            if (mode == FileDialogMode::save) {
                panel = [NSSavePanel savePanel];
                if (!options.file_name.empty()) {
                    panel.nameFieldStringValue = to_ns(options.file_name);
                }
            } else {
                NSOpenPanel* open = [NSOpenPanel openPanel];
                open.canChooseFiles = mode == FileDialogMode::open;
                open.canChooseDirectories = mode == FileDialogMode::folder;
                open.allowsMultipleSelection = mode == FileDialogMode::open && options.multiple;
                open.resolvesAliases = YES;
                panel = open;
            }
            panel.canCreateDirectories = YES;
            const std::string title = options.title.empty() ? default_title(mode) : options.title;
            panel.title = to_ns(title);
            panel.message = to_ns(title);
            if (!options.accept_label.empty()) {
                panel.prompt = to_ns(options.accept_label);
            }
            if (!options.folder.empty()) {
                panel.directoryURL = [NSURL fileURLWithPath:to_ns(options.folder.string()) isDirectory:YES];
            }
            if (mode != FileDialogMode::folder) {
                set_allowed_types(panel, filter_extensions(options.filters));
            }
            auto callback = std::make_shared<std::function<void(FileDialogResult)>>(std::move(done));
            __weak NSSavePanel* weak = panel;
            [panel beginSheetModalForWindow:window_
                          completionHandler:^(NSModalResponse response) {
                            FileDialogResult result;
                            NSSavePanel* p = weak;
                            if (response == NSModalResponseOK && p != nil) {
                                if (mode == FileDialogMode::save) {
                                    if (p.URL.path != nil) {
                                        result.paths.emplace_back(p.URL.path.UTF8String);
                                    }
                                } else {
                                    for (NSURL* url in ((NSOpenPanel*)p).URLs) {
                                        if (url.path != nil) {
                                            result.paths.emplace_back(url.path.UTF8String);
                                        }
                                    }
                                }
                            }
                            result.status =
                                result.paths.empty() ? FileDialogStatus::cancelled : FileDialogStatus::chosen;
                            (*callback)(std::move(result));
                          }];
        }
    }

    /// Sends the tree or its changes to NSAccessibility.
    void update_access(const AccessUpdate& update) override {
#if defined(DC_UI_HAS_ACCESSKIT)
        if (access_) {
            access_->update(update, scale_);
        }
#else
        (void)update;
#endif
    }

    /// Tells the accessibility adapter that the window became the key window or stopped being it.
    void set_access_focus(bool focused) {
#if defined(DC_UI_HAS_ACCESSKIT)
        if (access_) {
            access_->set_focused(focused);
        }
#else
        (void)focused;
#endif
    }

    /// Stores the new size and scale and tells the receiver.
    void resized() {
        const NSSize s = view_.bounds.size;
        size_ = {static_cast<f32>(s.width), static_cast<f32>(s.height)};
        scale_ = static_cast<f32>(window_.backingScaleFactor);
        events_.on_resize(size_, scale_);
    }

    /// Asks the receiver if the window can close.
    void close_request() { events_.on_close_request(); }

    /// Sends a step of a drag of files, with the position in view coordinates. On the drop it reads the file URLs
    /// of the pasteboard. Returns true when a widget at the position takes the files.
    bool file_drag(id<NSDraggingInfo> info, DropPhase phase) {
        FileDropEvent e;
        e.phase = phase;
        if (info != nil) {
            const NSPoint p = [view_ convertPoint:info.draggingLocation fromView:nil];
            e.position = {static_cast<f32>(p.x), static_cast<f32>(p.y)};
        }
        if (phase == DropPhase::drop) {
            NSArray* urls = [info.draggingPasteboard readObjectsForClasses:@[ [NSURL class] ]
                                                                   options:@{
                                                                       NSPasteboardURLReadingFileURLsOnlyKey : @YES
                                                                   }];
            for (NSURL* url in urls) {
                if (url.fileURL) {
                    e.files.emplace_back(url.fileSystemRepresentation);
                }
            }
            if (e.files.empty()) {
                e.phase = DropPhase::leave;
                events_.on_file_drop(e);
                return false;
            }
        }
        return events_.on_file_drop(e);
    }

private:
    /// Turns the hot keys of macOS off or on, for example Command+Space for Spotlight. macOS obeys only when the user
    /// permits the program in System Settings, Privacy & Security, Accessibility. Without it, nothing changes. The
    /// hot keys work again when a different program is in front.
    void capture_hot_keys(bool on) {
        if (on && hot_key_token_ == nullptr) {
            hot_key_token_ = PushSymbolicHotKeyMode(kHIHotKeyModeAllDisabled);
        } else if (!on && hot_key_token_ != nullptr) {
            PopSymbolicHotKeyMode(hot_key_token_);
            hot_key_token_ = nullptr;
        }
    }

    WindowEvents& events_;
    Size size_;
    f32 scale_{1};
    NSWindow* window_{nil};
    void* hot_key_token_{nullptr};  ///< The token of PushSymbolicHotKeyMode while the mode is locked.
    WindowMode mode_{WindowMode::normal};
    NSWindowStyleMask normal_style_{0};  ///< The style before the window covered the screen.
    NSRect normal_frame_{};              ///< The place before the window covered the screen.
    DCView* view_{nil};
    DCWindowDelegate* delegate_{nil};
#if defined(DC_UI_HAS_ACCESSKIT)
    std::unique_ptr<AccessKitAdapter> access_;
#endif
};

/// The connection to the Cocoa application.
class CocoaPlatform final : public Platform {
public:
    /// Starts the shared application as a regular app with a Dock icon.
    CocoaPlatform() {
        @autoreleasepool {
            [NSApplication sharedApplication];
            [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
            // The program reads its command line. Without this, macOS also opens each argument as a file.
            [[NSUserDefaults standardUserDefaults] registerDefaults:@{@"NSTreatUnknownArgumentsAsOpen" : @"NO"}];
            // The files of the start come during finishLaunching, so the delegate must be there before.
            delegate_ = [[DCAppDelegate alloc] init];
            delegate_.platform = this;
            NSApp.delegate = delegate_;
            if (!NSApp.running) {
                [NSApp finishLaunching];
            }
            observer_ = [[DCAppearanceObserver alloc] init];
            observer_.platform = this;
            [NSApp addObserver:observer_ forKeyPath:@"effectiveAppearance" options:0 context:nil];
        }
    }

    /// Stops the reports of the appearance and of the files.
    ~CocoaPlatform() override {
        NSApp.delegate = nil;
        delegate_.platform = nullptr;
        observer_.platform = nullptr;
        [NSApp removeObserver:observer_ forKeyPath:@"effectiveAppearance"];
    }

    CocoaPlatform(const CocoaPlatform&) = delete;
    CocoaPlatform& operator=(const CocoaPlatform&) = delete;

    /// Gives the appearance of the app, which is the one of the system.
    [[nodiscard]] std::optional<Mode> system_mode() override {
        @autoreleasepool {
            NSAppearanceName name = [NSApp.effectiveAppearance
                bestMatchFromAppearancesWithNames:@[ NSAppearanceNameAqua, NSAppearanceNameDarkAqua ]];
            return [name isEqualToString:NSAppearanceNameDarkAqua] ? Mode::dark : Mode::light;
        }
    }

    /// Gives "cocoa".
    [[nodiscard]] const char* name() const noexcept override { return "cocoa"; }

    /// Makes and shows a window.
    Result<std::unique_ptr<NativeWindow>> create_window(const WindowOptions& options, WindowEvents& events) override {
        @autoreleasepool {
            return std::unique_ptr<NativeWindow>(std::make_unique<CocoaWindow>(events, options));
        }
    }

    /// Waits for an event up to the timeout, then sends all events in the queue.
    void wait(f64 timeout) override {
        @autoreleasepool {
            NSDate* until = timeout < 0 ? [NSDate distantFuture] : [NSDate dateWithTimeIntervalSinceNow:timeout];
            NSEvent* event = [NSApp nextEventMatchingMask:NSEventMaskAny
                                                untilDate:until
                                                   inMode:NSDefaultRunLoopMode
                                                  dequeue:YES];
            while (event != nil) {
                if (!(event.type == NSEventTypeApplicationDefined && event.subtype == wake_subtype)) {
                    [NSApp sendEvent:event];
                }
                event = [NSApp nextEventMatchingMask:NSEventMaskAny
                                           untilDate:[NSDate distantPast]
                                              inMode:NSDefaultRunLoopMode
                                             dequeue:YES];
            }
            [NSApp updateWindows];
        }
    }

    /// Posts an application-defined event. NSApplication allows this from other threads.
    void wake() override {
        @autoreleasepool {
            NSEvent* event = [NSEvent otherEventWithType:NSEventTypeApplicationDefined
                                                location:NSZeroPoint
                                           modifierFlags:0
                                               timestamp:0
                                            windowNumber:0
                                                 context:nil
                                                 subtype:wake_subtype
                                                   data1:0
                                                   data2:0];
            [NSApp postEvent:event atStart:NO];
        }
    }

    /// Tells that the backend uses the general pasteboard of macOS.
    [[nodiscard]] bool has_clipboard() const noexcept override { return true; }

    /// Gives the plain text of the general pasteboard as UTF-8.
    [[nodiscard]] std::string clipboard_text() override {
        @autoreleasepool {
            NSString* text = [[NSPasteboard generalPasteboard] stringForType:NSPasteboardTypeString];
            return text != nil ? std::string(text.UTF8String) : std::string();
        }
    }

    /// Puts UTF-8 text on the general pasteboard as plain text.
    void set_clipboard_text(const std::string& text) override {
        @autoreleasepool {
            NSPasteboard* board = [NSPasteboard generalPasteboard];
            [board clearContents];
            NSString* value = [[NSString alloc] initWithBytes:text.data()
                                                       length:text.size()
                                                     encoding:NSUTF8StringEncoding];
            if (value != nil) {
                [board setString:value forType:NSPasteboardTypeString];
            }
        }
    }

private:
    DCAppearanceObserver* observer_ = nil;
    DCAppDelegate* delegate_ = nil;  ///< NSApplication does not keep its delegate.
};

/// Starts the Cocoa application.
Result<std::unique_ptr<Platform>> make_platform() {
    return std::unique_ptr<Platform>(std::make_unique<CocoaPlatform>());
}

}  // namespace dc::ui::detail

using dc::ui::DropPhase;
using dc::ui::KeyType;
using dc::ui::PointerButton;
using dc::ui::PointerType;

@implementation DCView

/// Tells Cocoa that y grows down, as in dc_ui.
- (BOOL)isFlipped {
    return YES;
}

/// Lets the view get key events.
- (BOOL)acceptsFirstResponder {
    return YES;
}

/// Lets the first click on an inactive window also go to the widgets.
- (BOOL)acceptsFirstMouse:(NSEvent*)event {
    (void)event;
    return YES;
}

/// Adds a tracking area for mouse moves and the exit of the pointer.
- (void)updateTrackingAreas {
    for (NSTrackingArea* area in self.trackingAreas) {
        [self removeTrackingArea:area];
    }
    const NSTrackingAreaOptions options =
        NSTrackingMouseMoved | NSTrackingMouseEnteredAndExited | NSTrackingActiveInKeyWindow | NSTrackingInVisibleRect;
    [self addTrackingArea:[[NSTrackingArea alloc] initWithRect:NSZeroRect options:options owner:self userInfo:nil]];
    [super updateTrackingAreas];
}

/// Sends a left button press.
- (void)mouseDown:(NSEvent*)event {
    if (self.owner != nullptr) {
        self.owner->mouse(event, PointerType::down, PointerButton::left);
    }
}

/// Sends a left button release.
- (void)mouseUp:(NSEvent*)event {
    if (self.owner != nullptr) {
        self.owner->mouse(event, PointerType::up, PointerButton::left);
    }
}

/// Sends a right button press.
- (void)rightMouseDown:(NSEvent*)event {
    if (self.owner != nullptr) {
        self.owner->mouse(event, PointerType::down, PointerButton::right);
    }
}

/// Sends a right button release.
- (void)rightMouseUp:(NSEvent*)event {
    if (self.owner != nullptr) {
        self.owner->mouse(event, PointerType::up, PointerButton::right);
    }
}

/// Sends a middle button press.
- (void)otherMouseDown:(NSEvent*)event {
    if (self.owner != nullptr) {
        self.owner->mouse(event, PointerType::down, PointerButton::middle);
    }
}

/// Sends a middle button release.
- (void)otherMouseUp:(NSEvent*)event {
    if (self.owner != nullptr) {
        self.owner->mouse(event, PointerType::up, PointerButton::middle);
    }
}

/// Sends a move.
- (void)mouseMoved:(NSEvent*)event {
    if (self.owner != nullptr) {
        self.owner->mouse(event, PointerType::move);
    }
}

/// Starts a drag of files over the view. Gives the copy operation when a widget at the position takes files.
- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)sender {
    if (self.owner == nullptr) {
        return NSDragOperationNone;
    }
    return self.owner->file_drag(sender, DropPhase::enter) ? NSDragOperationCopy : NSDragOperationNone;
}

/// Moves a drag of files over the view.
- (NSDragOperation)draggingUpdated:(id<NSDraggingInfo>)sender {
    if (self.owner == nullptr) {
        return NSDragOperationNone;
    }
    return self.owner->file_drag(sender, DropPhase::move) ? NSDragOperationCopy : NSDragOperationNone;
}

/// Ends a drag of files that left the view or stopped.
- (void)draggingExited:(id<NSDraggingInfo>)sender {
    if (self.owner != nullptr) {
        self.owner->file_drag(sender, DropPhase::leave);
    }
}

/// Gives the dropped files to the widget under the drop point.
- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender {
    if (self.owner == nullptr) {
        return NO;
    }
    return self.owner->file_drag(sender, DropPhase::drop) ? YES : NO;
}

/// Sends a move while the left button is down.
- (void)mouseDragged:(NSEvent*)event {
    [self mouseMoved:event];
}

/// Sends a move while the right button is down.
- (void)rightMouseDragged:(NSEvent*)event {
    [self mouseMoved:event];
}

/// Sends a move while the middle button is down.
- (void)otherMouseDragged:(NSEvent*)event {
    [self mouseMoved:event];
}

/// Sends a leave event.
- (void)mouseExited:(NSEvent*)event {
    if (self.owner != nullptr) {
        self.owner->mouse(event, PointerType::leave);
    }
}

/// Sends a wheel event in lines. Touchpads give precise deltas in points; 16 points are one line.
- (void)scrollWheel:(NSEvent*)event {
    if (self.owner == nullptr) {
        return;
    }
    const f64 unit = event.hasPreciseScrollingDeltas ? 16.0 : 1.0;
    // Cocoa gives positive y for up. dc_ui uses positive y for down.
    const dc::ui::Point wheel{static_cast<f32>(-event.scrollingDeltaX / unit),
                              static_cast<f32>(-event.scrollingDeltaY / unit)};
    self.owner->mouse(event, PointerType::wheel, PointerButton::none, wheel);
}

/// Sends a key press. While a widget takes text, the key also goes to the input method, which sends the text with
/// insertText or composes it with setMarkedText. While the input method composes, it uses all keys.
- (void)keyDown:(NSEvent*)event {
    if (self.owner == nullptr) {
        return;
    }
    if (!self.textActive) {
        self.owner->key(event, KeyType::down, true);
        return;
    }
    if (![self hasMarkedText]) {
        self.owner->key(event, KeyType::down, false);
    }
    // The key event can close the window, which unlinks the view.
    if (self.owner != nullptr) {
        [self interpretKeyEvents:@[ event ]];
    }
}

/// Tells if the input method composes text now.
- (BOOL)hasMarkedText {
    return self.marked.length > 0;
}

/// Gives the range of the composed text. dc_ui keeps the composed text outside the document, so it starts at 0.
- (NSRange)markedRange {
    return self.marked.length > 0 ? NSMakeRange(0, self.marked.length) : NSMakeRange(NSNotFound, 0);
}

/// Gives no selection: dc_ui does not give the document text to the input method.
- (NSRange)selectedRange {
    return NSMakeRange(NSNotFound, 0);
}

/// Stores the composed text and sends it with the caret as a byte offset.
- (void)setMarkedText:(id)string selectedRange:(NSRange)selected replacementRange:(NSRange)replacement {
    (void)replacement;
    NSString* text =
        [string isKindOfClass:[NSAttributedString class]] ? [(NSAttributedString*)string string] : (NSString*)string;
    self.marked = text.length > 0 ? text : nil;
    if (self.owner == nullptr) {
        return;
    }
    dc::ui::CompositionEvent e;
    if (text.length > 0) {
        const NSUInteger at =
            std::min<NSUInteger>(selected.location == NSNotFound ? text.length : selected.location, text.length);
        e.text = text.UTF8String;
        e.caret = std::strlen([text substringToIndex:at].UTF8String);
    }
    self.owner->composition(e);
}

/// Accepts the composed text as it is.
- (void)unmarkText {
    NSString* text = self.marked;
    self.marked = nil;
    if (self.owner != nullptr && text.length > 0) {
        self.owner->composition(dc::ui::CompositionEvent{});
        self.owner->text(text);
    }
}

/// Gives no attributes: dc_ui draws the composed text with an underline of its own.
- (NSArray<NSAttributedStringKey>*)validAttributesForMarkedText {
    return @[];
}

/// Gives no document text to the input method.
- (NSAttributedString*)attributedSubstringForProposedRange:(NSRange)range actualRange:(NSRangePointer)actual {
    (void)range;
    (void)actual;
    return nil;
}

/// Ends the composition and sends the final text as typed text.
- (void)insertText:(id)string replacementRange:(NSRange)replacement {
    (void)replacement;
    NSString* text =
        [string isKindOfClass:[NSAttributedString class]] ? [(NSAttributedString*)string string] : (NSString*)string;
    const bool composing = self.marked.length > 0;
    self.marked = nil;
    if (self.owner == nullptr) {
        return;
    }
    if (composing) {
        self.owner->composition(dc::ui::CompositionEvent{});
    }
    self.owner->text(text);
}

/// Gives no character index: dc_ui does not give the document text to the input method.
- (NSUInteger)characterIndexForPoint:(NSPoint)point {
    (void)point;
    return NSNotFound;
}

/// Gives the caret in screen coordinates. The input method shows its candidate window next to it.
- (NSRect)firstRectForCharacterRange:(NSRange)range actualRange:(NSRangePointer)actual {
    (void)range;
    (void)actual;
    const NSRect in_window = [self convertRect:self.caretRect toView:nil];
    return self.window != nil ? [self.window convertRectToScreen:in_window] : in_window;
}

/// Ignores the commands of keys such as Enter and the arrows: the key event already went to the widgets.
- (void)doCommandBySelector:(SEL)selector {
    (void)selector;
}

/// Sends a key release.
- (void)keyUp:(NSEvent*)event {
    if (self.owner != nullptr) {
        self.owner->key(event, KeyType::up, false);
    }
}

/// Sends the new size when the view changes size, also during a live resize.
- (void)setFrameSize:(NSSize)size {
    [super setFrameSize:size];
    if (self.owner != nullptr) {
        self.owner->resized();
    }
}

@end

@implementation DCWindowDelegate

/// Asks dc_ui, which closes the window itself when it allows the close.
- (BOOL)windowShouldClose:(NSWindow*)sender {
    (void)sender;
    if (self.owner != nullptr) {
        self.owner->close_request();
    }
    return NO;
}

/// Sends the new scale when the window moves to a display with another scale.
- (void)windowDidChangeBackingProperties:(NSNotification*)notification {
    (void)notification;
    if (self.owner != nullptr) {
        self.owner->resized();
    }
}

/// Tells the accessibility adapter that the window is the key window now.
- (void)windowDidBecomeKey:(NSNotification*)notification {
    (void)notification;
    if (self.owner != nullptr) {
        self.owner->set_access_focus(true);
    }
}

/// Tells the accessibility adapter that the window is not the key window now.
- (void)windowDidResignKey:(NSNotification*)notification {
    (void)notification;
    if (self.owner != nullptr) {
        self.owner->set_access_focus(false);
    }
}

@end
