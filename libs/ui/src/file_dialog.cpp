// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

/// @file
/// The file dialog helpers, the dc_ui file dialog, and show_file_dialog, which picks the dialog of the system or the
/// dc_ui dialog.

#include <deckcast/ui/file_dialog.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <utility>

#include <deckcast/ui/button.hpp>
#include <deckcast/ui/context.hpp>
#include <deckcast/ui/icon.hpp>
#include <deckcast/ui/label.hpp>
#include <deckcast/ui/layout.hpp>
#include <deckcast/ui/list.hpp>
#include <deckcast/ui/popup.hpp>
#include <deckcast/ui/root.hpp>
#include <deckcast/ui/table.hpp>
#include <deckcast/ui/text_field.hpp>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace dc::ui {

namespace fs = std::filesystem;

namespace {

constexpr float kDialogWidth = 780;
constexpr float kListHeight = 320;
constexpr float kPlacesWidth = 170;
constexpr float kIconColumn = 30;
constexpr float kIconSide = 16;

/// The folder of the last dialog in this process. The main thread uses it only.
fs::path& last_folder() {
    static fs::path folder;
    return folder;
}

/// Gives a path as UTF-8 text.
std::string to_utf8(const fs::path& p) {
    const std::u8string s = p.u8string();
    return {s.begin(), s.end()};
}

/// Makes a path from UTF-8 text.
fs::path from_utf8(std::string_view text) {
    return fs::path(std::u8string(text.begin(), text.end()));
}

/// Gives the lower case of an ASCII letter, and any other byte as it is.
constexpr char lower(char c) noexcept {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

/// Tells if a byte is an ASCII digit.
constexpr bool is_digit(char c) noexcept {
    return c >= '0' && c <= '9';
}

/// Compares two names without case, with runs of digits by value. Returns a negative number, 0 or a positive number.
int compare_names(std::string_view a, std::string_view b) noexcept {
    std::size_t i = 0;
    std::size_t j = 0;
    while (i < a.size() && j < b.size()) {
        if (is_digit(a[i]) && is_digit(b[j])) {
            // Skip the leading zeros, then the longer run is the larger number.
            std::size_t si = i;
            std::size_t sj = j;
            while (si < a.size() && a[si] == '0') {
                ++si;
            }
            while (sj < b.size() && b[sj] == '0') {
                ++sj;
            }
            std::size_t ei = si;
            std::size_t ej = sj;
            while (ei < a.size() && is_digit(a[ei])) {
                ++ei;
            }
            while (ej < b.size() && is_digit(b[ej])) {
                ++ej;
            }
            if (ei - si != ej - sj) {
                return ei - si < ej - sj ? -1 : 1;
            }
            if (const int c = a.substr(si, ei - si).compare(b.substr(sj, ej - sj)); c != 0) {
                return c;
            }
            i = ei;
            j = ej;
            continue;
        }
        const char ca = lower(a[i]);
        const char cb = lower(b[j]);
        if (ca != cb) {
            return static_cast<unsigned char>(ca) < static_cast<unsigned char>(cb) ? -1 : 1;
        }
        ++i;
        ++j;
    }
    if (i < a.size()) {
        return 1;
    }
    return j < b.size() ? -1 : 0;
}

/// Gives a time of the file system as seconds since 1970-01-01 UTC.
std::int64_t to_unix_seconds(fs::file_time_type t) {
    using namespace std::chrono;
    const auto system =
        time_point_cast<system_clock::duration>(t - fs::file_time_type::clock::now() + system_clock::now());
    return duration_cast<seconds>(system.time_since_epoch()).count();
}

/// Tells if a file is hidden: its name starts with a dot, or it has the hidden attribute on Windows.
bool is_hidden(const fs::path& path, std::string_view name) {
    if (!name.empty() && name.front() == '.') {
        return true;
    }
#ifdef _WIN32
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_HIDDEN) != 0;
#else
    (void)path;
    return false;
#endif
}

/// Gives a size in bytes as text, for example "4.2 MB".
std::string size_text(std::uint64_t bytes) {
    static constexpr std::array<const char*, 5> units{"bytes", "KB", "MB", "GB", "TB"};
    if (bytes < 1000) {
        return std::to_string(bytes) + (bytes == 1 ? " byte" : " bytes");
    }
    double value = static_cast<double>(bytes);
    std::size_t unit = 0;
    while (value >= 1000 && unit + 1 < units.size()) {
        value /= 1000;
        ++unit;
    }
    std::array<char, 32> buffer{};
    std::snprintf(buffer.data(), buffer.size(), value < 10 ? "%.1f %s" : "%.0f %s", value, units[unit]);
    return buffer.data();
}

/// Gives a time as local date and time text, for example "2026-12-09 03:47".
std::string time_text(std::int64_t seconds) {
    const auto t = static_cast<std::time_t>(seconds);
    std::tm local{};
#ifdef _WIN32
    if (localtime_s(&local, &t) != 0) {
        return {};
    }
#else
    if (localtime_r(&t, &local) == nullptr) {
        return {};
    }
#endif
    std::array<char, 32> buffer{};
    std::strftime(buffer.data(), buffer.size(), "%Y-%m-%d %H:%M", &local);
    return buffer.data();
}

/// Gives the value of an environment variable as a path, or an empty path.
fs::path env_path(const char* name) {
#ifdef _WIN32
    std::wstring wide(name, name + std::char_traits<char>::length(name));
    const DWORD n = GetEnvironmentVariableW(wide.c_str(), nullptr, 0);
    if (n == 0) {
        return {};
    }
    std::wstring value(n, L'\0');
    const DWORD got = GetEnvironmentVariableW(wide.c_str(), value.data(), n);
    value.resize(got);
    return fs::path(value);
#else
    const char* value = std::getenv(name);
    return value != nullptr && *value != '\0' ? fs::path(value) : fs::path();
#endif
}

/// Gives the home folder of the user.
fs::path home_folder() {
#ifdef _WIN32
    return env_path("USERPROFILE");
#else
    return env_path("HOME");
#endif
}

/// Tells if a path is a folder, without an exception.
bool is_folder(const fs::path& p) {
    std::error_code ec;
    return fs::is_directory(p, ec);
}

#if !defined(_WIN32) && !defined(__APPLE__)
/// Reads one folder from the XDG user-dirs.dirs file, for example XDG_MUSIC_DIR="$HOME/Music".
fs::path xdg_user_dir(const fs::path& config, const fs::path& home, std::string_view key, const char* fallback) {
    std::ifstream in(config / "user-dirs.dirs");
    std::string line;
    while (std::getline(in, line)) {
        if (line.size() <= key.size() + 2 || line.compare(0, key.size(), key) != 0 || line[key.size()] != '=') {
            continue;
        }
        std::string value = line.substr(key.size() + 1);
        if (value.size() >= 2 && value.front() == '"' && value.back() == '"') {
            value = value.substr(1, value.size() - 2);
        }
        if (value.rfind("$HOME", 0) == 0) {
            const std::string rest = value.substr(5);
            return rest.empty() ? home : home / from_utf8(rest.front() == '/' ? rest.substr(1) : rest);
        }
        if (!value.empty() && value.front() == '/') {
            return from_utf8(value);
        }
    }
    return home / fallback;
}
#endif

#ifndef _WIN32
/// Gives the folders below a folder, sorted by name, for the mounted volumes.
std::vector<fs::path> sub_folders(const fs::path& folder) {
    std::vector<fs::path> list;
    std::error_code ec;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->is_directory(ec)) {
            list.push_back(it->path());
        }
    }
    std::sort(list.begin(), list.end(), [](const fs::path& a, const fs::path& b) {
        return compare_names(to_utf8(a.filename()), to_utf8(b.filename())) < 0;
    });
    return list;
}
#endif

