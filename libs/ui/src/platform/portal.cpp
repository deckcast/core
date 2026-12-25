// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

/// @file
/// The portal clients. They load libdbus. The FileChooser client sends OpenFile or SaveFile, and waits for the
/// Response signal. The Settings client reads the color scheme, and waits for the SettingChanged signal.

#include <deckcast/base/text.hpp>
#include <deckcast/base/types.hpp>

#include "portal.hpp"

#include <dlfcn.h>
#include <poll.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstring>
#include <utility>

namespace dc::ui::detail {

namespace {

constexpr const char* kPortalName = "org.freedesktop.portal.Desktop";
constexpr const char* kPortalPath = "/org/freedesktop/portal/desktop";
constexpr const char* kChooser = "org.freedesktop.portal.FileChooser";
constexpr const char* kRequest = "org.freedesktop.portal.Request";
constexpr const char* kSettings = "org.freedesktop.portal.Settings";
constexpr const char* kAppearance = "org.freedesktop.appearance";
constexpr const char* kColorScheme = "color-scheme";
constexpr int kSessionBus = 0;
constexpr int kCallTimeoutMs = 30000;
constexpr int kPollMs = 100;
/// The longest time that the thread waits for the first color scheme, and so the longest delay of a quick exit.
constexpr int kModeTimeoutMs = 5000;
/// The longest time that the start of a program waits for the color scheme.
constexpr std::chrono::milliseconds kFirstModeWait{250};

/// Loads one function of libdbus by name into a function pointer.
template <class F>
bool load(void* lib, F& fn, const char* name) {
    fn = reinterpret_cast<F>(dlsym(lib, name));
    return fn != nullptr;
}

/// Loads libdbus and all functions. Returns false when one is missing.
bool load_api(DBusApi& a) {
    void* lib = dlopen("libdbus-1.so.3", RTLD_NOW | RTLD_LOCAL);
    if (lib == nullptr) {
        return false;
    }
    const bool ok =
        load(lib, a.error_init, "dbus_error_init") && load(lib, a.error_free, "dbus_error_free") &&
        load(lib, a.error_is_set, "dbus_error_is_set") && load(lib, a.bus_get_private, "dbus_bus_get_private") &&
        load(lib, a.bus_get_unique_name, "dbus_bus_get_unique_name") &&
        load(lib, a.bus_add_match, "dbus_bus_add_match") && load(lib, a.bus_request_name, "dbus_bus_request_name") &&
        load(lib, a.connection_set_exit_on_disconnect, "dbus_connection_set_exit_on_disconnect") &&
        load(lib, a.connection_close, "dbus_connection_close") &&
        load(lib, a.connection_unref, "dbus_connection_unref") &&
        load(lib, a.connection_send_with_reply_and_block, "dbus_connection_send_with_reply_and_block") &&
        load(lib, a.connection_send, "dbus_connection_send") &&
        load(lib, a.connection_flush, "dbus_connection_flush") &&
        load(lib, a.connection_read_write, "dbus_connection_read_write") &&
        load(lib, a.connection_get_unix_fd, "dbus_connection_get_unix_fd") &&
        load(lib, a.connection_pop_message, "dbus_connection_pop_message") &&
        load(lib, a.message_new_method_call, "dbus_message_new_method_call") &&
        load(lib, a.message_new_method_return, "dbus_message_new_method_return") &&
        load(lib, a.message_new_signal, "dbus_message_new_signal") &&
        load(lib, a.message_unref, "dbus_message_unref") && load(lib, a.message_is_signal, "dbus_message_is_signal") &&
        load(lib, a.message_is_method_call, "dbus_message_is_method_call") &&
        load(lib, a.message_get_path, "dbus_message_get_path") &&
        load(lib, a.message_get_sender, "dbus_message_get_sender") &&
        load(lib, a.message_iter_init_append, "dbus_message_iter_init_append") &&
        load(lib, a.message_iter_append_basic, "dbus_message_iter_append_basic") &&
        load(lib, a.message_iter_append_fixed_array, "dbus_message_iter_append_fixed_array") &&
        load(lib, a.message_iter_open_container, "dbus_message_iter_open_container") &&
        load(lib, a.message_iter_close_container, "dbus_message_iter_close_container") &&
        load(lib, a.message_iter_init, "dbus_message_iter_init") &&
        load(lib, a.message_iter_get_arg_type, "dbus_message_iter_get_arg_type") &&
        load(lib, a.message_iter_get_basic, "dbus_message_iter_get_basic") &&
        load(lib, a.message_iter_next, "dbus_message_iter_next") &&
        load(lib, a.message_iter_recurse, "dbus_message_iter_recurse") &&
        load(lib, a.threads_init_default, "dbus_threads_init_default");
    if (!ok) {
        // Keep the library loaded: unloading libdbus is not safe once a function ran.
        return false;
    }
    a.threads_init_default();
    return true;
}

/// Writes the arguments of a message.
class Writer {
public:
    /// Starts at the end of a message.
    Writer(const DBusApi& api, DBusMessage* message) : api_(api) { api_.message_iter_init_append(message, &it_); }

