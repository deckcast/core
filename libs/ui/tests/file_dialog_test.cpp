// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

/// @file
/// Tests of the file dialogs: the patterns and the folder list, the dc_ui dialog, the choice between the dialog of
/// the system and the dc_ui dialog, and the FileChooser portal client with a fake portal on a private session bus.

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/ui.hpp>

#include "test_util.hpp"

#if defined(DC_UI_TEST_PORTAL)
#include <unistd.h>

#include <csignal>

#include "platform/portal.hpp"
#endif

namespace dc::ui {
namespace {

namespace fs = std::filesystem;
using test::key;

/// A temporary folder that is removed at the end of the test.
class TempFolder {
public:
    /// Makes an empty folder with a name from the test.
    explicit TempFolder(const std::string& name) {
        path_ = fs::temp_directory_path() / ("dc_ui_file_dialog_" + name + "_" + std::to_string(std::rand()));
        fs::remove_all(path_);
        fs::create_directories(path_);
    }
    /// Removes the folder.
    ~TempFolder() {
        std::error_code ec;
        fs::remove_all(path_, ec);
    }
    TempFolder(const TempFolder&) = delete;
    TempFolder& operator=(const TempFolder&) = delete;

    /// Gives the path.
    [[nodiscard]] const fs::path& path() const noexcept { return path_; }