/// Gives the start folder of a dialog: the option, else the last folder, else home, else the current folder.
fs::path start_folder(const FileDialogOptions& options) {
    for (const fs::path& p : {options.folder, last_folder(), home_folder()}) {
        if (!p.empty() && is_folder(p)) {
            return p;
        }
    }
    std::error_code ec;
    return fs::current_path(ec);
}

/// Gives the default text of the accept button.
const char* default_accept(FileDialogMode mode) noexcept {
    switch (mode) {
        case FileDialogMode::open: return "Open";
        case FileDialogMode::save: return "Save";
        case FileDialogMode::folder: return "Choose";
    }
    return "OK";
}

/// Remembers the folder of a choice for the next dialog.
void remember(const FileDialogResult& result, FileDialogMode mode) {
    if (result.status != FileDialogStatus::chosen || result.paths.empty()) {
        return;
    }
    const fs::path& first = result.paths.front();
    last_folder() = mode == FileDialogMode::folder ? first : first.parent_path();
}

}  // namespace

/// The rows of the file list of the dc_ui dialog, with the size and time texts made once per load.
class FolderTableModel final : public TableModel {
public:
    /// Replaces the entries and makes their texts.
    void set_entries(std::vector<FolderEntry> entries) {
        entries_ = std::move(entries);
        make_texts();
    }

