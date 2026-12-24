// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/disc_jobs/gap_plan.hpp>

#include <deckcast/base/types.hpp>

#include <algorithm>

namespace dc::disc_jobs {

/// Gives the name that the settings and the log use.
const char* to_string(GapMode mode) noexcept {
    switch (mode) {
        case GapMode::append_to_previous: return "append to previous track";
        case GapMode::leave_out: return "leave out";
        case GapMode::append_to_next: return "append to next track";
    }
    return "unknown";
}

/// Compares the name with the names of the settings: "previous", "leave-out" and "next".
std::optional<GapMode> parse_gap_mode(std::string_view name) noexcept {
    if (name == "previous" || name == "append-to-previous") {
        return GapMode::append_to_previous;
    }
    if (name == "leave-out" || name == "none") {
        return GapMode::leave_out;
    }
    if (name == "next" || name == "append-to-next") {
        return GapMode::append_to_next;
    }
    return std::nullopt;
}

/// Uses the TOC start of each audio track and the pregap of the next track to set the file range.
std::vector<TrackFile> plan_track_files(const cd::Toc& toc, std::span<const s32> pregaps, GapMode mode) {
    const auto audio = toc.audio_tracks();
    std::vector<TrackFile> files;
    files.reserve(audio.size());
    for (usize k = 0; k < audio.size(); ++k) {
        const usize index = audio[k];
        TrackFile file;
        file.toc_index = index;
        file.number = toc.tracks[index].number;
        file.index1 = toc.tracks[index].lba;
        // The end of the TOC range of the track: the start of the next track, or the end of the audio.
        const bool last = k + 1 == audio.size();
        const s32 toc_end = last ? std::min(toc.track_end(index), toc.audio_leadout()) : toc.track_end(index);
        const s32 length = std::max(toc_end - file.index1, 0);
        // The pregap of the track (not of the first track) and of the next track. A pregap cannot be
        // longer than the track before it.
        auto pregap_of = [&](usize audio_index, s32 limit) -> s32 {
            if (audio_index == 0 || audio_index >= audio.size() || audio_index >= pregaps.size()) {
                return 0;
            }
            return std::clamp(pregaps[audio_index], s32{0}, limit);
        };
        const s32 next_pregap = last ? 0 : pregap_of(k + 1, length);
        if (k > 0) {
            file.pregap = pregap_of(k, std::max(toc.track_sectors(audio[k - 1]), s32{0}));
        }
        file.first = file.index1;
        file.end = toc_end;
        switch (mode) {
            case GapMode::append_to_previous: break;
            case GapMode::leave_out: file.end = toc_end - next_pregap; break;
            case GapMode::append_to_next:
                file.first = file.index1 - file.pregap;
                file.end = toc_end - next_pregap;
                break;
        }
        files.push_back(file);
    }
    return files;
}

}  // namespace dc::disc_jobs
