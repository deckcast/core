// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// File and folder dialogs: open one or more files, save a file, and choose a folder.
/// show_file_dialog uses the dialog of the system: the common item dialog on Windows, the open and save panels on
/// macOS, and the FileChooser portal of xdg-desktop-portal on Linux (X11 and Wayland). When the system has no
/// dialog, for example on Linux with no portal service, it shows a dialog made from dc_ui widgets in the window.

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/ui/widget.hpp>

namespace dc::ui {

class Context;
class Dialog;
class Label;
class RowList;
class Table;
class Tree;
class TextField;
class Dropdown;
class FolderTableModel;

/// The job of a file dialog.
enum class FileDialogMode {
    open,    ///< Choose one or more files that exist.
    save,    ///< Choose a file name to write. The dialog asks before it replaces a file that exists.
    folder,  ///< Choose a folder.
};

/// A named set of file name patterns, for example "Audio" with "*.flac" and "*.mp3".
struct FileFilter {
    std::string name;                   ///< The name that the dialog shows.
    std::vector<std::string> patterns;  ///< Glob patterns: * is any text and ? is one character. Case is ignored.
};

/// The settings of a file dialog.
struct FileDialogOptions {
    FileDialogMode mode{FileDialogMode::open};  ///< The job of the dialog.
    std::string title;                          ///< The title. Empty gives "Open", "Save" or "Choose a folder".
    std::string accept_label;                   ///< The text of the accept button. Empty gives the default.
    std::filesystem::path folder;               ///< The folder to show first. Empty gives the last or home folder.
    std::string file_name;                      ///< The file name to suggest in save mode.
    std::vector<FileFilter> filters;            ///< The filters. The first one is active first. Empty shows all.
    bool multiple{false};                       ///< In open mode, lets the user choose more than one file.
    bool native{true};                          ///< Uses the dialog of the system when there is one.
};

/// How a file dialog ended.
enum class FileDialogStatus {
    chosen,       ///< The user chose one or more paths.
    cancelled,    ///< The user closed the dialog without a choice.
    unavailable,  ///< The system has no dialog. show_file_dialog then shows the dc_ui dialog.
    failed,       ///< The dialog of the system reported an error. The message tells what failed.
};

/// The result of a file dialog.
struct FileDialogResult {
    FileDialogStatus status{FileDialogStatus::cancelled};  ///< How the dialog ended.
    std::vector<std::filesystem::path> paths;              ///< The chosen paths when the status is chosen.
    std::string message;                                   ///< What failed when the status is failed.
};

/// The function that gets the result of a file dialog. It runs on the main thread.
using FileDialogDone = std::function<void(FileDialogResult)>;

/// Gives the default title of a dialog mode, for example "Open".
[[nodiscard]] const char* default_title(FileDialogMode mode) noexcept;

/// Tells if a file name matches a glob pattern: * is any text and ? is one character. Case is ignored for ASCII
/// letters.
[[nodiscard]] bool matches_pattern(std::string_view name, std::string_view pattern) noexcept;

/// Tells if a file name matches one of the patterns of a filter. A filter with no patterns matches all names.
[[nodiscard]] bool matches_filter(std::string_view name, const FileFilter& filter) noexcept;

/// Gives the extension that a save dialog adds to a name with no extension: the extension of the first pattern of
/// the filter when that pattern is "*.ext", else an empty text. The text starts with the dot.
[[nodiscard]] std::string default_extension(const FileFilter& filter);

/// One file or folder in a folder list.
struct FolderEntry {
    std::string name;            ///< The file name, in UTF-8.
    std::filesystem::path path;  ///< The full path.
    bool folder{false};          ///< True for a folder, or a link to a folder.
    u64 size{0};                 ///< The size in bytes, for a file.
    s64 modified{0};             ///< The time of the last change, in seconds since 1970-01-01 UTC.
};

/// What list_folder includes.
struct FolderListOptions {
    const FileFilter* filter{nullptr};  ///< Only files that match this filter. Folders always show.
    bool folders_only{false};           ///< Only folders, for folder mode.
    bool hidden{false};                 ///< Also hidden files: names that start with a dot, and hidden on Windows.
};

/// Reads a folder. Folders come first, then files, each sorted by name without case and with numbers by value.
/// Entries that cannot be read are skipped.
[[nodiscard]] Result<std::vector<FolderEntry>> list_folder(const std::filesystem::path& folder,
                                                           const FolderListOptions& options = {});

/// Sorts entries: folders first, then by name without case and with numbers by value ("Track 2" before
/// "Track 10").
void sort_entries(std::vector<FolderEntry>& entries);

/// A place in the side bar of the dc_ui file dialog.
struct FilePlace {
    std::string name;            ///< The name to show, for example "Music".
    std::filesystem::path path;  ///< The folder.
};

/// Gives the usual places of the user that exist: Home, Desktop, Documents, Downloads and Music (from the XDG user
/// folders on Linux), then the roots: the drives on Windows, "/" and the mounted volumes elsewhere.
[[nodiscard]] std::vector<FilePlace> file_places();

/// The body of the dc_ui file dialog: a path field and an Up button, the places, the list of the folder, the name
/// field and the filter. FileDialog puts it in a Dialog with the buttons.
class FileBrowser : public Widget {
public:
    /// Makes a browser for the options and shows the start folder.
    explicit FileBrowser(FileDialogOptions options);
    /// Frees the browser.
    ~FileBrowser() override;