    /// Gives the entries in their order.
    [[nodiscard]] const std::vector<FolderEntry>& entries() const noexcept { return entries_; }

    /// Gives the number of entries.
    [[nodiscard]] std::size_t row_count() const override { return entries_.size(); }

    /// Gives the text of a cell: the icon column is empty, then the name, the size and the time.
    [[nodiscard]] std::string_view cell(std::size_t row, std::size_t column) const override {
        switch (column) {
            case 1: return entries_[row].name;
            case 2: return sizes_[row];
            case 3: return times_[row];
            default: return {};
        }
    }

    /// Sorts by a column. Folders stay first.
    void sort(std::size_t column, bool ascending) override {
        std::stable_sort(entries_.begin(), entries_.end(),
                         [column, ascending](const FolderEntry& a, const FolderEntry& b) {
                             if (a.folder != b.folder) {
                                 return a.folder;
                             }
                             int c = 0;
                             if (column == 2) {
                                 c = a.size < b.size ? -1 : (a.size > b.size ? 1 : 0);
                             } else if (column == 3) {
                                 c = a.modified < b.modified ? -1 : (a.modified > b.modified ? 1 : 0);
                             }
                             if (c == 0) {
                                 c = compare_names(a.name, b.name);
                             }
                             return ascending ? c < 0 : c > 0;
                         });
        make_texts();
    }

private:
    /// Makes the size and time texts of all entries.
    void make_texts() {
        sizes_.clear();
        times_.clear();
        sizes_.reserve(entries_.size());
        times_.reserve(entries_.size());
        for (const FolderEntry& e : entries_) {
            sizes_.push_back(e.folder ? std::string() : size_text(e.size));
            times_.push_back(e.modified != 0 ? time_text(e.modified) : std::string());
        }
    }

    std::vector<FolderEntry> entries_;
    std::vector<std::string> sizes_;
    std::vector<std::string> times_;
};

namespace {

/// Gives the columns of the file list: the icon, the name, the size and the time of the last change.
std::vector<Column> file_columns() {
    std::vector<Column> columns(4);
    columns[0] = Column{"", kIconColumn, 0, TextAlign::left, false, false};
    columns[1] = Column{"Name", 200, 1};
    columns[2] = Column{"Size", 90, 0, TextAlign::right, true};
    columns[3] = Column{"Modified", 140, 0, TextAlign::left, true};
    return columns;
}

/// The file list of the dc_ui dialog: a Table with a folder or file icon in the first column.
class FileTable final : public Table {
public:
    /// Makes the table with the icon, name, size and time columns.
    FileTable(std::shared_ptr<FolderTableModel> model, bool multiple)
        : Table(file_columns(), model, multiple ? SelectionMode::multiple : SelectionMode::single),
          model_(std::move(model)) {}

protected:
    /// Gives Enter to the dialog when no row has the cursor, so that Enter accepts a Ctrl+A selection.
    bool on_key(Context& ctx, const KeyEvent& e) override {
        if (e.type == KeyType::down && e.key == Key::enter && cursor() == no_row) {
            return false;
        }
        return Table::on_key(ctx, e);
    }
    /// Paints the row, then the icon in the first column.
    void paint_row(Painter& p, Context& ctx, std::size_t row, const Rect& r, RowState s) const override {
        Table::paint_row(p, ctx, row, r, s);
        const auto spans = column_spans();
        const bool folder = model_->entries()[row].folder;
        const Color color = folder ? ctx.theme().colors.accent : ctx.theme().colors.text_muted;
        const float x = spans[0].first + (spans[0].second - kIconSide) / 2;
        draw_icon(p, folder ? Icon::folder : Icon::file, {x, r.y + (r.height - kIconSide) / 2, kIconSide, kIconSide},
                  enabled() ? color : ctx.theme().colors.text_disabled);
    }

private:
    std::shared_ptr<FolderTableModel> model_;
};

}  // namespace

