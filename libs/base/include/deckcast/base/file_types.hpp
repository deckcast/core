// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The file types that a program opens, and their registration with the system for the user: the "Open with" menu and
/// the double click of the file manager. The list of a program is a JSON file. dc_add_file_types
/// (cmake/FileTypes.cmake) makes a FileTypeSet of it, and puts the same types in the macOS bundle and in the Linux
/// package. See docs/file-types.md.

#include <deckcast/base/registry.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace dc {

/// How strong the claim of the program on a file type is.
enum class FileTypeRole : u8 {
    owner,      ///< The program made the type, such as its project files. It opens them with a double click.
    preferred,  ///< The program opens the files with a double click only when no other program does.
    alternate,  ///< The program is only in the "Open with" list.
};

/// One file type.
struct FileType {
    std::string id;                         ///< The short name in lower case, for example "cd-project".
    std::string name{};                     ///< The name for the user, for example "Dub audio CD project".
    std::vector<std::string> extensions;    ///< The extensions in lower case, with the dot.
    std::vector<std::string> mime_types{};  ///< The MIME types for Linux. Can be empty.
    std::string mime_xml{};  ///< The shared-mime-info element that declares the type. Empty when Linux knows the type.
    FileTypeRole role{FileTypeRole::alternate};  ///< The claim of the program.
};

/// The file types of a program, with the data of the program that the system shows.
struct FileTypeSet {
    std::string program;                  ///< The name of the window program, for example "deckcast-dub".
    std::string title;                    ///< The name for the user, for example "DeckCast Dub".
    std::string description;              ///< One line about the program.
    std::vector<std::string> categories;  ///< The freedesktop menu categories.
    bool multiple{false};                 ///< One window opens all selected files. False: one window for each file.
    std::vector<FileType> types;          ///< The types.

    /// Gives the type of a file from its extension, or nullptr. Case is ignored.
    [[nodiscard]] const FileType* find(const std::filesystem::path& file) const;
};

/// Gives the Windows class (ProgID) of a type, for example "DeckCast.Dub.cdproject".
[[nodiscard]] std::string windows_class(const FileTypeSet& set, const FileType& type);

/// What a program has in the registry of the user on Windows.
struct WindowsFileTypes {
    std::vector<RegistryValue> values;         ///< The values that install always writes.
    std::vector<RegistryValue> defaults;       ///< The class of each extension with FileTypeRole::preferred. Install
                                               ///< writes one only when the extension has no class.
    std::vector<std::string> keys;             ///< The keys that belong to the program only. Remove deletes them.
    std::vector<RegistryValue> shared_values;  ///< The values of the program in keys that other programs also use.
};

/// Gives the registry data for a program file.
[[nodiscard]] WindowsFileTypes windows_file_types(const FileTypeSet& set, const std::filesystem::path& program);

/// One text file of the registration on Linux and the BSDs.
struct FileTypeFile {
    std::filesystem::path file;  ///< The path.
    std::string text;            ///< The content.
};

/// Gives the files for a program on Linux and the BSDs below the data folder of the user (~/.local/share): the menu
/// entry with the MIME types, and the MIME types that the system does not know. When the icon of the package is next to
/// the program (../share/icons), the menu entry uses it.
[[nodiscard]] std::vector<FileTypeFile> linux_file_types(const FileTypeSet& set, const std::filesystem::path& program,
                                                         const std::filesystem::path& data_home);

/// Gives the data folder of the user on Linux and the BSDs: $XDG_DATA_HOME, or ~/.local/share.
[[nodiscard]] std::filesystem::path linux_data_home();

/// Registers the types for the user and gives one line for each place that it wrote. program is the window program.
/// - Windows: writes the registry of the user. The types are then also in Settings > Apps > Default apps.
/// - macOS: tells Launch Services about the app bundle, which has the types.
/// - Linux and the BSDs: writes the files of linux_file_types() and updates the databases of the desktop.
/// Fails with ErrorCode::io when it cannot write, and with ErrorCode::not_found when the program is empty or, on macOS,
/// is not in an app bundle.
[[nodiscard]] Result<std::vector<std::string>> install_file_types(const FileTypeSet& set,
                                                                  const std::filesystem::path& program,
                                                                  const std::filesystem::path& data_home = {});

/// Removes the types of the user, and gives one line for each place. It removes nothing of other programs. On macOS it
/// fails with ErrorCode::unsupported, because the types belong to the app bundle.
[[nodiscard]] Result<std::vector<std::string>> remove_file_types(const FileTypeSet& set,
                                                                 const std::filesystem::path& data_home = {});

/// Tells if the types are registered for the user with this program file. A program that moved to another folder is not
/// registered. On macOS, it tells if program is in an app bundle.
[[nodiscard]] bool file_types_installed(const FileTypeSet& set, const std::filesystem::path& program,
                                        const std::filesystem::path& data_home = {});

}  // namespace dc
