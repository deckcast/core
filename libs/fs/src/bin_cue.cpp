// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/output_files.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/formats/cue.hpp>
#include <deckcast/fs/bin_cue.hpp>
#include <deckcast/fs/cd_sector.hpp>

#include "image_io.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <fstream>
#include <span>
#include <vector>

namespace dc::fs {

namespace {

/// The sectors that one read gets.
constexpr u32 kRun = 64;
/// The most indexes after INDEX 01 that a CUE sheet can name: 02 to 99.
constexpr usize kMaxIndexes = 98;
/// The control bit of a track with four channels.
constexpr u8 kControlFourChannels = 0x08;

/// Gives the TRACK type of a mode with raw sectors.
const char* cue_type(TrackMode mode) noexcept {
    switch (mode) {
        case TrackMode::audio: return "AUDIO";
        case TrackMode::mode1: return "MODE1/2352";
        case TrackMode::mode2: return "MODE2/2352";
    }
    return "AUDIO";
}

/// Gives a line that has a number of two digits, for example "REM SESSION 02".
std::string numbered(std::string_view text, int number) {
    std::array<char, 16> digits{};
    std::snprintf(digits.data(), digits.size(), "%02d", number);
    return std::string(text) + digits.data();
}

/// Gives an INDEX line at a sector of the BIN file.
std::string index_line(int number, s32 sector) {
    return numbered("    INDEX ", number) + " " + formats::format_msf(static_cast<u32>(sector)) + "\r\n";
}

/// Gives the FLAGS line of a track, or an empty text.
std::string flags_line(const ImageTrack& track) {
    std::string flags;
    if ((track.control & kControlCopy) != 0) {
        flags += " DCP";
    }
    if ((track.control & kControlFourChannels) != 0) {
        flags += " 4CH";
    }
    if ((track.control & kControlPreEmphasis) != 0 && track.mode == TrackMode::audio) {
        flags += " PRE";
    }
    return flags.empty() ? flags : "    FLAGS" + flags + "\r\n";
}

/// Tells if a track is the first track of a session after session 1.
bool starts_later_session(const DiscLayout& layout, usize i) {
    return i > 0 && layout.tracks[i - 1].session != layout.tracks[i].session;
}

/// Gives the first sector of a track that the BIN file holds: the start of the pregap. The first 150 sectors of the
/// pregap of a later session are not in the BIN file, because a CUE reader adds them.
s32 bin_first(const DiscLayout& layout, usize i) {
    constexpr auto kLeadIn = static_cast<s32>(kSectorAddressOffset);
    const auto& t = layout.tracks[i];
    return starts_later_session(layout, i) && t.start - t.pregap >= kLeadIn ? t.pregap + kLeadIn : t.pregap;
}

/// Writes the sectors of all tracks to the BIN file.
/// @param part    The temporary path of the BIN file.
/// @param name    The name of the BIN file for the messages.
/// @param image   The image, which has a valid layout.
Result<void> write_sectors(const std::filesystem::path& part, const std::string& name, DiscImage& image,
                           const std::function<void(f64)>& progress, const std::atomic<bool>* cancel) {
    const auto& layout = image.layout();
    u64 total = 0;
    for (usize i = 0; i < layout.tracks.size(); ++i) {
        total += static_cast<u64>(layout.tracks[i].end - bin_first(layout, i));
    }
    std::ofstream out(part, std::ios::binary | std::ios::trunc);
    std::vector<u8> raw(usize{kRun} * kRawSectorBytes);
    u64 done = 0;
    for (usize i = 0; i < layout.tracks.size(); ++i) {
        const s32 end = layout.tracks[i].end;
        for (s32 lba = bin_first(layout, i); lba < end;) {
            if (is_cancelled(cancel)) {
                return detail::cancelled();
            }
            const auto n = static_cast<u32>(std::min<s32>(static_cast<s32>(kRun), end - lba));
            if (auto r = image.read_raw(lba, n, raw); !r.ok()) {
                return r;
            }
            out.write(reinterpret_cast<const char*>(raw.data()),
                      static_cast<std::streamsize>(usize{n} * kRawSectorBytes));
            if (!out) {
                return fail(ErrorCode::io, "Cannot write " + name);
            }
            lba += static_cast<s32>(n);
            done += n;
            detail::report(progress, done, total);
        }
    }
    out.close();
    return out ? Result<void>{} : fail(ErrorCode::io, "Cannot write " + name);
}

}  // namespace

/// Adds the lines of each track, with the positions in the BIN file.
std::string format_bin_cue(const DiscLayout& layout, std::string_view bin_name) {
    std::string text;
    if (!layout.catalog.empty()) {
        text += "CATALOG " + layout.catalog + "\r\n";
    }
    if (layout.sessions.size() > 1) {
        text += "REM SESSION 01\r\n";
    }
    text += "FILE \"" + std::string(bin_name) + "\" BINARY\r\n";
    s32 position = 0;  // Sectors in the BIN file.
    for (usize i = 0; i < layout.tracks.size(); ++i) {
        const auto& t = layout.tracks[i];
        if (starts_later_session(layout, i)) {
            text += numbered("REM SESSION ", t.session) + "\r\n";
        }
        text += numbered("  TRACK ", t.number) + " " + cue_type(t.mode) + "\r\n" + flags_line(t);
        if (!t.isrc.empty()) {
            text += "    ISRC " + t.isrc + "\r\n";
        }
        const s32 first = bin_first(layout, i);
        if (first < t.start) {
            text += index_line(0, position);
        }
        text += index_line(1, position + (t.start - first));
        for (usize k = 0; k < std::min(t.indexes.size(), kMaxIndexes); ++k) {
            text += index_line(static_cast<int>(k) + 2, position + (t.indexes[k] - first));
        }
        position += t.end - first;
    }
    return text;
}

/// Writes the BIN file, then the CUE sheet. OutputFiles removes the temporary files after a failure.
Result<void> write_bin_cue(const std::filesystem::path& cue, DiscImage& image, const std::function<void(f64)>& progress,
                           const std::atomic<bool>* cancel) {
    const auto& layout = image.layout();
    if (!layout.valid()) {
        return fail(ErrorCode::invalid_argument, "The image has no valid layout");
    }
    if (layout.tracks.front().pregap < 0) {
        return fail(ErrorCode::invalid_argument, "The first track starts before LBA 0");
    }
    auto bin = cue;
    bin.replace_extension(".bin");
    OutputFiles files;
    const auto bin_part = files.add(bin, true);
    if (!bin_part.ok()) {
        return bin_part.error();
    }
    const auto cue_part = files.add(cue, true);
    if (!cue_part.ok()) {
        return cue_part.error();
    }
    if (auto r = write_sectors(bin_part.value(), path_to_utf8(bin), image, progress, cancel); !r.ok()) {
        return r;
    }
    std::ofstream sheet(cue_part.value(), std::ios::binary | std::ios::trunc);
    sheet << format_bin_cue(layout, path_to_utf8(bin.filename()));
    sheet.close();
    if (!sheet) {
        return fail(ErrorCode::io, "Cannot write " + path_to_utf8(cue));
    }
    if (auto r = files.commit(); !r.ok()) {
        return r;
    }
    detail::report(progress, 1, 1);
    return {};
}

}  // namespace dc::fs