/// Gives the default title of a dialog mode.
const char* default_title(FileDialogMode mode) noexcept {
    switch (mode) {
        case FileDialogMode::open: return "Open";
        case FileDialogMode::save: return "Save";
        case FileDialogMode::folder: return "Choose a folder";
    }
    return "";
}

/// Matches a name with a glob pattern, with a back step to the last star.
bool matches_pattern(std::string_view name, std::string_view pattern) noexcept {
    std::size_t n = 0;
    std::size_t p = 0;
    std::size_t star = std::string_view::npos;
    std::size_t resume = 0;
    while (n < name.size()) {
        if (p < pattern.size() && (pattern[p] == '?' || lower(pattern[p]) == lower(name[n]))) {
            ++n;
            ++p;
        } else if (p < pattern.size() && pattern[p] == '*') {
            star = p++;
            resume = n;
        } else if (star != std::string_view::npos) {
            p = star + 1;
            n = ++resume;
        } else {
            return false;
        }
    }
    while (p < pattern.size() && pattern[p] == '*') {
        ++p;
    }
    return p == pattern.size();
}

/// Matches a name with any pattern of a filter.
bool matches_filter(std::string_view name, const FileFilter& filter) noexcept {
    if (filter.patterns.empty()) {
        return true;
    }
    return std::any_of(filter.patterns.begin(), filter.patterns.end(),
                       [name](const std::string& pattern) { return matches_pattern(name, pattern); });
}

/// Gives ".ext" when the first pattern is "*.ext" with no other wild cards.
std::string default_extension(const FileFilter& filter) {
    if (filter.patterns.empty()) {
        return {};
    }
    const std::string& first = filter.patterns.front();
    if (first.size() < 3 || first.compare(0, 2, "*.") != 0 || first.find_first_of("*?", 2) != std::string::npos) {
        return {};
    }
    return first.substr(1);
}

/// Sorts entries: folders first, then by name.
void sort_entries(std::vector<FolderEntry>& entries) {
    std::sort(entries.begin(), entries.end(), [](const FolderEntry& a, const FolderEntry& b) {
        if (a.folder != b.folder) {
            return a.folder;
        }
        return compare_names(a.name, b.name) < 0;
    });
}

/// Reads a folder and sorts the entries.
Result<std::vector<FolderEntry>> list_folder(const fs::path& folder, const FolderListOptions& options) {
    std::error_code ec;
    fs::directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec);
    if (ec) {
        return fail(ec == std::errc::no_such_file_or_directory ? ErrorCode::not_found : ErrorCode::io,
                    "Cannot read the folder \"" + to_utf8(folder) + "\": " + ec.message() + ".");
    }
    std::vector<FolderEntry> entries;
    for (const fs::directory_iterator end; it != end; it.increment(ec)) {
        if (ec) {
            break;
        }
        const fs::directory_entry& e = *it;
        FolderEntry entry;
        entry.path = e.path();
        entry.name = to_utf8(entry.path.filename());
        if (!options.hidden && is_hidden(entry.path, entry.name)) {
            continue;
        }
        std::error_code item_ec;
        entry.folder = e.is_directory(item_ec);
        if (options.folders_only && !entry.folder) {
            continue;
        }
        if (!entry.folder && options.filter != nullptr && !matches_filter(entry.name, *options.filter)) {
            continue;
        }
        if (!entry.folder) {
            const std::uintmax_t size = e.file_size(item_ec);
            entry.size = item_ec ? 0 : static_cast<std::uint64_t>(size);
        }
        const fs::file_time_type t = e.last_write_time(item_ec);
        entry.modified = item_ec ? 0 : to_unix_seconds(t);
        entries.push_back(std::move(entry));
    }
    sort_entries(entries);
    return entries;
}

