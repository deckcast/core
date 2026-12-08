// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/cd/rip_log.hpp>

#include <cstdarg>
#include <cstdio>

namespace dc::cd {

namespace {

/// Appends formatted text, as printf does.
void append(std::string& out, const char* format, ...) {
    char line[512];
    va_list args;
    va_start(args, format);
    std::vsnprintf(line, sizeof line, format, args);
    va_end(args);
    out += line;
}

/// Gives "yes" or "no".
const char* yes_no(bool value) noexcept {
    return value ? "yes" : "no";
}

}  // namespace

/// Writes an address as minutes, seconds and frames.
std::string format_msf(std::int32_t sectors) {
    const bool negative = sectors < 0;
    const std::int32_t s = negative ? -sectors : sectors;
    char text[32];
    std::snprintf(text, sizeof text, "%s%02d:%02d.%02d", negative ? "-" : "", static_cast<int>(s / 4500),
                  static_cast<int>(s / 75 % 60), static_cast<int>(s % 75));
    return text;
}

/// Writes a rip log as text.
std::string format_rip_log(const RipLog& log) {
    std::string out;
    append(out, "%s rip log\n", log.program.empty() ? "DeckCast" : log.program.c_str());
    if (!log.date.empty()) {
        append(out, "Date: %s\n", log.date.c_str());
    }
    if (!log.artist.empty() || !log.album.empty()) {
        append(out, "Album: %s / %s\n", log.artist.c_str(), log.album.c_str());
    }
    append(out, "\nDrive: %s %s (firmware %s)\n", log.drive.vendor.c_str(), log.drive.product.c_str(),
           log.drive.revision.c_str());
    append(out, "Read offset correction: %+d samples\n", log.options.read_offset);
    append(out, "Matching reads for each sector: %d, at most %d reads\n", log.options.min_reads, log.options.max_reads);
    append(out, "Cache defeat: %s\n", yes_no(log.options.defeat_cache));
    append(out, "C2 error pointers: %s\n", yes_no(log.c2_used));

    append(out, "\nTOC\n");
    append(out, "  Track |   Start  |  Length  | Start LBA |  End LBA | Type\n");
    for (std::size_t i = 0; i < log.toc.tracks.size(); ++i) {
        const auto& t = log.toc.tracks[i];
        const std::int32_t length = log.toc.track_sectors(i);
        append(out, "  %5d | %s | %s | %9d | %8d | %s%s\n", t.number, format_msf(t.lba).c_str(),
               format_msf(length).c_str(), static_cast<int>(t.lba), static_cast<int>(t.lba + length - 1),
               t.audio ? "audio" : "data", t.pre_emphasis ? ", pre-emphasis" : "");
    }
    append(out, "  Lead-out: %d\n", static_cast<int>(log.toc.leadout));
    if (log.accuraterip) {
        append(out, "AccurateRip disc: %s (%s in the database)\n", log.accuraterip->file_name().c_str(),
               log.accuraterip_found ? "found" : "not found");
    }

    int accurate = 0;
    int suspicious = 0;
    for (const auto& track : log.tracks) {
        const auto& r = track.rip;
        append(out, "\nTrack %d\n", r.number);
        if (!track.file.empty()) {
            append(out, "  File: %s\n", track.file.c_str());
        }
        append(out, "  Start: %s, length: %s\n", format_msf(r.first_lba).c_str(), format_msf(r.sectors).c_str());
        append(out, "  Peak level: %.1f %%\n", r.peak * 100.0);
        append(out, "  Copy CRC: %08X\n", static_cast<unsigned>(r.crc32));
        append(out, "  CRC without zero samples: %08X\n", static_cast<unsigned>(r.crc32_skip_zero));
        append(out, "  AccurateRip checksums: v1 %08X, v2 %08X\n", static_cast<unsigned>(r.accuraterip_v1),
               static_cast<unsigned>(r.accuraterip_v2));
        if (track.accuraterip) {
            const auto& m = *track.accuraterip;
            if (m.accurate()) {
                ++accurate;
                append(out, "  AccurateRip: accurate (confidence v1 %d, v2 %d, of %d)\n", m.confidence_v1,
                       m.confidence_v2, m.total);
            } else {
                append(out, "  AccurateRip: no match (%d rips in the database)\n", m.total);
            }
        }
        append(out, "  Extra reads: %lld\n", static_cast<long long>(r.extra_reads));
        if (r.suspicious.empty()) {
            append(out, "  Suspicious sectors: none\n");
        } else {
            ++suspicious;
            append(out, "  Suspicious sectors: %zu\n", r.suspicious.size());
            const std::size_t shown = r.suspicious.size() < 20 ? r.suspicious.size() : 20;
            for (std::size_t i = 0; i < shown; ++i) {
                append(out, "    %s (LBA %d)\n", format_msf(r.suspicious[i] - r.first_lba).c_str(),
                       static_cast<int>(r.suspicious[i]));
            }
            if (shown < r.suspicious.size()) {
                append(out, "    and %zu more\n", r.suspicious.size() - shown);
            }
        }
    }

    append(out, "\nSummary\n");
    append(out, "  Tracks ripped: %zu\n", log.tracks.size());
    append(out, "  Tracks with suspicious sectors: %d\n", suspicious);
    if (log.accuraterip) {
        append(out, "  Tracks accurate in AccurateRip: %d of %zu\n", accurate, log.tracks.size());
    }
    append(out, "  Result: %s\n", suspicious == 0 ? "no errors" : "errors found");
    return out;
}

}  // namespace dc::cd