    /// Gives the folder on view.
    [[nodiscard]] const std::filesystem::path& folder() const noexcept { return folder_; }
    /// Shows a folder. Returns false and shows the error when the folder cannot be read.
    bool open_folder(Context& ctx, const std::filesystem::path& folder);
    /// Shows the parent of the folder on view.
    void go_up(Context& ctx);
    /// Shows entries as the content of a folder, without reading the file system. The gallery uses it.
    void show_entries(Context& ctx, const std::filesystem::path& folder, std::vector<FolderEntry> entries);
    /// Replaces the places of the side bar. The gallery uses it.
    void set_places(Context& ctx, std::vector<FilePlace> places);
    /// Gives the entries on view, in their order.
    [[nodiscard]] const std::vector<FolderEntry>& entries() const noexcept;
    /// Gives the file list. Tests use it.
    [[nodiscard]] Table& table() noexcept { return *table_; }
    /// Gives the name field, or nullptr in folder mode.
    [[nodiscard]] TextField* name_field() noexcept { return name_; }
    /// Gives the path field.
    [[nodiscard]] TextField& path_field() noexcept { return *path_; }
    /// Gives the filter drop-down, or nullptr with fewer than two filters.
    [[nodiscard]] Dropdown* filter_dropdown() noexcept { return filter_box_; }
    /// Gives the error text on view, or an empty text.
    [[nodiscard]] const std::string& error() const noexcept { return error_text_; }

    /// Sets the function that the browser calls when the user accepts with a double click or Enter.
    void on_accept(std::function<void()> fn) { on_accept_ = std::move(fn); }

    /// Tries to accept: opens a folder when the choice is a folder (except in folder mode), shows an error when
    /// the file does not exist in open mode, and else gives the chosen paths. An empty list means "not yet".
    [[nodiscard]] std::vector<std::filesystem::path> resolve(Context& ctx);

    /// Gives Role::group.
    [[nodiscard]] Role role() const noexcept override { return Role::group; }
    /// Gives the folder on view.
    [[nodiscard]] std::string accessible_name() const override;

private:
    /// Fills the table from the folder and the filter.
    void reload(Context& ctx);
    /// Shows an error text, or hides it with an empty text.
    void set_error(Context& ctx, std::string text);
    /// Puts the name of the selected file in the name field.
    void selection_to_name();
    /// Gives the active filter, or nullptr.
    [[nodiscard]] const FileFilter* active_filter() const noexcept;
    /// Opens the row on a double click: a folder opens, a file accepts.
    void activate_row(Context& ctx, usize row);

    FileDialogOptions options_;
    std::filesystem::path folder_;
    std::shared_ptr<FolderTableModel> model_;
    std::vector<FilePlace> places_;
    TextField* path_{nullptr};
    Tree* places_list_{nullptr};
    Table* table_{nullptr};
    TextField* name_{nullptr};
    Dropdown* filter_box_{nullptr};
    Label* error_{nullptr};
    std::string error_text_;
    std::function<void()> on_accept_;
};

/// The dc_ui file dialog: a Dialog with a FileBrowser, a Cancel button and an accept button.
class FileDialog {
public:
    /// Shows the dc_ui dialog in the window of a context. The done function gets the result when the dialog
    /// closes. In save mode it asks before it replaces a file that exists.
    static Dialog& show(Context& ctx, FileDialogOptions options, FileDialogDone done);
};

/// Shows a file dialog for the window of a context: the dialog of the system when options.native is true and the
/// system has one, else the dc_ui dialog. The done function runs on the main thread with the result. It does not
/// run when the window closes first.
void show_file_dialog(Context& ctx, FileDialogOptions options, FileDialogDone done);

}  // namespace dc::ui