/// Gives the places of the user that exist, then the roots.
std::vector<FilePlace> file_places() {
    std::vector<FilePlace> places;
    /// Adds a place when its folder exists and is not in the list yet.
    auto add = [&places](std::string name, const fs::path& path) {
        if (path.empty() || !is_folder(path)) {
            return;
        }
        for (const FilePlace& p : places) {
            if (p.path == path) {
                return;
            }
        }
        places.push_back({std::move(name), path});
    };
    const fs::path home = home_folder();
    add("Home", home);
#if !defined(_WIN32) && !defined(__APPLE__)
    fs::path config = env_path("XDG_CONFIG_HOME");
    if (config.empty()) {
        config = home / ".config";
    }
    add("Desktop", xdg_user_dir(config, home, "XDG_DESKTOP_DIR", "Desktop"));
    add("Documents", xdg_user_dir(config, home, "XDG_DOCUMENTS_DIR", "Documents"));
    add("Downloads", xdg_user_dir(config, home, "XDG_DOWNLOAD_DIR", "Downloads"));
    add("Music", xdg_user_dir(config, home, "XDG_MUSIC_DIR", "Music"));
#else
    if (!home.empty()) {
        add("Desktop", home / "Desktop");
        add("Documents", home / "Documents");
        add("Downloads", home / "Downloads");
        add("Music", home / "Music");
    }
#endif
#ifdef _WIN32
    const DWORD drives = GetLogicalDrives();
    for (int i = 0; i < 26; ++i) {
        if ((drives & (1u << i)) != 0) {
            const char letter = static_cast<char>('A' + i);
            add(std::string{letter, ':'}, fs::path(std::string{letter, ':', '\\'}));
        }
    }
#elif defined(__APPLE__)
    add("Computer", "/");
    for (const fs::path& v : sub_folders("/Volumes")) {
        add(to_utf8(v.filename()), v);
    }
#else
    add("Computer", "/");
    if (const char* user = std::getenv("USER"); user != nullptr && *user != '\0') {
        for (const char* base : {"/media/", "/run/media/"}) {
            for (const fs::path& v : sub_folders(fs::path(std::string(base) + user))) {
                add(to_utf8(v.filename()), v);
            }
        }
    }
#endif
    return places;
}

/// Makes the widgets of the browser and reads the start folder.
FileBrowser::FileBrowser(FileDialogOptions options)
    : options_(std::move(options)), model_(std::make_shared<FolderTableModel>()), places_(file_places()) {
    auto& column = emplace<Stack>(Axis::vertical, 10.0f);

    auto& top = column.emplace<Stack>(Axis::horizontal, 8.0f);
    top.set_align(Align::center);
    auto& up = top.emplace<IconButton>(Icon::arrow_up, false, 34.0f);
    up.set_accessible_name("Parent folder");
    up.set_tooltip("Parent folder");
    path_ = &top.emplace<TextField>(std::string(), "Folder");
    path_->set_flex(1);
    path_->set_accessible_name("Folder");

    auto& middle = column.emplace<Stack>(Axis::horizontal, 8.0f);
    middle.set_fixed_size({0, kListHeight});
    std::vector<TreeNode> nodes;
    nodes.reserve(places_.size());
    for (const FilePlace& p : places_) {
        nodes.emplace_back(p.name, p.path.parent_path() == p.path ? Icon::disc : Icon::folder);
    }
    auto& tree = middle.emplace<Tree>(std::move(nodes));
    tree.set_fixed_size({kPlacesWidth, 0});
    tree.set_accessible_name("Places");
    places_list_ = &tree;
    table_ =
        &middle.add(std::make_unique<FileTable>(model_, options_.multiple && options_.mode == FileDialogMode::open));
    table_->set_flex(1);
    table_->set_accessible_name("Files");

    if (options_.mode != FileDialogMode::folder || options_.filters.size() > 1) {
        auto& bottom = column.emplace<Stack>(Axis::horizontal, 8.0f);
        bottom.set_align(Align::center);
        if (options_.mode != FileDialogMode::folder) {
            bottom.emplace<Label>("Name", TextRole::caption);
            name_ = &bottom.emplace<TextField>(options_.file_name,
                                               options_.mode == FileDialogMode::save ? "File name" : "File");
            name_->set_flex(1);
            name_->set_accessible_name("File name");
        } else {
            bottom.emplace<Spacer>();
        }
        if (options_.filters.size() > 1) {
            std::vector<std::string> names;
            names.reserve(options_.filters.size());
            for (const FileFilter& f : options_.filters) {
                names.push_back(f.name);
            }
            filter_box_ = &bottom.emplace<Dropdown>(std::move(names), 0);
            filter_box_->set_fixed_size({200, 0});
            filter_box_->set_accessible_name("File type");
        }
    }
    error_ = &column.emplace<Label>(std::string(), TextRole::caption);
    error_->set_wrap(true);
    error_->set_visible(false);

    up.on_click([this] {
        if (root() != nullptr) {
            go_up(root()->context());
        }
    });
    path_->on_submit([this](const std::string& text) {
        if (root() == nullptr) {
            return;
        }
        Context& ctx = root()->context();
        const fs::path p = from_utf8(text);
        if (is_folder(p)) {
            open_folder(ctx, p);
        } else if (name_ != nullptr && !text.empty()) {
            name_->set_text(to_utf8(p.filename()));
            if (is_folder(p.parent_path())) {
                open_folder(ctx, p.parent_path());
            }
            if (on_accept_) {
                on_accept_();
            }
        } else {
            set_error(ctx, "The folder \"" + text + "\" does not exist.");
        }
    });
    tree.on_selection_change([this, &tree] {
        const auto rows = tree.selected_rows();
        if (!rows.empty() && rows.front() < places_.size() && root() != nullptr) {
            open_folder(root()->context(), places_[rows.front()].path);
        }
    });
    table_->on_selection_change([this] { selection_to_name(); });
    table_->on_activate([this](std::size_t row) {
        if (root() != nullptr) {
            activate_row(root()->context(), row);
        }
    });
    if (name_ != nullptr) {
        name_->on_submit([this](const std::string&) {
            if (on_accept_) {
                on_accept_();
            }
        });
    }
    if (filter_box_ != nullptr) {
        filter_box_->on_change([this](std::size_t) {
            if (root() != nullptr) {
                reload(root()->context());
            }
        });
    }

    folder_ = start_folder(options_);
    path_->set_text(to_utf8(folder_));
    const FolderListOptions list{active_filter(), options_.mode == FileDialogMode::folder, false};
    auto entries = list_folder(folder_, list);
    if (entries.ok()) {
        model_->set_entries(std::move(entries).value());
    } else {
        error_text_ = entries.error().message;
        error_->set_text(error_text_);
        error_->set_visible(true);
    }
}