    /// Writes a file with some bytes.
    void file(const std::string& name, usize bytes = 3) const {
        std::ofstream out(path_ / name, std::ios::binary);
        out << std::string(bytes, 'x');
    }
    /// Makes a folder.
    void folder(const std::string& name) const { fs::create_directories(path_ / name); }

private:
    fs::path path_;
};

/// Gives the names of entries in order.
std::vector<std::string> names(const std::vector<FolderEntry>& entries) {
    std::vector<std::string> list;
    for (const FolderEntry& e : entries) {
        list.push_back(e.name);
    }
    return list;
}

/// Gives the row of a name in the browser, or no_row.
usize row_of(const FileBrowser& browser, const std::string& name) {
    const auto& entries = browser.entries();
    for (usize i = 0; i < entries.size(); ++i) {
        if (entries[i].name == name) {
            return i;
        }
    }
    return RowList::no_row;
}

/// A root with a button, large enough for the dialog.
struct Fixture {
    Root root{test::floor_dark()};
    /// Puts a button in the root and does the first layout.
    Fixture() {
        root.set_content(std::make_unique<Button>("Open"));
        root.layout({1000, 700});
    }
    /// Gives the browser of the top dialog.
    FileBrowser& browser(Dialog& d) { return static_cast<FileBrowser&>(*d.children().front()); }
};

/// Checks the glob patterns: stars, question marks and case.
TEST(FileDialog, MatchesPatterns) {
    EXPECT_TRUE(matches_pattern("Track 01.FLAC", "*.flac"));
    EXPECT_TRUE(matches_pattern("a.mp3", "?.mp3"));
    EXPECT_FALSE(matches_pattern("ab.mp3", "?.mp3"));
    EXPECT_TRUE(matches_pattern("mix.tar.gz", "*.gz"));
    EXPECT_TRUE(matches_pattern("anything", "*"));
    EXPECT_TRUE(matches_pattern("cover.jpeg", "cover.*"));
    EXPECT_FALSE(matches_pattern("cover", "cover.*"));
    EXPECT_TRUE(matches_pattern("a*b", "a*b"));
    EXPECT_FALSE(matches_pattern("song.flac.part", "*.flac"));

    const FileFilter audio{"Audio", {"*.flac", "*.mp3"}};
    EXPECT_TRUE(matches_filter("x.mp3", audio));
    EXPECT_FALSE(matches_filter("x.wav", audio));
    EXPECT_TRUE(matches_filter("x.wav", FileFilter{"All", {}}));
    EXPECT_EQ(default_extension(audio), ".flac");
    EXPECT_EQ(default_extension(FileFilter{"Any", {"*"}}), "");
    EXPECT_EQ(default_extension(FileFilter{"Odd", {"*.f?ac"}}), "");
}

/// Checks the order of a folder list (folders first, names without case, numbers by value) and the options.
TEST(FileDialog, ListFolderSortsAndFilters) {
    TempFolder t("list");
    t.file("Track 10.flac", 2000);
    t.file("track 2.flac");
    t.file("a.mp3");
    t.file("notes.txt");
    t.file(".hidden");
    t.folder("b sets");
    t.folder("A crates");

    auto all = list_folder(t.path());
    ASSERT_TRUE(all.ok());
    EXPECT_EQ(names(all.value()),
              (std::vector<std::string>{"A crates", "b sets", "a.mp3", "notes.txt", "track 2.flac", "Track 10.flac"}));
    EXPECT_TRUE(all.value()[0].folder);
    EXPECT_EQ(all.value()[5].size, 2000u);
    EXPECT_GT(all.value()[5].modified, 1600000000);

    const FileFilter flac{"FLAC", {"*.flac"}};
    auto filtered = list_folder(t.path(), {&flac, false, false});
    ASSERT_TRUE(filtered.ok());
    EXPECT_EQ(names(filtered.value()),
              (std::vector<std::string>{"A crates", "b sets", "track 2.flac", "Track 10.flac"}));

    auto folders = list_folder(t.path(), {nullptr, true, false});
    ASSERT_TRUE(folders.ok());
    EXPECT_EQ(names(folders.value()), (std::vector<std::string>{"A crates", "b sets"}));

    auto hidden = list_folder(t.path(), {nullptr, false, true});
    ASSERT_TRUE(hidden.ok());
    EXPECT_EQ(hidden.value().size(), 7u);

    auto missing = list_folder(t.path() / "nope");
    ASSERT_FALSE(missing.ok());
    EXPECT_EQ(missing.error().code, ErrorCode::not_found);
}

/// Checks that the places start with Home and include the roots.
TEST(FileDialog, PlacesHaveHomeAndRoot) {
    const auto places = file_places();
    ASSERT_FALSE(places.empty());
#if !defined(_WIN32)
    EXPECT_EQ(places.front().name, "Home");
    bool root = false;
    for (const FilePlace& p : places) {
        root = root || p.path == fs::path("/");
    }
    EXPECT_TRUE(root);
#endif
}

/// Opens a file with the dc_ui dialog: Enter on a folder opens it, Enter on a file chooses it.
TEST(FileDialog, OpenWithKeys) {
    TempFolder t("open");
    t.folder("crates");
    t.file("crates/set.m3u");
    t.file("song.flac");
    Fixture f;
    std::optional<FileDialogResult> result;
    FileDialogOptions o;
    o.folder = t.path();
    Dialog& d = FileDialog::show(f.root.context(), o, [&result](FileDialogResult r) { result = std::move(r); });
    f.root.layout({1000, 700});
    EXPECT_EQ(d.title(), "Open");
    FileBrowser& b = f.browser(d);
    EXPECT_EQ(b.folder(), t.path());
    EXPECT_EQ(f.root.focused(), &b.table());
    b.table().select(f.root.context(), row_of(b, "crates"));
    key(f.root, Key::enter);
    EXPECT_EQ(b.folder(), t.path() / "crates");
    EXPECT_FALSE(result);
    key(f.root, Key::down);
    key(f.root, Key::enter);
    ASSERT_TRUE(result);
    EXPECT_EQ(result->status, FileDialogStatus::chosen);
    EXPECT_EQ(result->paths, std::vector<fs::path>{t.path() / "crates" / "set.m3u"});
    EXPECT_EQ(f.root.popup_count(), 0u);
}

/// Types names in the open dialog: a folder name opens the folder, a missing file shows an error, and the Up button
/// goes to the parent.
TEST(FileDialog, OpenTypedNames) {
    TempFolder t("typed");
    t.folder("sub");
    t.file("sub/a.wav");
    Fixture f;
    std::optional<FileDialogResult> result;
    FileDialogOptions o;
    o.folder = t.path();
    Dialog& d = FileDialog::show(f.root.context(), o, [&result](FileDialogResult r) { result = std::move(r); });
    FileBrowser& b = f.browser(d);
    ASSERT_NE(b.name_field(), nullptr);
    b.name_field()->set_text("sub");
    EXPECT_TRUE(b.resolve(f.root.context()).empty());
    EXPECT_EQ(b.folder(), t.path() / "sub");
    EXPECT_EQ(b.name_field()->text(), "");
    b.name_field()->set_text("missing.wav");
    EXPECT_TRUE(b.resolve(f.root.context()).empty());
    EXPECT_NE(b.error().find("does not exist"), std::string::npos);
    b.name_field()->set_text("a.wav");
    EXPECT_EQ(b.resolve(f.root.context()), std::vector<fs::path>{t.path() / "sub" / "a.wav"});
    b.go_up(f.root.context());
    EXPECT_EQ(b.folder(), t.path());
    key(f.root, Key::escape);
    ASSERT_TRUE(result);
    EXPECT_EQ(result->status, FileDialogStatus::cancelled);
}

/// Chooses more than one file with Ctrl+A.
TEST(FileDialog, OpenMultiple) {
    TempFolder t("multi");
    t.file("1.flac");
    t.file("2.flac");
    t.file("skip.txt");
    Fixture f;
    std::optional<FileDialogResult> result;
    FileDialogOptions o;
    o.folder = t.path();
    o.multiple = true;
    o.filters = {{"FLAC", {"*.flac"}}, {"All files", {}}};
    Dialog& d = FileDialog::show(f.root.context(), o, [&result](FileDialogResult r) { result = std::move(r); });
    FileBrowser& b = f.browser(d);
    ASSERT_NE(b.filter_dropdown(), nullptr);
    EXPECT_EQ(b.entries().size(), 2u);
    KeyEvent all;
    all.character = 'a';
    all.modifiers = mod_control;
    f.root.dispatch(all);
    EXPECT_EQ(b.name_field()->text(), "\"1.flac\" \"2.flac\"");
    key(f.root, Key::enter, mod_none);
    // Enter in the table activates the cursor row; with two files selected the dialog gives both.
    ASSERT_TRUE(result);
    EXPECT_EQ(result->paths.size(), 2u);
}

/// Saves a file: the filter adds the extension, and a file that exists asks first.
TEST(FileDialog, SaveAsksBeforeReplace) {
    TempFolder t("save");
    t.file("mix.m3u");
    Fixture f;
    std::optional<FileDialogResult> result;
    FileDialogOptions o;
    o.mode = FileDialogMode::save;
    o.folder = t.path();
    o.file_name = "new";
    o.filters = {{"Playlist", {"*.m3u"}}};
    Dialog& d = FileDialog::show(f.root.context(), o, [&result](FileDialogResult r) { result = std::move(r); });
    EXPECT_EQ(d.title(), "Save");
    FileBrowser& b = f.browser(d);
    EXPECT_EQ(f.root.focused(), b.name_field());
    EXPECT_EQ(b.resolve(f.root.context()), std::vector<fs::path>{t.path() / "new.m3u"});

    b.name_field()->set_text("mix");
    key(f.root, Key::enter);
    EXPECT_FALSE(result);
    ASSERT_EQ(f.root.popup_count(), 2u);
    key(f.root, Key::escape);  // Cancel on the question keeps the file dialog.
    EXPECT_EQ(f.root.popup_count(), 1u);
    EXPECT_FALSE(result);
    key(f.root, Key::enter);
    ASSERT_EQ(f.root.popup_count(), 2u);
    key(f.root, Key::enter);  // Replace.
    ASSERT_TRUE(result);
    EXPECT_EQ(result->status, FileDialogStatus::chosen);
    EXPECT_EQ(result->paths, std::vector<fs::path>{t.path() / "mix.m3u"});
    EXPECT_EQ(f.root.popup_count(), 0u);
}

/// Chooses a folder: the selected folder, or the folder on view.
TEST(FileDialog, ChooseFolder) {
    TempFolder t("folder");
    t.folder("Music");
    t.file("x.flac");
    Fixture f;
    std::optional<FileDialogResult> result;
    FileDialogOptions o;
    o.mode = FileDialogMode::folder;
    o.folder = t.path();
    Dialog& d = FileDialog::show(f.root.context(), o, [&result](FileDialogResult r) { result = std::move(r); });
    FileBrowser& b = f.browser(d);
    EXPECT_EQ(b.name_field(), nullptr);
    EXPECT_EQ(names(b.entries()), std::vector<std::string>{"Music"});
    EXPECT_EQ(b.resolve(f.root.context()), std::vector<fs::path>{t.path()});
    b.table().select(f.root.context(), 0);
    EXPECT_EQ(b.resolve(f.root.context()), std::vector<fs::path>{t.path() / "Music"});
}

/// Uses the dialog of the system when there is one, and the dc_ui dialog when it reports unavailable.
TEST(FileDialog, NativeFirstThenFallback) {
    Fixture f;
    FileDialogStatus native_status = FileDialogStatus::chosen;
    int native_calls = 0;
    f.root.context().set_native_file_dialog(
        [&](const FileDialogOptions& o, std::function<void(FileDialogResult)> done) {
            ++native_calls;
            EXPECT_EQ(o.title, "Pick");
            done({native_status, {fs::path("/tmp/a.flac")}, {}});
        });
    std::optional<FileDialogResult> result;
    FileDialogOptions o;
    o.title = "Pick";
    show_file_dialog(f.root.context(), o, [&result](FileDialogResult r) { result = std::move(r); });
    ASSERT_TRUE(result);
    EXPECT_EQ(result->status, FileDialogStatus::chosen);
    EXPECT_EQ(f.root.popup_count(), 0u);

    result.reset();
    native_status = FileDialogStatus::unavailable;
    show_file_dialog(f.root.context(), o, [&result](FileDialogResult r) { result = std::move(r); });
    EXPECT_FALSE(result);
    EXPECT_EQ(f.root.popup_count(), 1u);
    key(f.root, Key::escape);
    ASSERT_TRUE(result);
    EXPECT_EQ(result->status, FileDialogStatus::cancelled);

    o.native = false;
    show_file_dialog(f.root.context(), o, [](FileDialogResult) {});
    EXPECT_EQ(native_calls, 2);
    EXPECT_EQ(f.root.popup_count(), 1u);
}

#if defined(DC_UI_TEST_PORTAL)

/// Checks the decoding of file URIs and the request path of the portal.
TEST(Portal, UrisAndRequestPath) {
    using detail::path_from_file_uri;
    EXPECT_EQ(path_from_file_uri("file:///home/dj/My%20Set%2Fv2.m3u"), fs::path("/home/dj/My Set/v2.m3u"));
    EXPECT_EQ(path_from_file_uri("file://localhost/tmp/a.flac"), fs::path("/tmp/a.flac"));
    EXPECT_EQ(path_from_file_uri("file:///caf%C3%A9"), fs::path("/caf\xC3\xA9"));
    EXPECT_EQ(path_from_file_uri("file:///100%"), fs::path("/100%"));
    EXPECT_TRUE(path_from_file_uri("https://example.com/a").empty());
    EXPECT_EQ(detail::portal_request_path(":1.42", "dc_ui7"), "/org/freedesktop/portal/desktop/request/1_42/dc_ui7");
}

/// A private session bus from dbus-daemon, for the whole test program. libdbus reads the bus address once, so all
/// portal tests share it.
class PrivateBus {
public:
    /// Starts dbus-daemon, or leaves the address empty when it is not installed.
    static PrivateBus& get() {
        static PrivateBus bus;
        return bus;
    }
    /// Tells if the bus runs.
    [[nodiscard]] bool ok() const noexcept { return pid_ > 0; }
    /// Gives back the bus address that the program had before, for the tests that follow. libdbus keeps the private
    /// address that it read first.
    void restore() const {
        if (had_address_) {
            setenv("DBUS_SESSION_BUS_ADDRESS", old_address_.c_str(), 1);
        } else {
            unsetenv("DBUS_SESSION_BUS_ADDRESS");
        }
    }

private:
    /// Starts the daemon and sets DBUS_SESSION_BUS_ADDRESS.
    PrivateBus() {
        // A bus with no service folders, so that an installed portal does not start on it.
        config_ = fs::temp_directory_path() / ("dc_ui_bus_" + std::to_string(::getpid()) + ".conf");
        std::ofstream(config_) << "<!DOCTYPE busconfig PUBLIC \"-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN\" "
                                  "\"http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd\">\n"
                                  "<busconfig><type>session</type><listen>unix:tmpdir=/tmp</listen>"
                                  "<auth>EXTERNAL</auth><policy context=\"default\">"
                                  "<allow send_destination=\"*\" eavesdrop=\"true\"/><allow eavesdrop=\"true\"/>"
                                  "<allow own=\"*\"/></policy></busconfig>\n";
        const std::string command =
            "dbus-daemon --config-file=" + config_.string() + " --fork --print-address=1 --print-pid=1 2>/dev/null";
        FILE* out = popen(command.c_str(), "r");
        if (out == nullptr) {
            return;
        }
        char address[512] = {};
        char pid[64] = {};
        const bool read =
            std::fgets(address, sizeof(address), out) != nullptr && std::fgets(pid, sizeof(pid), out) != nullptr;
        pclose(out);
        if (!read) {
            return;
        }
        std::string a(address);
        while (!a.empty() && (a.back() == '\n' || a.back() == '\r')) {
            a.pop_back();
        }
        if (const char* old = std::getenv("DBUS_SESSION_BUS_ADDRESS")) {
            had_address_ = true;
            old_address_ = old;
        }
        setenv("DBUS_SESSION_BUS_ADDRESS", a.c_str(), 1);
        pid_ = std::atoi(pid);
    }
    /// Stops the daemon and removes its configuration.
    ~PrivateBus() {
        if (pid_ > 0) {
            kill(pid_, SIGTERM);
        }
        std::error_code ec;
        fs::remove(config_, ec);
    }

