// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/disc_jobs/cue_sheet.hpp>

#include <deckcast/base/types.hpp>
#include <deckcast/formats/cue.hpp>

#include <algorithm>
#include <cstdio>

namespace dc::disc_jobs {

namespace {

/// Adds the TRACK line and the text, ISRC and flags of a track.
void track_header(std::string& out, const AlbumMetadata& album, const CueTrackFile& file) {
    char number[8];
    std::snprintf(number, sizeof number, "%02d", file.plan.number);
    append_cue_line(out, std::string("  TRACK ") + number + " AUDIO");
    if (const auto* t = album.track(file.plan.number); t != nullptr) {
        if (!t->title.empty()) {
            append_cue_line(out, "    TITLE " + cue_quoted(t->title));
        }
        const std::string& performer = t->artist.empty() ? album.artist : t->artist;
        if (!performer.empty()) {
            append_cue_line(out, "    PERFORMER " + cue_quoted(performer));
        }
        if (!t->composer.empty()) {
            append_cue_line(out, "    SONGWRITER " + cue_quoted(t->composer));
        }
    }
    if (!file.isrc.empty()) {
        append_cue_line(out, "    ISRC " + file.isrc);
    }
    if (file.pre_emphasis || file.copy_permitted) {
        std::string flags = "    FLAGS";
        if (file.copy_permitted) {
            flags += " DCP";
        }
        if (file.pre_emphasis) {
            flags += " PRE";
        }
        append_cue_line(out, flags);
    }
}

}  // namespace

/// Changes each double quote to a single quote, then adds the quotes.
std::string cue_quoted(std::string text) {
    std::replace(text.begin(), text.end(), '"', '\'');
    std::string out;
    out.reserve(text.size() + 2);
    out += '"';
    out += text;
    out += '"';
    return out;
}

/// Adds the text and CRLF.
void append_cue_line(std::string& out, std::string_view text) {
    out += text;
    out += "\r\n";
}

/// Limits the count to 0 or more, then formats it.
std::string cue_msf(s32 sectors) {
    return formats::format_msf(static_cast<u32>(std::max(sectors, 0)));
}

/// Writes the album lines, then a FILE block for each file, with the index lines of the gap mode.
std::string make_cue_sheet(const AlbumMetadata& album, const std::vector<CueTrackFile>& files, GapMode mode,
                           const std::string& catalog, const std::string& comment) {
    std::string out;
    if (!album.genre.empty()) {
        append_cue_line(out, "REM GENRE " + cue_quoted(album.genre));
    }
    if (!album.date.empty()) {
        append_cue_line(out, "REM DATE " + album.date);
    }
    if (!album.disc_id.empty()) {
        append_cue_line(out, "REM MUSICBRAINZ_DISCID " + album.disc_id);
    }
    if (!comment.empty()) {
        append_cue_line(out, "REM COMMENT " + cue_quoted(comment));
    }
    if (!catalog.empty()) {
        append_cue_line(out, "CATALOG " + catalog);
    }
    if (!album.artist.empty()) {
        append_cue_line(out, "PERFORMER " + cue_quoted(album.artist));
    }
    if (!album.title.empty()) {
        append_cue_line(out, "TITLE " + cue_quoted(album.title));
    }
    for (usize i = 0; i < files.size(); ++i) {
        const auto& file = files[i];
        const bool header_done = mode == GapMode::append_to_previous && file.plan.pregap > 0 && i > 0;
        append_cue_line(out, "FILE " + cue_quoted(file.file_name) + " WAVE");
        if (!header_done) {
            track_header(out, album, file);
        }
        switch (mode) {
            case GapMode::append_to_previous: append_cue_line(out, "    INDEX 01 00:00:00"); break;
            case GapMode::leave_out:
                if (file.plan.pregap > 0 && i > 0) {
                    append_cue_line(out, "    PREGAP " + cue_msf(file.plan.pregap));
                }
                append_cue_line(out, "    INDEX 01 00:00:00");
                break;
            case GapMode::append_to_next:
                if (file.plan.index1 > file.plan.first) {
                    append_cue_line(out, "    INDEX 00 00:00:00");
                }
                append_cue_line(out, "    INDEX 01 " + cue_msf(file.plan.index1 - file.plan.first));
                break;
        }
        // In append_to_previous, the next track starts with its pregap in this file.
        if (mode == GapMode::append_to_previous && i + 1 < files.size() && files[i + 1].plan.pregap > 0) {
            const auto& next = files[i + 1];
            track_header(out, album, next);
            append_cue_line(out, "    INDEX 00 " + cue_msf(next.plan.index1 - next.plan.pregap - file.plan.first));
        }
    }
    return out;
}

}  // namespace dc::disc_jobs