/// Frees the browser.
FileBrowser::~FileBrowser() = default;

/// Gives the entries on view.
const std::vector<FolderEntry>& FileBrowser::entries() const noexcept {
    return model_->entries();
}

/// Gives the folder on view.
std::string FileBrowser::accessible_name() const {
    return to_utf8(folder_);
}

/// Gives the active filter, or nullptr.
const FileFilter* FileBrowser::active_filter() const noexcept {
    if (options_.filters.empty()) {
        return nullptr;
    }
    const std::size_t i = filter_box_ != nullptr ? filter_box_->selected() : 0;
    return i < options_.filters.size() ? &options_.filters[i] : &options_.filters.front();
}

/// Shows an error text, or hides it with an empty text.
void FileBrowser::set_error(Context& ctx, std::string text) {
    error_text_ = std::move(text);
    error_->set_text(error_text_);
    error_->set_visible(!error_text_.empty());
    ctx.invalidate_layout();
}

/// Reads the folder again with the active filter.
void FileBrowser::reload(Context& ctx) {
    const FolderListOptions list{active_filter(), options_.mode == FileDialogMode::folder, false};
    auto entries = list_folder(folder_, list);
    if (!entries.ok()) {
        set_error(ctx, entries.error().message);
        return;
    }
    model_->set_entries(std::move(entries).value());
    if (const auto column = table_->sort_column()) {
        model_->sort(*column, table_->sort_ascending());
    }
    table_->rows_changed(ctx);
    table_->view().scroll_to(ctx, 0);
    ctx.invalidate_layout();
}

/// Shows a folder.
bool FileBrowser::open_folder(Context& ctx, const fs::path& folder) {
    const FolderListOptions list{active_filter(), options_.mode == FileDialogMode::folder, false};
    auto entries = list_folder(folder, list);
    if (!entries.ok()) {
        set_error(ctx, entries.error().message);
        return false;
    }
    folder_ = folder;
    path_->set_text(to_utf8(folder_));
    model_->set_entries(std::move(entries).value());
    if (const auto column = table_->sort_column()) {
        model_->sort(*column, table_->sort_ascending());
    }
    table_->rows_changed(ctx);
    table_->view().scroll_to(ctx, 0);
    set_error(ctx, {});
    return true;
}