    /// Writes a string.
    void string(const std::string& value) { string_at(it_, value); }
    /// Writes an object path.
    void object_path(const std::string& value) {
        const char* p = value.c_str();
        api_.message_iter_append_basic(&it_, dbus_type::object_path, &p);
    }
    /// Writes the options dictionary, a{sv}, with a function that adds the entries.
    void options(const std::function<void(Writer&, DBusIter&)>& entries) {
        DBusIter dict;
        api_.message_iter_open_container(&it_, dbus_type::array, "{sv}", &dict);
        entries(*this, dict);
        api_.message_iter_close_container(&it_, &dict);
    }
    /// Adds a string entry to a dictionary.
    void entry_string(DBusIter& dict, const char* key, const std::string& value) {
        entry(dict, key, "s", [&](DBusIter& v) { string_at(v, value); });
    }
    /// Adds a boolean entry to a dictionary.
    void entry_bool(DBusIter& dict, const char* key, bool value) {
        entry(dict, key, "b", [&](DBusIter& v) {
            const u32 b = value ? 1 : 0;
            api_.message_iter_append_basic(&v, dbus_type::boolean, &b);
        });
    }
    /// Adds a byte array entry with a final zero byte, for a path.
    void entry_path(DBusIter& dict, const char* key, const std::string& value) {
        entry(dict, key, "ay", [&](DBusIter& v) {
            DBusIter bytes;
            api_.message_iter_open_container(&v, dbus_type::array, "y", &bytes);
            const char* data = value.c_str();
            api_.message_iter_append_fixed_array(&bytes, dbus_type::byte, &data, static_cast<int>(value.size() + 1));
            api_.message_iter_close_container(&v, &bytes);
        });
    }
    /// Adds the filters entry, a(sa(us)), and the current filter entry, (sa(us)).
    void entry_filters(DBusIter& dict, const std::vector<FileFilter>& filters) {
        entry(dict, "filters", "a(sa(us))", [&](DBusIter& v) {
            DBusIter list;
            api_.message_iter_open_container(&v, dbus_type::array, "(sa(us))", &list);
            for (const FileFilter& f : filters) {
                filter(list, f);
            }
            api_.message_iter_close_container(&v, &list);
        });
        entry(dict, "current_filter", "(sa(us))", [&](DBusIter& v) { filter(v, filters.front()); });
    }

private:
    /// Writes a string at an iterator.
    void string_at(DBusIter& it, const std::string& value) {
        const char* p = value.c_str();
        api_.message_iter_append_basic(&it, dbus_type::string, &p);
    }
    /// Writes one filter, (sa(us)), at an iterator. Kind 0 is a glob pattern.
    void filter(DBusIter& at, const FileFilter& f) {
        DBusIter s;
        api_.message_iter_open_container(&at, dbus_type::structure, nullptr, &s);
        string_at(s, f.name);
        DBusIter patterns;
        api_.message_iter_open_container(&s, dbus_type::array, "(us)", &patterns);
        const std::vector<std::string> all = f.patterns.empty() ? std::vector<std::string>{"*"} : f.patterns;
        for (const std::string& p : all) {
            DBusIter item;
            api_.message_iter_open_container(&patterns, dbus_type::structure, nullptr, &item);
            const u32 glob = 0;
            api_.message_iter_append_basic(&item, dbus_type::uint32, &glob);
            string_at(item, p);
            api_.message_iter_close_container(&patterns, &item);
        }
        api_.message_iter_close_container(&s, &patterns);
        api_.message_iter_close_container(&at, &s);
    }
    /// Writes one dictionary entry with a key and a variant value.
    void entry(DBusIter& dict, const char* key, const char* signature, const std::function<void(DBusIter&)>& value) {
        DBusIter e;
        api_.message_iter_open_container(&dict, dbus_type::dict_entry, nullptr, &e);
        string_at(e, key);
        DBusIter v;
        api_.message_iter_open_container(&e, dbus_type::variant, signature, &v);
        value(v);
        api_.message_iter_close_container(&e, &v);
        api_.message_iter_close_container(&dict, &e);
    }