    fs::path config_;
    int pid_{0};
    bool had_address_{false};
    std::string old_address_;
};

/// A fake FileChooser portal on the private bus. It records each request and answers with fixed URIs.
class FakePortal {
public:
    /// Connects, takes the portal name and starts the thread.
    explicit FakePortal(std::vector<std::string> uris, u32 response = 0)
        : api_(*detail::DBusApi::get()), uris_(std::move(uris)), response_(response) {
        detail::DBusErr err;
        api_.error_init(&err);
        conn_ = api_.bus_get_private(0, &err);
        api_.error_free(&err);
        if (conn_ == nullptr) {
            return;
        }
        api_.connection_set_exit_on_disconnect(conn_, 0);
        api_.bus_request_name(conn_, "org.freedesktop.portal.Desktop", 4, nullptr);
        thread_ = std::thread([this] { serve(); });
    }
    /// Stops the thread and disconnects.
    ~FakePortal() {
        stop_.store(true);
        if (thread_.joinable()) {
            thread_.join();
        }
        if (conn_ != nullptr) {
            api_.connection_close(conn_);
            api_.connection_unref(conn_);
        }
    }
    FakePortal(const FakePortal&) = delete;
    FakePortal& operator=(const FakePortal&) = delete;

    /// Tells if the portal is on the bus.
    [[nodiscard]] bool ok() const noexcept { return conn_ != nullptr; }
    /// Changes the color scheme. With notify, the thread also sends the signal of the Settings portal.
    void set_scheme(u32 value, bool notify) {
        scheme_.store(value);
        notify_.store(notify);
    }
    /// Gives the method of the last request.
    std::string method() {
        std::lock_guard lock(mutex_);
        return method_;
    }
    /// Gives the arguments of the last request.
    std::vector<detail::DBusValue> args() {
        std::lock_guard lock(mutex_);
        return args_;
    }

private:
    /// Answers requests until stop.
    void serve() {
        while (!stop_.load()) {
            api_.connection_read_write(conn_, 20);
            if (notify_.exchange(false)) {
                send_scheme();
            }
            while (detail::DBusMessage* m = api_.connection_pop_message(conn_)) {
                const char* iface = "org.freedesktop.portal.FileChooser";
                const bool open = api_.message_is_method_call(m, iface, "OpenFile") != 0;
                const bool save = api_.message_is_method_call(m, iface, "SaveFile") != 0;
                if (open || save) {
                    answer(m, open ? "OpenFile" : "SaveFile");
                }
                if (api_.message_is_method_call(m, kSettings, "Read") != 0) {
                    answer_scheme(m);
                }
                api_.message_unref(m);
            }
        }
    }
    /// Appends the color scheme to a message in a number of variants.
    void append_scheme(detail::DBusIter& at, int variants) {
        if (variants == 0) {
            const u32 value = scheme_.load();
            api_.message_iter_append_basic(&at, 'u', &value);
            return;
        }
        detail::DBusIter variant;
        api_.message_iter_open_container(&at, 'v', variants == 1 ? "u" : "v", &variant);
        append_scheme(variant, variants - 1);
        api_.message_iter_close_container(&at, &variant);
    }
    /// Sends the SettingChanged signal with the value.
    void send_scheme() {
        detail::DBusMessage* signal =
            api_.message_new_signal("/org/freedesktop/portal/desktop", kSettings, "SettingChanged");
        detail::DBusIter it;
        api_.message_iter_init_append(signal, &it);
        for (const char* text : {"org.freedesktop.appearance", "color-scheme"}) {
            api_.message_iter_append_basic(&it, 's', &text);
        }
        append_scheme(it, 1);
        api_.connection_send(conn_, signal, nullptr);
        api_.connection_flush(conn_);
        api_.message_unref(signal);
    }
    /// Answers Read with the value in two variants, as the portal does.
    void answer_scheme(detail::DBusMessage* m) {
        detail::DBusMessage* reply = api_.message_new_method_return(m);
        detail::DBusIter it;
        api_.message_iter_init_append(reply, &it);
        append_scheme(it, 2);
        api_.connection_send(conn_, reply, nullptr);
        api_.connection_flush(conn_);
        api_.message_unref(reply);
    }
    /// Records a request, returns its handle and sends the Response signal.
    void answer(detail::DBusMessage* m, const char* method) {
        auto args = detail::read_dbus_args(api_, m);
        std::string token = "t";
        if (args.size() == 3) {
            if (const auto* t = args[2].find("handle_token")) {
                token = t->text;
            }
        }
        const char* sender = api_.message_get_sender(m);
        const std::string handle = detail::portal_request_path(sender != nullptr ? sender : "", token);
        {
            std::lock_guard lock(mutex_);
            method_ = method;
            args_ = std::move(args);
        }
        detail::DBusMessage* reply = api_.message_new_method_return(m);
        detail::DBusIter it;
        api_.message_iter_init_append(reply, &it);
        const char* h = handle.c_str();
        api_.message_iter_append_basic(&it, 'o', &h);
        api_.connection_send(conn_, reply, nullptr);
        api_.message_unref(reply);

        detail::DBusMessage* signal =
            api_.message_new_signal(handle.c_str(), "org.freedesktop.portal.Request", "Response");
        api_.message_iter_init_append(signal, &it);
        api_.message_iter_append_basic(&it, 'u', &response_);
        detail::DBusIter dict;
        api_.message_iter_open_container(&it, 'a', "{sv}", &dict);
        detail::DBusIter entry;
        api_.message_iter_open_container(&dict, 'e', nullptr, &entry);
        const char* key = "uris";
        api_.message_iter_append_basic(&entry, 's', &key);
        detail::DBusIter variant;
        api_.message_iter_open_container(&entry, 'v', "as", &variant);
        detail::DBusIter list;
        api_.message_iter_open_container(&variant, 'a', "s", &list);
        for (const std::string& u : uris_) {
            const char* s = u.c_str();
            api_.message_iter_append_basic(&list, 's', &s);
        }
        api_.message_iter_close_container(&variant, &list);
        api_.message_iter_close_container(&entry, &variant);
        api_.message_iter_close_container(&dict, &entry);
        api_.message_iter_close_container(&it, &dict);
        api_.connection_send(conn_, signal, nullptr);
        api_.connection_flush(conn_);
        api_.message_unref(signal);
    }