/// Shows entries without reading the file system.
void FileBrowser::show_entries(Context& ctx, const fs::path& folder, std::vector<FolderEntry> entries) {
    folder_ = folder;
    path_->set_text(to_utf8(folder_));
    sort_entries(entries);
    model_->set_entries(std::move(entries));
    table_->rows_changed(ctx);
    set_error(ctx, {});
}

/// Replaces the places of the side bar.
void FileBrowser::set_places(Context& ctx, std::vector<FilePlace> places) {
    places_ = std::move(places);
    std::vector<TreeNode> nodes;
    nodes.reserve(places_.size());
    for (const FilePlace& p : places_) {
        nodes.emplace_back(p.name, p.path.parent_path() == p.path ? Icon::disc : Icon::folder);
    }
    places_list_->set_nodes(ctx, std::move(nodes));
}

/// Shows the parent folder.
void FileBrowser::go_up(Context& ctx) {
    const fs::path parent = folder_.parent_path();
    if (!parent.empty() && parent != folder_) {
        open_folder(ctx, parent);
    }
}

/// Puts the names of the selected files in the name field.
void FileBrowser::selection_to_name() {
    if (name_ == nullptr) {
        return;
    }
    const auto rows = table_->selected_rows();
    std::vector<const FolderEntry*> files;
    for (const std::size_t row : rows) {
        if (row < model_->entries().size() && !model_->entries()[row].folder) {
            files.push_back(&model_->entries()[row]);
        }
    }
    if (files.empty()) {
        return;
    }
    if (files.size() == 1) {
        name_->set_text(files.front()->name);
        return;
    }
    std::string text;
    for (const FolderEntry* e : files) {
        if (!text.empty()) {
            text += ' ';
        }
        text += '"' + e->name + '"';
    }
    name_->set_text(text);
}

/// Opens a folder row, or accepts a file row.
void FileBrowser::activate_row(Context& ctx, std::size_t row) {
    if (row >= model_->entries().size()) {
        return;
    }
    const FolderEntry& e = model_->entries()[row];
    if (e.folder && options_.mode != FileDialogMode::folder) {
        open_folder(ctx, e.path);
        return;
    }
    if (e.folder) {
        // In folder mode a double click opens the folder too. The Choose button takes the selection.
        open_folder(ctx, e.path);
        return;
    }
    // With more than one file selected, the selection is the choice. Else the row is the choice.
    std::size_t files = 0;
    for (const std::size_t r : table_->selected_rows()) {
        files += r < model_->entries().size() && !model_->entries()[r].folder ? 1u : 0u;
    }
    if (name_ != nullptr && files < 2) {
        name_->set_text(e.name);
    }
    if (on_accept_) {
        on_accept_();
    }
}

/// Finds the paths that the dialog gives, or does the next step and gives an empty list.
std::vector<fs::path> FileBrowser::resolve(Context& ctx) {
    const auto& entries = model_->entries();
    const auto rows = table_->selected_rows();
    if (options_.mode == FileDialogMode::folder) {
        if (rows.size() == 1 && rows.front() < entries.size() && entries[rows.front()].folder) {
            return {entries[rows.front()].path};
        }
        return {folder_};
    }

    // Selected files whose names are still in the name field.
    std::vector<fs::path> selected;
    for (const std::size_t row : rows) {
        if (row < entries.size() && !entries[row].folder) {
            selected.push_back(entries[row].path);
        }
    }
    const std::string text = name_ != nullptr ? name_->text() : std::string();
    if (options_.mode == FileDialogMode::open && selected.size() > 1) {
        return selected;
    }
    if (text.empty()) {
        if (rows.size() == 1 && rows.front() < entries.size() && entries[rows.front()].folder) {
            open_folder(ctx, entries[rows.front()].path);
            return {};
        }
        set_error(ctx, options_.mode == FileDialogMode::save ? "Type a file name." : "Choose a file.");
        return {};
    }
    fs::path p = from_utf8(text);
    if (!p.is_absolute()) {
        p = folder_ / p;
    }
    if (is_folder(p)) {
        if (open_folder(ctx, p) && name_ != nullptr) {
            name_->set_text({});
        }
        return {};
    }
    std::error_code ec;
    if (options_.mode == FileDialogMode::open) {
        if (!fs::exists(p, ec)) {
            set_error(ctx, "The file \"" + text + "\" does not exist.");
            return {};
        }
        return {p};
    }
    if (!p.has_extension()) {
        if (const FileFilter* f = active_filter()) {
            p += from_utf8(default_extension(*f));
        }
    }
    if (!is_folder(p.parent_path())) {
        set_error(ctx, "The folder \"" + to_utf8(p.parent_path()) + "\" does not exist.");
        return {};
    }
    return {p};
}