    const DBusApi& api_;
    DBusIter it_;
};

/// Tells if a D-Bus error means "there is no portal FileChooser", so dc_ui must show its own dialog.
bool means_unavailable(const char* name) {
    if (name == nullptr) {
        return true;
    }
    const std::string_view n(name);
    return n == "org.freedesktop.DBus.Error.ServiceUnknown" || n == "org.freedesktop.DBus.Error.NameHasNoOwner" ||
           n == "org.freedesktop.DBus.Error.UnknownMethod" || n == "org.freedesktop.DBus.Error.UnknownInterface" ||
           n == "org.freedesktop.DBus.Error.UnknownObject" || n == "org.freedesktop.DBus.Error.NotSupported" ||
           n.rfind("org.freedesktop.DBus.Error.Spawn", 0) == 0;
}

using text::hex_digit_value;

/// Gives a new token for each request of the process.
std::string next_token() {
    static std::atomic<unsigned> counter{0};
    return "dc_ui" + std::to_string(++counter);
}

/// Closes and frees a connection at the end of its scope.
struct Closer {
    const DBusApi& api;
    DBusConnection* conn;
    /// Closes and frees the connection.
    ~Closer() {
        api.connection_close(conn);
        api.connection_unref(conn);
    }
};

/// Gives the mode of a color-scheme value. Read puts the value in two variants. The value 1 asks for dark. The value 0
/// is "no preference", which the desktops use for their light look.
std::optional<Mode> mode_of(const DBusValue& value) {
    const DBusValue* v = &value;
    while (v->type == dbus_type::variant && !v->items.empty()) {
        v = &v->items.front();
    }
    if (v->type != dbus_type::uint32) {
        return std::nullopt;
    }
    return v->number == 1 ? Mode::dark : Mode::light;
}

/// Asks the Settings portal for the color scheme. Gives no value when there is no portal or no such setting.
std::optional<Mode> read_color_scheme(const DBusApi& api, DBusConnection* conn) {
    DBusMessage* call = api.message_new_method_call(kPortalName, kPortalPath, kSettings, "Read");
    if (call == nullptr) {
        return std::nullopt;
    }
    {
        Writer w(api, call);
        w.string(kAppearance);
        w.string(kColorScheme);
    }
    DBusErr err;
    api.error_init(&err);
    DBusMessage* reply = api.connection_send_with_reply_and_block(conn, call, kModeTimeoutMs, &err);
    api.message_unref(call);
    if (reply == nullptr) {
        api.error_free(&err);
        return std::nullopt;
    }
    const auto args = read_dbus_args(api, reply);
    api.message_unref(reply);
    return args.empty() ? std::nullopt : mode_of(args.front());
}

/// Sends a request to the portal and waits for its response, or for stop.
FileDialogResult run_request(const DBusApi& api, const FileDialogOptions& options, const std::string& parent,
                             const std::atomic<bool>& stop) {
    DBusErr err;
    api.error_init(&err);
    DBusConnection* conn = api.bus_get_private(kSessionBus, &err);
    if (conn == nullptr) {
        api.error_free(&err);
        return {FileDialogStatus::unavailable, {}, "No D-Bus session bus."};
    }
    api.connection_set_exit_on_disconnect(conn, 0);
    const Closer closer{api, conn};

    const char* unique = api.bus_get_unique_name(conn);
    const std::string token = next_token();
    std::string handle = portal_request_path(unique != nullptr ? unique : "", token);
    /// Adds a match for the Response signal of a request path.
    auto match = [&](const std::string& path) {
        const std::string rule =
            "type='signal',interface='" + std::string(kRequest) + "',member='Response',path='" + path + "'";
        api.bus_add_match(conn, rule.c_str(), nullptr);
    };
    match(handle);

    const bool save = options.mode == FileDialogMode::save;
    DBusMessage* call = api.message_new_method_call(kPortalName, kPortalPath, kChooser, save ? "SaveFile" : "OpenFile");
    if (call == nullptr) {
        return {FileDialogStatus::failed, {}, "Out of memory."};
    }
    {
        Writer w(api, call);
        w.string(parent);
        w.string(options.title.empty() ? default_title(options.mode) : options.title);
        w.options([&](Writer& wr, DBusIter& dict) {
            wr.entry_string(dict, "handle_token", token);
            wr.entry_bool(dict, "modal", true);
            if (!options.accept_label.empty()) {
                wr.entry_string(dict, "accept_label", options.accept_label);
            }
            if (options.mode == FileDialogMode::open && options.multiple) {
                wr.entry_bool(dict, "multiple", true);
            }
            if (options.mode == FileDialogMode::folder) {
                wr.entry_bool(dict, "directory", true);
            }
            if (!options.filters.empty() && options.mode != FileDialogMode::folder) {
                wr.entry_filters(dict, options.filters);
            }
            if (save && !options.file_name.empty()) {
                wr.entry_string(dict, "current_name", options.file_name);
            }
            if (!options.folder.empty()) {
                wr.entry_path(dict, "current_folder", options.folder.string());
            }
        });
    }
    DBusMessage* reply = api.connection_send_with_reply_and_block(conn, call, kCallTimeoutMs, &err);
    api.message_unref(call);
    if (reply == nullptr) {
        FileDialogResult r{means_unavailable(err.name) ? FileDialogStatus::unavailable : FileDialogStatus::failed,
                           {},
                           err.message != nullptr ? err.message : "The portal did not answer."};
        api.error_free(&err);
        return r;
    }
    const auto args = read_dbus_args(api, reply);
    api.message_unref(reply);
    if (!args.empty() && args.front().type == dbus_type::object_path && args.front().text != handle) {
        // A portal older than version 0.9 makes its own request path.
        handle = args.front().text;
        match(handle);
    }

    while (!stop.load()) {
        if (api.connection_read_write(conn, kPollMs) == 0) {
            return {FileDialogStatus::failed, {}, "The D-Bus connection closed."};
        }
        while (DBusMessage* m = api.connection_pop_message(conn)) {
            const char* path = api.message_get_path(m);
            if (api.message_is_signal(m, kRequest, "Response") != 0 && path != nullptr && handle == path) {
                const auto response = read_dbus_args(api, m);
                api.message_unref(m);
                FileDialogResult r;
                const u64 code = !response.empty() ? response.front().number : 2;
                if (code == 1) {
                    r.status = FileDialogStatus::cancelled;
                    return r;
                }
                if (code != 0) {
                    r.status = FileDialogStatus::failed;
                    r.message = "The portal ended the dialog.";
                    return r;
                }
                if (response.size() > 1) {
                    if (const DBusValue* uris = response[1].find("uris")) {
                        for (const DBusValue& u : uris->items) {
                            if (auto p = path_from_file_uri(u.text); !p.empty()) {
                                r.paths.push_back(std::move(p));
                            }
                        }
                    }
                }
                r.status = r.paths.empty() ? FileDialogStatus::cancelled : FileDialogStatus::chosen;
                return r;
            }
            api.message_unref(m);
        }
    }
    // The window closed: close the dialog of the portal.
    if (DBusMessage* close = api.message_new_method_call(kPortalName, handle.c_str(), kRequest, "Close")) {
        api.connection_send(conn, close, nullptr);
        api.connection_flush(conn);
        api.message_unref(close);
    }
    return {FileDialogStatus::cancelled, {}, {}};
}

}  // namespace

/// Loads libdbus on the first call.
const DBusApi* DBusApi::get() {
    static const DBusApi* api = [] {
        static DBusApi loaded{};
        return load_api(loaded) ? &loaded : nullptr;
    }();
    return api;
}

/// Finds a key in an array of dictionary entries.
const DBusValue* DBusValue::find(std::string_view key) const {
    for (const DBusValue& e : items) {
        if (e.type == dbus_type::dict_entry && e.items.size() == 2 && e.items[0].text == key) {
            const DBusValue* v = &e.items[1];
            while (v->type == dbus_type::variant && !v->items.empty()) {
                v = &v->items.front();
            }
            return v;
        }
    }
    return nullptr;
}

/// Reads one value and its children.
DBusValue read_dbus_value(const DBusApi& api, DBusIter& it) {
    DBusValue v;
    v.type = api.message_iter_get_arg_type(&it);
    switch (v.type) {
        case dbus_type::byte: {
            unsigned char b = 0;
            api.message_iter_get_basic(&it, &b);
            v.number = b;
            break;
        }
        case dbus_type::boolean:
        case dbus_type::uint32: {
            u32 n = 0;
            api.message_iter_get_basic(&it, &n);
            v.number = n;
            break;
        }
        case dbus_type::string:
        case dbus_type::object_path: {
            const char* s = nullptr;
            api.message_iter_get_basic(&it, &s);
            v.text = s != nullptr ? s : "";
            break;
        }
        case dbus_type::array:
        case dbus_type::structure:
        case dbus_type::dict_entry:
        case dbus_type::variant: {
            DBusIter sub;
            api.message_iter_recurse(&it, &sub);
            while (api.message_iter_get_arg_type(&sub) != 0) {
                v.items.push_back(read_dbus_value(api, sub));
                api.message_iter_next(&sub);
            }
            break;
        }
        default: break;
    }
    return v;
}

/// Reads all arguments of a message.
std::vector<DBusValue> read_dbus_args(const DBusApi& api, DBusMessage* message) {
    std::vector<DBusValue> args;
    DBusIter it;
    if (api.message_iter_init(message, &it) == 0) {
        return args;
    }
    do {
        args.push_back(read_dbus_value(api, it));
    } while (api.message_iter_next(&it) != 0);
    return args;
}

/// Gives the local files of a text/uri-list.
std::vector<std::filesystem::path> paths_from_uri_list(std::string_view list) {
    std::vector<std::filesystem::path> out;
    while (!list.empty()) {
        const usize end = std::min(list.find('\n'), list.size());
        std::string_view line = list.substr(0, end);
        list.remove_prefix(std::min(end + 1, list.size()));
        while (!line.empty() && (line.back() == '\r' || line.back() == '\0' || line.back() == ' ')) {
            line.remove_suffix(1);
        }
        if (line.empty() || line.front() == '#') {
            continue;
        }
        if (auto p = path_from_file_uri(line); !p.empty()) {
            out.push_back(std::move(p));
        }
    }
    return out;
}

/// Decodes a file URI.
std::filesystem::path path_from_file_uri(std::string_view uri) {
    constexpr std::string_view scheme = "file://";
    if (uri.size() < scheme.size() || uri.compare(0, scheme.size(), scheme) != 0) {
        return {};
    }
    std::string_view rest = uri.substr(scheme.size());
    if (!rest.empty() && rest.front() != '/') {
        // Skip a host name such as "localhost".
        const usize slash = rest.find('/');
        if (slash == std::string_view::npos) {
            return {};
        }
        rest = rest.substr(slash);
    }
    std::string out;
    out.reserve(rest.size());
    for (usize i = 0; i < rest.size(); ++i) {
        if (rest[i] == '%' && i + 2 < rest.size()) {
            const int hi = hex_digit_value(rest[i + 1]);
            const int lo = hex_digit_value(rest[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>(hi * 16 + lo));
                i += 2;
                continue;
            }
        }
        out.push_back(rest[i]);
    }
    return std::filesystem::path(out);
}

/// Makes the request path of the portal.
std::string portal_request_path(std::string_view unique_name, std::string_view token) {
    std::string sender(unique_name);
    if (!sender.empty() && sender.front() == ':') {
        sender.erase(0, 1);
    }
    for (char& c : sender) {
        if (c == '.') {
            c = '_';
        }
    }
    return std::string(kPortalPath) + "/request/" + sender + "/" + std::string(token);
}

/// Closes the open dialogs and waits for their threads.
PortalFileDialogs::~PortalFileDialogs() {
    stop_->store(true);
    std::lock_guard lock(mutex_);
    for (auto& job : jobs_) {
        if (job->thread.joinable()) {
            job->thread.join();
        }
    }
}

/// Joins the threads that ended. Call it with the mutex held.
void PortalFileDialogs::reap() {
    for (auto it = jobs_.begin(); it != jobs_.end();) {
        if ((*it)->finished.load()) {
            (*it)->thread.join();
            it = jobs_.erase(it);
        } else {
            ++it;
        }
    }
}

/// Starts a thread for a dialog.
void PortalFileDialogs::show(const FileDialogOptions& options, std::string parent,
                             std::function<void(FileDialogResult)> done) {
    const DBusApi* api = DBusApi::get();
    if (api == nullptr) {
        done({FileDialogStatus::unavailable, {}, "libdbus is not installed."});
        return;
    }
    std::lock_guard lock(mutex_);
    reap();
    auto job = std::make_unique<Job>();
    Job* raw = job.get();
    raw->thread = std::thread([api, options, parent = std::move(parent), done = std::move(done), stop = stop_, raw] {
        FileDialogResult result = run_request(*api, options, parent, *stop);
        if (!stop->load()) {
            done(std::move(result));
        }
        raw->finished.store(true);
    });
    jobs_.push_back(std::move(job));
}

/// Stores the function.
PortalSystemMode::PortalSystemMode(std::function<void()> changed) : changed_(std::move(changed)) {}

/// Wakes the thread with a byte in the pipe, and waits for its end.
PortalSystemMode::~PortalSystemMode() {
    if (thread_.joinable()) {
        const char byte = 1;
        [[maybe_unused]] const ssize_t n = write(stop_[1], &byte, 1);
        thread_.join();
    }
    for (const int end : stop_) {
        if (end >= 0) {
            close(end);
        }
    }
}

/// Starts the thread on the first call.
std::optional<Mode> PortalSystemMode::mode() {
    std::unique_lock lock{mutex_};
    if (!thread_.joinable() && !answer_) {
        const DBusApi* api = DBusApi::get();
        if (api == nullptr || pipe(stop_.data()) != 0) {
            answer_ = true;
            return std::nullopt;
        }
        thread_ = std::thread([this, api] { run(*api); });
        answered_.wait_for(lock, kFirstModeWait, [this] { return answer_; });
    }
    return mode_;
}

/// Tells the changed function outside of the lock, because it can call mode.
void PortalSystemMode::store(std::optional<Mode> mode) {
    {
        const std::lock_guard lock{mutex_};
        mode_ = mode;
        answer_ = true;
    }
    answered_.notify_all();
    changed_();
}

/// Adds the match before the first read, so that no change gets lost between the two.
void PortalSystemMode::run(const DBusApi& api) {
    DBusConnection* conn = api.bus_get_private(kSessionBus, nullptr);
    if (conn == nullptr) {
        store(std::nullopt);
        return;
    }
    const Closer closer{api, conn};
    api.connection_set_exit_on_disconnect(conn, 0);
    const std::string rule =
        "type='signal',interface='" + std::string(kSettings) + "',member='SettingChanged',arg0='" + kAppearance + "'";
    api.bus_add_match(conn, rule.c_str(), nullptr);
    store(read_color_scheme(api, conn));

    int bus = -1;
    if (api.connection_get_unix_fd(conn, &bus) == 0) {
        return;
    }
    // Read the messages first: some can be in the queue since the call above.
    while (api.connection_read_write(conn, 0) != 0) {
        while (DBusMessage* m = api.connection_pop_message(conn)) {
            if (api.message_is_signal(m, kSettings, "SettingChanged") != 0) {
                const auto args = read_dbus_args(api, m);
                if (args.size() == 3 && args[0].text == kAppearance && args[1].text == kColorScheme) {
                    store(mode_of(args[2]));
                }
            }
            api.message_unref(m);
        }
        std::array<pollfd, 2> wait{{{bus, POLLIN, 0}, {stop_[0], POLLIN, 0}}};
        if (poll(wait.data(), wait.size(), -1) < 0 && errno != EINTR) {
            return;
        }
        if (wait[1].revents != 0) {
            return;
        }
    }
}

}  // namespace dc::ui::detail
