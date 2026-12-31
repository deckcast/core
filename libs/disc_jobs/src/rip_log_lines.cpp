// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "rip_log_lines.hpp"

#include <deckcast/cd/rip_log.hpp>
#include <deckcast/disc_jobs/hdcd_scan.hpp>

#include <algorithm>
#include <array>
#include <cstdio>

namespace dc::disc_jobs {

namespace {

/// Gives the codec name for the log.
const char* codec_name(const std::optional<media::Codec>& codec) {
    if (!codec) {
        return "WAV";
    }
    switch (*codec) {
        case media::Codec::flac: return "FLAC";
        case media::Codec::alac: return "ALAC";
        case media::Codec::mp3: return "MP3";
        case media::Codec::aac: return "AAC";
        case media::Codec::opus: return "Opus";
        case media::Codec::vorbis: return "Vorbis";
        case media::Codec::wav: return "WAV";
    }
    return "unknown";
}

/// Gives the CTDB lines of the log: the result of each track, or why there is none.
std::string ctdb_log(const std::optional<cd::CtdbData>& ctdb, const RipReport& report) {
    if (!ctdb) {
        return "CTDB: not checked\n";
    }
    if (!ctdb->found) {
        return "CTDB: the disc is not in the database\n";
    }
    if (!report.ctdb_found) {
        return "CTDB: not checked, because the rip does not have all tracks\n";
    }
    std::string out = "CTDB: " + std::to_string(ctdb->entries.size()) + " entries\n";
    for (const auto& t : report.tracks) {
        if (!t.ctdb) {
            continue;
        }
        std::array<char, 16> crc{};
        std::snprintf(crc.data(), crc.size(), "%08X", static_cast<unsigned>(t.ctdb->crc));
        std::string line = "  Track " + std::to_string(t.number) + ": CRC " + crc.data() + ", ";
        if (!t.ctdb->checked) {
            line += "too short to check";
        } else if (t.ctdb->accurate()) {
            line += "accurate (confidence " + std::to_string(t.ctdb->confidence) + " of " +
                    std::to_string(t.ctdb->total) + ")";
            if (t.ctdb->shift != 0) {
                line += " with a shift of " + std::to_string(t.ctdb->shift) + " samples";
            }
        } else {
            line += "not accurate (" + std::to_string(t.ctdb->total) + " rips in the database)";
        }
        out += line + "\n";
    }
    return out;
}

/// Gives the HDCD lines of the log: the tracks with HDCD and their decoded files.
std::string hdcd_log(const RipReport& report, const std::filesystem::path& folder) {
    const auto found = std::count_if(report.tracks.begin(), report.tracks.end(),
                                     [](const TrackResult& t) { return t.hdcd.has_value(); });
    if (found == 0) {
        return "HDCD: not found\n";
    }
    std::string out = "HDCD: found in " + std::to_string(found) + " of " + std::to_string(report.tracks.size()) +
                      " tracks. The files hold the audio of the disc without a change\n";
    for (const auto& t : report.tracks) {
        if (!t.hdcd) {
            continue;
        }
        out += "  Track " + std::to_string(t.number) + ": " + hdcd_summary(*t.hdcd) + "\n";
        if (!t.hdcd_output.empty()) {
            out += "  Track " + std::to_string(t.number) +
                   " decoded: " + t.hdcd_output.lexically_relative(folder).generic_string() + "\n";
        }
        if (!t.hdcd_error.empty()) {
            out += "  Track " + std::to_string(t.number) + " decode failed: " + t.hdcd_error + "\n";
        }
    }
    return out;
}

/// Gives the test and copy lines of the log: both CRCs of each track.
std::string test_log(const RipReport& report) {
    const auto tested =
        std::count_if(report.tracks.begin(), report.tracks.end(), [](const TrackResult& t) { return t.test; });
    if (tested == 0) {
        return "Test and copy: off\n";
    }
    const auto same = std::count_if(report.tracks.begin(), report.tracks.end(),
                                    [](const TrackResult& t) { return t.test && t.test->matches(); });
    std::string out = "Test and copy: " + std::to_string(same) + " of " + std::to_string(tested) +
                      " tracks gave the same CRC in both reads\n";
    for (const auto& t : report.tracks) {
        if (!t.test) {
            continue;
        }
        std::array<char, 80> line{};
        std::snprintf(line.data(), line.size(), "  Track %d: test read CRC %08X, second read CRC %08X, %s\n", t.number,
                      static_cast<unsigned>(t.test->test_crc), static_cast<unsigned>(t.test->copy_crc),
                      t.test->matches() ? "same" : "different");
        out += line.data();
    }
    return out;
}

/// Gives the CTDB repair and submission lines of the log.
std::string ctdb_repair_log(const RipReport& report) {
    std::string out;
    if (report.ctdb_repair) {
        const auto& r = *report.ctdb_repair;
        if (r.repaired) {
            out += "CTDB repair: " + ctdb_repair_summary(r) + " with entry " + std::to_string(r.entry_id) + " (" +
                   std::to_string(r.npar) + " rows of repair data)\n";
            std::string list;
            for (const auto lba : r.sectors) {
                list += (list.empty() ? "" : ", ") + cd::format_msf(lba);
            }
            out += "  Repaired sectors: " + list + "\n";
        } else {
            out += "CTDB repair: " + ctdb_repair_summary(r) + "\n";
        }
    }
    if (report.ctdb_submission) {
        out += "CTDB submission: ready\n";
    } else if (!report.ctdb_submit_note.empty()) {
        out += "CTDB submission: none, " + report.ctdb_submit_note + "\n";
    }
    return out;
}

}  // namespace

/// Adds each group of lines in order.
std::string rip_log_lines(const RipReport& report, const DiscInfo& disc, const RipSettings& settings,
                          const std::optional<cd::CtdbData>& ctdb, const std::filesystem::path& folder) {
    std::string out = "\nGap handling: " + std::string(to_string(settings.gap_mode)) + "\n";
    out += std::string("Gaps: ") + (disc.gaps_scanned ? "found from the Q sub-channel" : disc.scan_note) + "\n";
    if (!disc.mcn.empty()) {
        out += "Catalogue number: " + disc.mcn + "\n";
    }
    if (disc.cdg) {
        out += "Sub-channel data: " + disc.cdg->kind() + "\n";
    }
    out += "Output format: " + std::string(codec_name(settings.codec)) + "\n";
    out += test_log(report);
    out += hdcd_log(report, folder);
    out += ctdb_log(ctdb, report);
    out += ctdb_repair_log(report);
    if (!report.cover.empty()) {
        out += "Cover: " + report.cover.filename().string() + "\n";
    }
    if (!report.cover_error.empty()) {
        out += "Cover failed: " + report.cover_error + "\n";
    }
    for (const auto& t : report.tracks) {
        if (!t.encode_error.empty()) {
            out += "Track " + std::to_string(t.number) + " encode failed: " + t.encode_error + "\n";
        }
    }
    return out;
}

}  // namespace dc::disc_jobs
