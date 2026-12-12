// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/cd/pq_sheet.hpp>

#include <deckcast/base/types.hpp>

#include <cstdio>
#include <vector>

namespace dc::cd {

namespace {

/// One row of a PQ sheet: an index of a track, or the lead-out.
struct PqRow {
    int track{0};                    ///< The track number, or 0 for the lead-out.
    int index{0};                    ///< The index number.
    s32 lba{0};                      ///< The start.
    const BurnTrack* info{nullptr};  ///< The track, for index 1 rows. Null for other rows.
};

/// Gives the rows of a layout, in disc order.
std::vector<PqRow> rows_of(const DiscLayout& layout) {
    std::vector<PqRow> rows;
    const auto starts = layout_track_starts(layout);
    for (usize t = 0; t < layout.tracks.size(); ++t) {
        const BurnTrack& track = layout.tracks[t];
        const int number = static_cast<int>(t + 1);
        if (t == 0) {
            rows.push_back({number, 0, -150, nullptr});
        } else if (track.pregap > 0) {
            rows.push_back({number, 0, starts[t] - track.pregap, nullptr});
        }
        rows.push_back({number, 1, starts[t], &track});
        for (usize i = 0; i < track.indexes.size(); ++i) {
            rows.push_back({number, static_cast<int>(i + 2), starts[t] + track.indexes[i], nullptr});
        }
    }
    rows.push_back({0, 1, layout_sectors(layout), nullptr});
    return rows;
}

/// Gives the album text of the first CD-TEXT block, or empty texts.
CdTextEntry album_text(const DiscLayout& layout) {
    if (layout.cd_text && !layout.cd_text->blocks.empty()) {
        return layout.cd_text->blocks.front().album;
    }
    return {};
}

/// Quotes a CSV field when it has a comma, a quote or a line end.
std::string csv_field(const std::string& text) {
    if (text.find_first_of(",\"\r\n") == std::string::npos) {
        return text;
    }
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"') {
            out += '"';
        }
        out += c;
    }
    return out + "\"";
}

/// Gives "Yes" or "No".
const char* yes_no(bool value) noexcept {
    return value ? "Yes" : "No";
}

}  // namespace

/// Writes an absolute disc time.
std::string format_absolute_msf(s32 lba) {
    return format_length_msf(lba + 150);
}

/// Writes a length in sectors.
std::string format_length_msf(s32 sectors) {
    if (sectors < 0) {
        sectors = 0;
    }
    char text[16];
    std::snprintf(text, sizeof text, "%02d:%02d:%02d", static_cast<int>(sectors / 4500),
                  static_cast<int>((sectors / 75) % 60), static_cast<int>(sectors % 75));
    return text;
}

/// Writes the PQ sheet of a layout as text.
std::string format_pq_sheet(const DiscLayout& layout) {
    const CdTextEntry album = album_text(layout);
    std::string out = "PQ sheet\n\n";
    const auto line = [&out](const char* name, const std::string& value) {
        char text[32];
        std::snprintf(text, sizeof text, "%-14s", name);
        out += text;
        out += value;
        out += '\n';
    };
    line("Title:", album.title.empty() ? "-" : album.title);
    line("Performer:", album.performer.empty() ? "-" : album.performer);
    line("UPC/EAN:", layout.mcn.empty() ? "-" : layout.mcn);
    line("Tracks:", std::to_string(layout.tracks.size()));
    line("Total time:", format_length_msf(layout_sectors(layout)));
    line("Lead-out:", format_absolute_msf(layout_sectors(layout)));
    line("CD-TEXT:", yes_no(layout.cd_text.has_value()));
    line("R-W subcode:", yes_no(layout.rw_subcode));
    out += "\nTrack  Index  Start     Length    ISRC          Emphasis  Copy\n";
    for (const PqRow& row : rows_of(layout)) {
        char text[128];
        if (row.track == 0) {
            std::snprintf(text, sizeof text, "%-5s  %02d     %s\n", "AA", row.index,
                          format_absolute_msf(row.lba).c_str());
        } else if (row.info != nullptr) {
            std::snprintf(text, sizeof text, "%02d     %02d     %s  %s  %-12s  %-8s  %s\n", row.track, row.index,
                          format_absolute_msf(row.lba).c_str(), format_length_msf(row.info->sectors).c_str(),
                          row.info->isrc.empty() ? "-" : row.info->isrc.c_str(), yes_no(row.info->pre_emphasis),
                          yes_no(row.info->copy_permitted));
        } else {
            std::snprintf(text, sizeof text, "%02d     %02d     %s\n", row.track, row.index,
                          format_absolute_msf(row.lba).c_str());
        }
        out += text;
    }
    return out;
}

/// Writes the PQ sheet of a layout as CSV.
std::string format_pq_csv(const DiscLayout& layout) {
    std::string out = "track,index,start,start_lba,length,isrc,pre_emphasis,copy_permitted\r\n";
    for (const PqRow& row : rows_of(layout)) {
        out += row.track == 0 ? std::string("AA") : std::to_string(row.track);
        out +=
            ',' + std::to_string(row.index) + ',' + format_absolute_msf(row.lba) + ',' + std::to_string(row.lba) + ',';
        if (row.info != nullptr) {
            out += format_length_msf(row.info->sectors) + ',' + csv_field(row.info->isrc) + ',' +
                   (row.info->pre_emphasis ? "1" : "0") + ',' + (row.info->copy_permitted ? "1" : "0");
        } else {
            out += ",,,";
        }
        out += "\r\n";
    }
    return out;
}

}  // namespace dc::cd
