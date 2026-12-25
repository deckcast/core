// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The portals of xdg-desktop-portal that dc_ui uses on Linux, for X11 and Wayland: FileChooser, the file dialog of
/// the desktop, and Settings, which gives the dark or light mode of the desktop. The client talks to the session bus
/// with libdbus, which it loads at run time. Without libdbus, a session bus or a portal service, the dialog reports
/// FileDialogStatus::unavailable and dc_ui shows its own dialog.

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/file_dialog.hpp>
#include <deckcast/ui/theme.hpp>

namespace dc::ui::detail {

struct DBusConnection;
struct DBusMessage;

/// The storage of a DBusError of libdbus. The layout is the public layout of the libdbus ABI.
struct DBusErr {
    const char* name{nullptr};     ///< The name of the error, or nullptr.
    const char* message{nullptr};  ///< The message of the error, or nullptr.
    unsigned int flags{0};         ///< The private bits of libdbus.
    void* padding{nullptr};        ///< The private pointer of libdbus.
};

/// The storage of a DBusMessageIter of libdbus. It is larger than the libdbus struct, so a change of size in a later
/// libdbus stays safe.
struct alignas(alignof(void*)) DBusIter {
    unsigned char data[128]{};  ///< The private state of libdbus.
};

/// The D-Bus type codes that the client uses.
namespace dbus_type {
inline constexpr int byte = 'y';         ///< An 8-bit byte.
inline constexpr int boolean = 'b';      ///< A boolean, sent as a 32-bit number.
inline constexpr int uint32 = 'u';       ///< A 32-bit unsigned number.
inline constexpr int string = 's';       ///< A UTF-8 text.
inline constexpr int object_path = 'o';  ///< An object path.
inline constexpr int array = 'a';        ///< An array.
inline constexpr int variant = 'v';      ///< A variant.
inline constexpr int structure = 'r';    ///< A struct.
inline constexpr int dict_entry = 'e';   ///< A dictionary entry.
}  // namespace dbus_type

/// The functions of libdbus that the portal client and its tests use. They come from libdbus-1.so.3 at run time.
struct DBusApi {
    void (*error_init)(DBusErr*);                                               ///< dbus_error_init
    void (*error_free)(DBusErr*);                                               ///< dbus_error_free
    u32 (*error_is_set)(const DBusErr*);                                        ///< dbus_error_is_set
    DBusConnection* (*bus_get_private)(int, DBusErr*);                          ///< dbus_bus_get_private
    const char* (*bus_get_unique_name)(DBusConnection*);                        ///< dbus_bus_get_unique_name
    void (*bus_add_match)(DBusConnection*, const char*, DBusErr*);              ///< dbus_bus_add_match
    int (*bus_request_name)(DBusConnection*, const char*, unsigned, DBusErr*);  ///< dbus_bus_request_name
    void (*connection_set_exit_on_disconnect)(DBusConnection*, u32);            ///< dbus_connection_set_exit_on_...
    void (*connection_close)(DBusConnection*);                                  ///< dbus_connection_close
    void (*connection_unref)(DBusConnection*);                                  ///< dbus_connection_unref
    DBusMessage* (*connection_send_with_reply_and_block)(DBusConnection*, DBusMessage*, int,
                                                         DBusErr*);  ///< dbus_connection_send_with_reply_and_block
    u32 (*connection_send)(DBusConnection*, DBusMessage*, u32*);     ///< dbus_connection_send
    void (*connection_flush)(DBusConnection*);                       ///< dbus_connection_flush
    u32 (*connection_read_write)(DBusConnection*, int);              ///< dbus_connection_read_write
    u32 (*connection_get_unix_fd)(DBusConnection*, int*);            ///< dbus_connection_get_unix_fd
    DBusMessage* (*connection_pop_message)(DBusConnection*);         ///< dbus_connection_pop_message
    DBusMessage* (*message_new_method_call)(const char*, const char*, const char*,
                                            const char*);                       ///< dbus_message_new_method_call
    DBusMessage* (*message_new_method_return)(DBusMessage*);                    ///< dbus_message_new_method_return
    DBusMessage* (*message_new_signal)(const char*, const char*, const char*);  ///< dbus_message_new_signal
    void (*message_unref)(DBusMessage*);                                        ///< dbus_message_unref
    u32 (*message_is_signal)(DBusMessage*, const char*, const char*);           ///< dbus_message_is_signal
    u32 (*message_is_method_call)(DBusMessage*, const char*,
                                  const char*);                     ///< dbus_message_is_method_call
    const char* (*message_get_path)(DBusMessage*);                  ///< dbus_message_get_path
    const char* (*message_get_sender)(DBusMessage*);                ///< dbus_message_get_sender
    void (*message_iter_init_append)(DBusMessage*, DBusIter*);      ///< dbus_message_iter_init_append
    u32 (*message_iter_append_basic)(DBusIter*, int, const void*);  ///< dbus_message_iter_append_basic
    u32 (*message_iter_append_fixed_array)(DBusIter*, int, const void*,
                                           int);  ///< dbus_message_iter_append_fixed_array
    u32 (*message_iter_open_container)(DBusIter*, int, const char*,
                                       DBusIter*);              ///< dbus_message_iter_open_container
    u32 (*message_iter_close_container)(DBusIter*, DBusIter*);  ///< dbus_message_iter_close_container
    u32 (*message_iter_init)(DBusMessage*, DBusIter*);          ///< dbus_message_iter_init
    int (*message_iter_get_arg_type)(DBusIter*);                ///< dbus_message_iter_get_arg_type
    void (*message_iter_get_basic)(DBusIter*, void*);           ///< dbus_message_iter_get_basic
    u32 (*message_iter_next)(DBusIter*);                        ///< dbus_message_iter_next
    void (*message_iter_recurse)(DBusIter*, DBusIter*);         ///< dbus_message_iter_recurse
    u32 (*threads_init_default)();                              ///< dbus_threads_init_default

