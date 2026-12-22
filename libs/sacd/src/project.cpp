// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/sacd/project.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <utility>

namespace dc::sacd {

/// Gives 5 or 6 for the multi-channel kinds and 2 for the stereo kinds.
u32 area_channels(AreaKind kind) noexcept {
    switch (kind) {
        case AreaKind::five: return 5;
        case AreaKind::six: return 6;
        case AreaKind::stereo:
        case AreaKind::stereo_extra: break;
    }
    return 2;
}

/// Tells if the kind has 5 or 6 channels.
bool is_multichannel(AreaKind kind) noexcept {
    return kind == AreaKind::five || kind == AreaKind::six;
}

/// Gives the groups of the channels of the kind.
ChannelGroups area_groups(AreaKind kind) noexcept {
    switch (kind) {
        case AreaKind::five: return {true, true, true, false};
        case AreaKind::six: return {true, true, true, true};
        case AreaKind::stereo:
        case AreaKind::stereo_extra: break;
    }
    return {true, false, false, false};
}

/// Makes the album, its text channel and its first disc.
Project new_project(std::string_view title) {
    Project p;
    p.channels.push_back({CharacterSet::latin1, "en"});
    set_text(p.texts, 0, TextType::title, std::string(title));
    Disc disc;
    disc.id = p.new_id();
    disc.stereo = Area{};
    p.discs.push_back(std::move(disc));
    return p;
}

/// Adds the lengths of the clips.
u64 area_length(const Area& area) noexcept {
    u64 total = 0;
    for (const auto& c : area.clips) {
        total += c.length;
    }
    return total;
}

/// Adds the lengths of the clips before the clip.
std::optional<u64> clip_start(const Area& area, u64 clip_id) noexcept {
    u64 at = 0;
    for (const auto& c : area.clips) {
        if (c.id == clip_id) {
            return at;
        }
        at += c.length;
    }
    return std::nullopt;
}

/// Adds the clip and, if asked, a track at the same time.
u64 add_clip(Project& project, Area& area, std::string file, u64 source_start, u64 length, bool add_track) {
    const u64 start = area_length(area);
    Clip clip;
    clip.id = project.new_id();
    clip.file = std::move(file);
    clip.source_start = source_start;
    clip.length = length;
    area.clips.push_back(clip);
    if (add_track) {
        Track track;
        track.id = project.new_id();
        track.start = start;
        track.length = length;
        track.groups = area_groups(area.kind);
        area.tracks.push_back(std::move(track));
    }
    return clip.id;
}

/// Puts a track on each clip and keeps the old track data by number.
void tracks_from_clips(Project& project, Area& area) {
    std::vector<Track> old = std::move(area.tracks);
    area.tracks.clear();
    u64 at = 0;
    for (usize i = 0; i < area.clips.size(); ++i) {
        Track track;
        if (i < old.size()) {
            track = old[i];
            track.indexes.clear();
        } else {
            track.id = project.new_id();
            track.groups = area_groups(area.kind);
        }
        track.start = at;
        track.length = area.clips[i].length;
        at += track.length;
        area.tracks.push_back(std::move(track));
    }
}

/// Finds the first item of the type in the channel.
std::string text_of(const Texts& texts, usize channel, TextType type) {
    if (channel >= texts.size()) {
        return {};
    }
    for (const auto& item : texts[channel]) {
        if (item.type == type && !item.phonetic) {
            return item.text;
        }
    }
    return {};
}

/// Changes, adds or removes the first item of the type in the channel.
void set_text(Texts& texts, usize channel, TextType type, std::string text) {
    if (texts.size() <= channel) {
        if (text.empty()) {
            return;
        }
        texts.resize(channel + 1);
    }
    auto& items = texts[channel];
    const auto it = std::find_if(items.begin(), items.end(), [type](const TextItem& item) {
        /// Finds the first item of the type that is not phonetic.
        return item.type == type && !item.phonetic;
    });
    if (text.empty()) {
        if (it != items.end()) {
            items.erase(it);
        }
        return;
    }
    if (it != items.end()) {
        it->text = std::move(text);
    } else {
        items.push_back({type, false, std::move(text)});
    }
}

/// Splits the frames into minutes, seconds and frames.
std::string format_timecode(u64 frames) {
    const u64 f = frames % kFramesPerSecond;
    const u64 s = (frames / kFramesPerSecond) % 60;
    const u64 m = frames / kFramesPerSecond / 60;
    std::array<char, 32> buf{};
    std::snprintf(buf.data(), buf.size(), "%03llu:%02llu:%02llu", static_cast<unsigned long long>(m),
                  static_cast<unsigned long long>(s), static_cast<unsigned long long>(f));
    return buf.data();
}

/// Reads up to three numbers with colons between them.
std::optional<u64> parse_timecode(std::string_view text) noexcept {
    std::array<u64, 3> parts{};
    usize count = 0;
    bool digit = false;
    for (const char c : text) {
        if (c >= '0' && c <= '9') {
            if (count == 0) {
                count = 1;
            }
            const u64 value = parts[count - 1] * 10 + static_cast<u64>(c - '0');
            if (value > 1'000'000) {
                return std::nullopt;
            }
            parts[count - 1] = value;
            digit = true;
        } else if (c == ':' && digit && count < 3) {
            ++count;
            digit = false;
        } else {
            return std::nullopt;
        }
    }
    if (count < 2 || !digit) {
        return std::nullopt;
    }
    const u64 frames = parts[count - 1];
    const u64 seconds = parts[count - 2];
    const u64 minutes = count == 3 ? parts[0] : 0;
    if (frames >= kFramesPerSecond || seconds >= 60) {
        return std::nullopt;
    }
    return (minutes * 60 + seconds) * kFramesPerSecond + frames;
}

}  // namespace dc::sacd