/// Shows the dc_ui dialog.
Dialog& FileDialog::show(Context& ctx, FileDialogOptions options, FileDialogDone done) {
    /// The result that the close function gives to the done function.
    struct State {
        FileDialogDone done;
        FileDialogResult result;
        FileDialogMode mode{FileDialogMode::open};
    };
    auto state = std::make_shared<State>();
    state->done = std::move(done);
    state->mode = options.mode;

    const std::string title = options.title.empty() ? default_title(options.mode) : options.title;
    const std::string accept = options.accept_label.empty() ? default_accept(options.mode) : options.accept_label;
    const FileDialogMode mode = options.mode;
    auto dialog = std::make_unique<Dialog>(title, kDialogWidth);
    Dialog* d = dialog.get();
    FileBrowser& browser = dialog->set_body(std::make_unique<FileBrowser>(std::move(options)));
    Context* c = &ctx;

    /// Takes the choice of the browser. Returns true when the dialog can close.
    auto check = [state, &browser, c, d, mode]() -> bool {
        std::vector<fs::path> paths = browser.resolve(*c);
        if (paths.empty()) {
            return false;
        }
        std::error_code ec;
        if (mode == FileDialogMode::save && fs::exists(paths.front(), ec)) {
            const std::string name = to_utf8(paths.front().filename());
            auto ask = std::make_unique<Dialog>("Replace \"" + name + "\"?", 440.0f);
            auto& text = ask->set_body(std::make_unique<Label>("A file with this name exists in \"" +
                                                               to_utf8(paths.front().parent_path()) +
                                                               "\". Replacing it overwrites its contents."));
            text.set_wrap(true);
            ask->add_button("Cancel", {}, DialogButton::cancel);
            Button& replace = ask->add_button(
                "Replace",
                [state, d, paths] {
                    state->result = {FileDialogStatus::chosen, paths, {}};
                    d->close();
                },
                DialogButton::accept);
            Dialog::show(*c, std::move(ask));
            // Enter replaces, as in the dialog of the system.
            c->root().set_focus(&replace, true);
            return false;
        }
        state->result = {FileDialogStatus::chosen, std::move(paths), {}};
        return true;
    };
    d->add_button("Cancel", {}, DialogButton::cancel);
    d->add_checked_button(accept, check, DialogButton::accept);
    browser.on_accept([check, d] {
        if (check()) {
            d->close();
        }
    });

    PopupOptions popup;
    popup.placement = Placement::center;
    popup.modal = true;
    popup.on_close = [state] {
        remember(state->result, state->mode);
        FileDialogDone fn = std::move(state->done);
        state->done = nullptr;
        if (fn) {
            fn(std::move(state->result));
        }
    };
    Dialog& shown = ctx.root().open_popup(std::move(dialog), std::move(popup));
    if (TextField* name = browser.name_field(); name != nullptr && mode == FileDialogMode::save) {
        ctx.root().set_focus(name, true);
    } else {
        ctx.root().set_focus(&browser.table(), true);
    }
    return shown;
}

/// Shows the dialog of the system, or the dc_ui dialog when there is none.
void show_file_dialog(Context& ctx, FileDialogOptions options, FileDialogDone done) {
    if (options.native && ctx.native_file_dialog()) {
        if (options.folder.empty()) {
            options.folder = last_folder();
        }
        Context* c = &ctx;
        const FileDialogOptions copy = options;
        ctx.native_file_dialog()(
            copy, [c, options = std::move(options), done = std::move(done)](FileDialogResult result) mutable {
                if (result.status == FileDialogStatus::unavailable) {
                    FileDialog::show(*c, std::move(options), std::move(done));
                    return;
                }
                remember(result, options.mode);
                if (done) {
                    done(std::move(result));
                }
            });
        return;
    }
    FileDialog::show(ctx, std::move(options), std::move(done));
}

}  // namespace dc::ui
