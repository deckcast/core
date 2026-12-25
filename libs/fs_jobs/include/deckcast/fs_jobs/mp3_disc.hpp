// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The rules of a data disc for MP3 players: CD players, car stereos and DVD players. They read ISO 9660
/// and Joliet in one closed session, and many have limits on folders and files. This file gives the
/// file names that set the play order, and the check of a disc against the limits. The data image
/// itself comes from data_build.hpp.

#include <deckcast/base/types.hpp>

#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace dc::fs_jobs {

/// The limits of MP3 players that check_mp3_disc() uses. The values are common limits; a player can have
/// other limits.
struct Mp3DiscLimits {
    s32 max_depth{8};       ///< The deepest folder level of ISO 9660. The root folder is level 1.
    u64 some_folders{99};   ///< More folders than this: some players do not read all of them.
    u64 most_folders{255};  ///< More folders than this: most players do not read all of them.
    u64 some_files{255};    ///< More files than this: some players do not read all of them.
    u64 most_files{999};    ///< More files than this: most players do not read all of them.
    u64 folder_files{255};  ///< More files than this in one folder: some players do not read all of them.
};

/// The kind of an issue of an MP3 disc.
enum class Mp3DiscIssueKind {
    too_deep,      ///< Folders are deeper than max_depth.
    folders,       ///< The disc has more folders than some_folders or most_folders.
    files,         ///< The disc has more files than some_files or most_files.
    folder_files,  ///< Folders have more files than folder_files.
    vbr,           ///< MP3 files have a variable bit rate.
    not_mp3,       ///< Files with the .mp3 extension are not MPEG audio.
};

/// One issue of an MP3 disc. It is a warning: the image is still built.
struct Mp3DiscIssue {
    Mp3DiscIssueKind kind{Mp3DiscIssueKind::vbr};  ///< The kind.
    u64 count{0};                    ///< The folders or files of the issue: the total for folders and files.
    u64 limit{0};                    ///< The limit that the count is more than. 0 for vbr and not_mp3.
    std::vector<std::string> paths;  ///< The paths in the image of the folders or files, at most 10.
};

/// The result of check_mp3_disc().
struct Mp3DiscCheck {
    u64 folders{0};                    ///< The folders, without the root folder.
    u64 files{0};                      ///< The files.
    u64 mp3_files{0};                  ///< The files with the .mp3 extension.
    u64 vbr_files{0};                  ///< The MP3 files with a variable bit rate.
    s32 depth{1};                      ///< The deepest folder level. The root folder is level 1.
    std::vector<Mp3DiscIssue> issues;  ///< The issues, in the order of Mp3DiscIssueKind.

    /// Tells if the disc has no issue.
    [[nodiscard]] bool ok() const noexcept { return issues.empty(); }
};

/// Gives the level of a folder in the image from its path, such as "/Music/Album" (level 3). The root
/// folder, "" or "/", is level 1.
[[nodiscard]] s32 folder_level(std::string_view image_path) noexcept;

/// Tells if a file name has the .mp3 extension, in any case.
[[nodiscard]] bool is_mp3_name(std::string_view name) noexcept;

/// Compares two file names in natural order: a run of digits compares by its number, so "Track 2" comes
/// before "Track 10". Letters compare without case. Names that are equal in this order compare by their
/// bytes.
[[nodiscard]] bool natural_less(std::string_view a, std::string_view b) noexcept;

/// Gives the name with its play number in front, such as "01 - Song.mp3", for the file at index (from 0)
/// of count files in a folder. The number has 2 digits, or more when count needs them. A name that starts
/// with the same number and a space, "-", "." or "_" is kept as it is.
[[nodiscard]] std::string numbered_name(std::string_view name, usize index, usize count);

/// Checks the folders and the files of an image against the limits. folders has the image path of each
/// folder without the root, such as "/Music/Album". files has the image path and the disk file of each
/// file. The check reads the first bytes of each MP3 file to find the bit rate mode.
[[nodiscard]] Mp3DiscCheck check_mp3_disc(const std::vector<std::string>& folders,
                                          const std::vector<std::pair<std::string, std::filesystem::path>>& files,
                                          const Mp3DiscLimits& limits = {});

/// Gives one sentence for an issue, for example "12 MP3 files have a variable bit rate (VBR). Some
/// players show the wrong time or skip in them.".
[[nodiscard]] std::string describe_mp3_issue(const Mp3DiscIssue& issue, const Mp3DiscLimits& limits = {});

}  // namespace dc::fs_jobs