    static constexpr const char* kSettings = "org.freedesktop.portal.Settings";
    const detail::DBusApi& api_;
    std::atomic<u32> scheme_{0};
    std::atomic<bool> notify_{false};
    detail::DBusConnection* conn_{nullptr};
    std::vector<std::string> uris_;
    u32 response_;
    std::thread thread_;
    std::atomic<bool> stop_{false};
    std::mutex mutex_;
    std::string method_;
    std::vector<detail::DBusValue> args_;
};

/// Runs one portal dialog and waits for its result.
FileDialogResult run_portal(const FileDialogOptions& options) {
    std::mutex mutex;
    std::condition_variable cv;
    std::optional<FileDialogResult> result;
    detail::PortalFileDialogs dialogs;
    dialogs.show(options, "x11:1a", [&](FileDialogResult r) {
        std::lock_guard lock(mutex);
        result = std::move(r);
        cv.notify_all();
    });
    std::unique_lock lock(mutex);
    cv.wait_for(lock, std::chrono::seconds(10), [&] { return result.has_value(); });
    return result.value_or(FileDialogResult{FileDialogStatus::failed, {}, "timeout"});
}

/// Talks to a fake portal on a private bus: no portal gives unavailable, then open and save send the options and
/// give the paths of the URIs, and a cancel gives cancelled.
TEST(Portal, FileChooserRequests) {
    if (detail::DBusApi::get() == nullptr || !PrivateBus::get().ok()) {
        GTEST_SKIP() << "libdbus or dbus-daemon is not installed.";
    }
    FileDialogOptions o;
    EXPECT_EQ(run_portal(o).status, FileDialogStatus::unavailable);

    {
        FakePortal portal({"file:///music/A%20b.flac", "file:///music/c.mp3"});
        ASSERT_TRUE(portal.ok());
        o.title = "Add tracks";
        o.multiple = true;
        o.folder = "/music";
        o.filters = {{"Audio", {"*.flac", "*.mp3"}}, {"All files", {}}};
        const FileDialogResult r = run_portal(o);
        EXPECT_EQ(r.status, FileDialogStatus::chosen) << r.message;
        EXPECT_EQ(r.paths, (std::vector<fs::path>{"/music/A b.flac", "/music/c.mp3"}));
        EXPECT_EQ(portal.method(), "OpenFile");
        const auto args = portal.args();
        ASSERT_EQ(args.size(), 3u);
        EXPECT_EQ(args[0].text, "x11:1a");
        EXPECT_EQ(args[1].text, "Add tracks");
        const auto* multiple = args[2].find("multiple");
        ASSERT_NE(multiple, nullptr);
        EXPECT_EQ(multiple->number, 1u);
        const auto* filters = args[2].find("filters");
        ASSERT_NE(filters, nullptr);
        ASSERT_EQ(filters->items.size(), 2u);
        EXPECT_EQ(filters->items[0].items[0].text, "Audio");
        EXPECT_EQ(filters->items[0].items[1].items[1].items[1].text, "*.mp3");
        EXPECT_EQ(filters->items[1].items[1].items[0].items[1].text, "*");
        const auto* folder = args[2].find("current_folder");
        ASSERT_NE(folder, nullptr);
        ASSERT_EQ(folder->items.size(), 7u);  // "/music" and the final zero byte.
        EXPECT_EQ(folder->items.back().number, 0u);
    }
    {
        FakePortal portal({"file:///music/set.m3u"});
        ASSERT_TRUE(portal.ok());
        FileDialogOptions s;
        s.mode = FileDialogMode::save;
        s.file_name = "set.m3u";
        const FileDialogResult r = run_portal(s);
        EXPECT_EQ(r.status, FileDialogStatus::chosen) << r.message;
        EXPECT_EQ(portal.method(), "SaveFile");
        const auto args = portal.args();
        ASSERT_EQ(args.size(), 3u);
        EXPECT_EQ(args[1].text, "Save");
        ASSERT_NE(args[2].find("current_name"), nullptr);
        EXPECT_EQ(args[2].find("current_name")->text, "set.m3u");
    }
    {
        FakePortal portal({}, 1);
        ASSERT_TRUE(portal.ok());
        FileDialogOptions f;
        f.mode = FileDialogMode::folder;
        EXPECT_EQ(run_portal(f).status, FileDialogStatus::cancelled);
        const auto args = portal.args();
        ASSERT_EQ(args.size(), 3u);
        ASSERT_NE(args[2].find("directory"), nullptr);
    }
    PrivateBus::get().restore();
}

/// Reads the color scheme from a fake portal, and gets a change. No portal gives no value.
TEST(Portal, SystemMode) {
    if (detail::DBusApi::get() == nullptr || !PrivateBus::get().ok()) {
        GTEST_SKIP() << "libdbus or dbus-daemon is not installed.";
    }
    {
        detail::PortalSystemMode none([] {});
        EXPECT_EQ(none.mode(), std::nullopt);
    }
    FakePortal portal({});
    ASSERT_TRUE(portal.ok());
    portal.set_scheme(1, false);
    std::mutex mutex;
    std::condition_variable cv;
    detail::PortalSystemMode watcher([&] {
        const std::lock_guard lock(mutex);
        cv.notify_all();
    });
    /// Waits until the watcher gives a mode.
    const auto wait_for = [&](Mode mode) {
        std::unique_lock lock(mutex);
        return cv.wait_for(lock, std::chrono::seconds(10), [&] { return watcher.mode() == mode; });
    };
    EXPECT_TRUE(wait_for(Mode::dark));
    portal.set_scheme(0, true);
    EXPECT_TRUE(wait_for(Mode::light));
    portal.set_scheme(1, true);
    EXPECT_TRUE(wait_for(Mode::dark));
    PrivateBus::get().restore();
}

#endif

}  // namespace
}  // namespace dc::ui
