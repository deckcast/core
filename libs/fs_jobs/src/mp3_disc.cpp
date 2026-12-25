// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/text.hpp>
#include <deckcast/fs_jobs/mp3_disc.hpp>

#include <deckcast/formats/mpeg_audio.hpp>

#include <algorithm>
#include <map>

namespace dc::fs_jobs {

namespace {

/// The most paths that an issue keeps.
constexpr usize kMaxPaths = 10;

using text::ascii_lower;

/// Tells if a byte is an ASCII digit.
bool digit(char c) noexcept {
    return c >= '0' && c <= '9';
}

/// Gives the parent folder of an image path: "/A/b.mp3" gives "/A", "/b.mp3" gives "".
std::string_view parent_of(std::string_view path) noexcept {
    const usize slash = path.rfind('/');
    return slash == std::string_view::npos ? std::string_view() : path.substr(0, slash);
}

/// Adds a path to an issue when the issue has fewer than kMaxPaths paths.
void keep_path(Mp3DiscIssue& issue, std::string_view path) {
    if (issue.paths.size() < kMaxPaths) {
        issue.paths.emplace_back(path.empty() ? "/" : path);
    }
}

/// Gives the issue of a count: the most limit when the count is more than it, else the some limit, else none.
void count_issue(Mp3DiscCheck& check, Mp3DiscIssueKind kind, u64 count, u64 some, u64 most) {
    if (count > some) {
        check.issues.push_back({kind, count, count > most ? most : some, {}});
    }
}

/// Gives "1 folder" or "N folders".
std::string plural(u64 n, std::string_view one, std::string_view many) {
    return std::to_string(n) + " " + std::string(n == 1 ? one : many);
}

/// Gives the paths of an issue as text: ": /A, /B and 3 more".
std::string path_list(const Mp3DiscIssue& issue) {
    if (issue.paths.empty()) {
        return {};
    }
    std::string text = ": ";
    for (usize i = 0; i < issue.paths.size() && i < 3; ++i) {
        text += (i == 0 ? "" : ", ") + issue.paths[i];
    }
    if (issue.count > 3) {
        text += " and " + std::to_string(issue.count - 3) + " more";
    }
    return text;
}

}  // namespace

/// Counts the names in the path. Each name is one level below the root.
s32 folder_level(std::string_view image_path) noexcept {
    s32 level = 1;
    bool in_name = false;
    for (const char c : image_path) {
        if (c == '/') {
            in_name = false;
        } else if (!in_name) {
            in_name = true;
            ++level;
        }
    }
    return level;
}

/// Compares the last four bytes with ".mp3" without case.
bool is_mp3_name(std::string_view name) noexcept {
    if (name.size() < 4) {
        return false;
    }
    const std::string_view ext = name.substr(name.size() - 4);
    return ext[0] == '.' && ascii_lower(ext[1]) == 'm' && ascii_lower(ext[2]) == 'p' && ext[3] == '3';
}

/// Walks the two names together. Two runs of digits compare by their value: first by the number of digits
/// without the zeros in front, then digit by digit. Other bytes compare without case.
bool natural_less(std::string_view a, std::string_view b) noexcept {
    usize i = 0;
    usize j = 0;
    while (i < a.size() && j < b.size()) {
        if (digit(a[i]) && digit(b[j])) {
            while (i < a.size() && a[i] == '0') {
                ++i;
            }
            while (j < b.size() && b[j] == '0') {
                ++j;
            }
            usize ei = i;
            usize ej = j;
            while (ei < a.size() && digit(a[ei])) {
                ++ei;
            }
            while (ej < b.size() && digit(b[ej])) {
                ++ej;
            }
            if (ei - i != ej - j) {
                return ei - i < ej - j;
            }
            const int c = a.substr(i, ei - i).compare(b.substr(j, ej - j));
            if (c != 0) {
                return c < 0;
            }
            i = ei;
            j = ej;
            continue;
        }
        const char x = ascii_lower(a[i]);
        const char y = ascii_lower(b[j]);
        if (x != y) {
            return static_cast<u8>(x) < static_cast<u8>(y);
        }
        ++i;
        ++j;
    }
    if (i < a.size() || j < b.size()) {
        return j < b.size();
    }
    return a < b;
}

/// Writes the number with zeros in front, then keeps a name that has it already, else puts it with " - " in
/// front of the name.
std::string numbered_name(std::string_view name, usize index, usize count) {
    usize width = 2;
    for (usize n = count; n >= 100; n /= 10) {
        ++width;
    }
    std::string number = std::to_string(index + 1);
    if (number.size() < width) {
        number.insert(0, width - number.size(), '0');
    }
    if (name.size() > number.size() && name.starts_with(number) &&
        std::string_view(" -._").find(name[number.size()]) != std::string_view::npos) {
        return std::string(name);
    }
    return number + " - " + std::string(name);
}

/// Finds the depth of each folder, counts the files of each folder, and reads the bit rate mode of each MP3
/// file.
Mp3DiscCheck check_mp3_disc(const std::vector<std::string>& folders,
                            const std::vector<std::pair<std::string, std::filesystem::path>>& files,
                            const Mp3DiscLimits& limits) {
    Mp3DiscCheck check;
    check.folders = folders.size();
    check.files = files.size();

    Mp3DiscIssue deep{Mp3DiscIssueKind::too_deep, 0, static_cast<u64>(limits.max_depth), {}};
    for (const auto& folder : folders) {
        const s32 level = folder_level(folder);
        check.depth = std::max(check.depth, level);
        if (level > limits.max_depth) {
            ++deep.count;
            keep_path(deep, folder);
        }
    }
    if (deep.count > 0) {
        check.issues.push_back(std::move(deep));
    }
    count_issue(check, Mp3DiscIssueKind::folders, check.folders, limits.some_folders, limits.most_folders);
    count_issue(check, Mp3DiscIssueKind::files, check.files, limits.some_files, limits.most_files);

    std::map<std::string_view, u64> per_folder;
    for (const auto& [path, disk] : files) {
        ++per_folder[parent_of(path)];
    }
    Mp3DiscIssue full{Mp3DiscIssueKind::folder_files, 0, limits.folder_files, {}};
    for (const auto& [folder, count] : per_folder) {
        if (count > limits.folder_files) {
            ++full.count;
            keep_path(full, folder);
        }
    }
    if (full.count > 0) {
        check.issues.push_back(std::move(full));
    }

    Mp3DiscIssue vbr{Mp3DiscIssueKind::vbr, 0, 0, {}};
    Mp3DiscIssue bad{Mp3DiscIssueKind::not_mp3, 0, 0, {}};
    for (const auto& [path, disk] : files) {
        if (!is_mp3_name(path)) {
            continue;
        }
        ++check.mp3_files;
        const auto info = formats::read_mpeg_audio_info(disk);
        if (!info.ok()) {
            ++bad.count;
            keep_path(bad, path);
        } else if (info.value().mode == formats::MpegBitrateMode::variable) {
            ++vbr.count;
            keep_path(vbr, path);
        }
    }
    check.vbr_files = vbr.count;
    if (vbr.count > 0) {
        check.issues.push_back(std::move(vbr));
    }
    if (bad.count > 0) {
        check.issues.push_back(std::move(bad));
    }
    return check;
}

/// Writes the count, the limit and why it is a problem, then the first paths.
std::string describe_mp3_issue(const Mp3DiscIssue& issue, const Mp3DiscLimits& limits) {
    const bool most_folders = issue.limit >= limits.most_folders;
    const bool most_files = issue.limit >= limits.most_files;
    switch (issue.kind) {
        case Mp3DiscIssueKind::too_deep:
            return plural(issue.count, "folder is", "folders are") + " deeper than " + std::to_string(issue.limit) +
                   " levels. Players do not show deeper folders" + path_list(issue) + ".";
        case Mp3DiscIssueKind::folders:
            return "The disc has " + std::to_string(issue.count) + " folders. " + (most_folders ? "Most" : "Some") +
                   " players read only " + std::to_string(issue.limit) + " folders.";
        case Mp3DiscIssueKind::files:
            return "The disc has " + std::to_string(issue.count) + " files. " + (most_files ? "Most" : "Some") +
                   " players read only " + std::to_string(issue.limit) + " files.";
        case Mp3DiscIssueKind::folder_files:
            return plural(issue.count, "folder has", "folders have") + " more than " + std::to_string(issue.limit) +
                   " files. Some players read only the first " + std::to_string(issue.limit) + " files of a folder" +
                   path_list(issue) + ".";
        case Mp3DiscIssueKind::vbr:
            return plural(issue.count, "MP3 file has", "MP3 files have") +
                   " a variable bit rate (VBR). Some players show the wrong time or cannot seek in them" +
                   path_list(issue) + ".";
        case Mp3DiscIssueKind::not_mp3:
            return plural(issue.count, ".mp3 file is", ".mp3 files are") + " not MP3 audio. Players skip them" +
                   path_list(issue) + ".";
    }
    return {};
}

}  // namespace dc::fs_jobs