    /// Loads libdbus once and gives its functions, or nullptr when the library or a function is missing.
    [[nodiscard]] static const DBusApi* get();
};

/// A value of a D-Bus message, read into a tree. The portal client reads the response with it, and the tests read the
/// request options with it.
struct DBusValue {
    int type{0};                   ///< The D-Bus type code.
    u64 number{0};                 ///< The value of a byte, boolean or uint32.
    std::string text;              ///< The value of a string or an object path.
    std::vector<DBusValue> items;  ///< The items of an array, a struct, a dictionary entry or a variant.

    /// Gives the value of a key in an array of dictionary entries with string keys, or nullptr. The value of a
    /// variant is unwrapped.
    [[nodiscard]] const DBusValue* find(std::string_view key) const;
};

/// Reads the value at an iterator and its children.
[[nodiscard]] DBusValue read_dbus_value(const DBusApi& api, DBusIter& it);

/// Reads all arguments of a message.
[[nodiscard]] std::vector<DBusValue> read_dbus_args(const DBusApi& api, DBusMessage* message);

/// Gives the path of a file URI, for example "file:///home/a%20b" gives "/home/a b". Other schemes give an empty
/// path.
[[nodiscard]] std::filesystem::path path_from_file_uri(std::string_view uri);

/// Gives the local files of a text/uri-list, the format of dragged files on X11 and Wayland: one URI on each line,
/// with CR LF or LF at the end, and comment lines that start with #. Other URIs are left out.
[[nodiscard]] std::vector<std::filesystem::path> paths_from_uri_list(std::string_view list);

/// Gives the object path of a portal request from the unique bus name of the caller and a token, as the portal
/// makes it: ":1.42" and "t" give "/org/freedesktop/portal/desktop/request/1_42/t".
[[nodiscard]] std::string portal_request_path(std::string_view unique_name, std::string_view token);

/// Shows FileChooser dialogs of the portal. Each dialog runs on its own thread, and the done function runs on that
/// thread. The destructor closes the open dialogs and waits for the threads; their done functions do not run.
class PortalFileDialogs {
public:
    /// Makes the client. It connects only when a dialog opens.
    PortalFileDialogs() = default;
    /// Closes the open dialogs and waits for their threads.
    ~PortalFileDialogs();
    PortalFileDialogs(const PortalFileDialogs&) = delete;
    PortalFileDialogs& operator=(const PortalFileDialogs&) = delete;

    /// Opens a dialog. parent is the window handle of the portal, for example "x11:4a00007", or empty.
    void show(const FileDialogOptions& options, std::string parent, std::function<void(FileDialogResult)> done);

private:
    /// Joins the threads that ended.
    void reap();

    struct Job {
        std::thread thread;
        std::atomic<bool> finished{false};
    };
    std::mutex mutex_;
    std::vector<std::unique_ptr<Job>> jobs_;
    std::shared_ptr<std::atomic<bool>> stop_{std::make_shared<std::atomic<bool>>(false)};
};

/// Reads the color scheme of the desktop from the Settings portal, and waits for its changes on a thread. The thread
/// starts with the first call of mode, and sleeps until the portal sends a signal.
class PortalSystemMode {
public:
    /// Stores the function that runs on the thread after each new value.
    explicit PortalSystemMode(std::function<void()> changed);
    /// Stops the thread.
    ~PortalSystemMode();
    PortalSystemMode(const PortalSystemMode&) = delete;
    PortalSystemMode& operator=(const PortalSystemMode&) = delete;

    /// Gives the last value. The first call waits a short time for the portal. When the portal is slow, the call gives
    /// no value, and the changed function runs later. Without a portal, there is never a value.
    [[nodiscard]] std::optional<Mode> mode();

private:
    /// Reads the value, then waits for signals until the destructor runs.
    void run(const DBusApi& api);
    /// Stores a value and tells the waiting call and the changed function.
    void store(std::optional<Mode> mode);

    std::function<void()> changed_;
    std::mutex mutex_;
    std::condition_variable answered_;
    std::optional<Mode> mode_;
    bool answer_{false};               ///< True after the first answer, or when there is no portal.
    std::array<int, 2> stop_{-1, -1};  ///< The pipe that stops the thread.
    std::thread thread_;
};

}  // namespace dc::ui::detail
