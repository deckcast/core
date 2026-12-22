// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "sector_bytes.hpp"
#include "text_rules.hpp"

#include <deckcast/base/path.hpp>
#include <deckcast/sacd/check.hpp>

#include <algorithm>
#include <filesystem>
#include <system_error>
#include <utility>

namespace dc::sacd {
namespace {

/// The most index points of an area (before the part for the tracks with index points).
constexpr usize kIndexTableSize = 6652;
/// The most characters of a catalog number.
constexpr usize kMaxCatalog = 16;
/// The most characters of a disc image name.
constexpr usize kMaxImageName = 32;
/// The highest index of the general genre table.
constexpr u16 kMaxGeneralGenre = 29;

/// Reads the next code point of UTF-8 text at pos and moves pos on. It gives no value for bad UTF-8.
std::optional<u32> next_code_point(std::string_view text, usize& pos) noexcept {
    const auto byte = [&](usize i) {
        /// Gives a byte of the text as an unsigned number.
        return static_cast<u32>(static_cast<unsigned char>(text[i]));
    };
    const u32 b0 = byte(pos);
    usize extra = 0;
    u32 cp = 0;
    if (b0 < 0x80) {
        ++pos;
        return b0;
    }
    if ((b0 & 0xe0) == 0xc0) {
        extra = 1;
        cp = b0 & 0x1f;
    } else if ((b0 & 0xf0) == 0xe0) {
        extra = 2;
        cp = b0 & 0x0f;
    } else if ((b0 & 0xf8) == 0xf0) {
        extra = 3;
        cp = b0 & 0x07;
    } else {
        return std::nullopt;
    }
    if (pos + extra >= text.size()) {
        return std::nullopt;
    }
    for (usize i = 1; i <= extra; ++i) {
        const u32 b = byte(pos + i);
        if ((b & 0xc0) != 0x80) {
            return std::nullopt;
        }
        cp = (cp << 6) | (b & 0x3f);
    }
    pos += extra + 1;
    return cp;
}

/// Gives the name of an area kind for messages.
std::string area_name(AreaKind kind) {
    return is_multichannel(kind) ? "multi-channel area" : "stereo area";
}

/// Gives the number of audio channels in a set of channel groups.
u32 group_channels(const ChannelGroups& g) noexcept {
    return (g.front ? 2U : 0U) + (g.surround ? 2U : 0U) + (g.center ? 1U : 0U) + (g.lfe ? 1U : 0U);
}

/// Gives the bytes of a text in a character set. A text with characters outside the set counts as its UTF-8 size.
usize text_size(const TextItem& item, CharacterSet charset) {
    return encoded_size(item.text, charset).value_or(item.text.size());
}

/// Gives the bytes of a list of text items in a sector of album, disc or area text, with the end of each item.
usize items_size(const std::vector<TextItem>& items, CharacterSet charset) {
    usize total = 0;
    for (const auto& item : items) {
        total += text_size(item, charset) + terminator_bytes(charset);
    }
    return total;
}

/// Gives the bytes of the text items of one track in one channel of the track text: a count of 4 bytes and the items.
usize track_items_size(const std::vector<TextItem>& items, CharacterSet charset) {
    usize total = 4;
    for (const auto& item : items) {
        total += item.text.empty() ? 0 : track_item_bytes(text_size(item, charset), charset);
    }
    return total;
}

/// Checks a project and collects the issues. Each member function checks one level of the project.
class Checker {
public:
    /// Makes a checker for a project with options.
    Checker(const Project& project, const CheckOptions& options) : project_(project), options_(options) {}

    /// Runs the checks and gives the issues.
    std::vector<Issue> run() {
        check_album();
        for (usize i = 0; i < project_.discs.size(); ++i) {
            const Disc& disc = project_.discs[i];
            if (!options_.disc || *options_.disc == disc.id) {
                check_disc(disc, i);
            }
        }
        return std::move(issues_);
    }

private:
    /// Adds an issue.
    void add(Severity severity, u64 disc, u64 item, std::string message) {
        issues_.push_back({severity, disc, item, std::move(message)});
    }

    /// Checks a genre of a place (for example "Album" or "Disc 1, track 2").
    void check_genre(const Genre& genre, u64 disc, u64 item, const std::string& where) {
        if (!options_.general) {
            return;
        }
        switch (genre.table) {
            case GenreTable::none:
                if (genre.index != 0) {
                    add(Severity::error, disc, item, where + ": the genre table is not used, but the genre is set");
                }
                break;
            case GenreTable::general:
                if (genre.index < 1 || genre.index > kMaxGeneralGenre) {
                    add(Severity::error, disc, item,
                        where + ": the general genre must be 1 to 29, not " + std::to_string(genre.index));
                }
                break;
            case GenreTable::japanese:
                if (genre.index < 110 || genre.index > 990 || genre.index % 10 != 0) {
                    add(Severity::error, disc, item,
                        where + ": " + std::to_string(genre.index) + " is not a code of the Japanese genre table");
                }
                break;
        }
    }

    /// Checks a date of a place.
    void check_date(const Date& date, u64 disc, const std::string& where) {
        if (!options_.general) {
            return;
        }
        if (date.month > 12) {
            add(Severity::error, disc, 0, where + ": the month of the date must be 1 to 12");
        }
        if (date.day > 31) {
            add(Severity::error, disc, 0, where + ": the day of the date must be 1 to 31");
        }
        const bool all_zero = date.year == 0 && date.month == 0 && date.day == 0;
        const bool none_zero = date.year != 0 && date.month != 0 && date.day != 0;
        if (!all_zero && !none_zero) {
            add(Severity::error, disc, 0, where + ": set the year, the month and the day of the date, or none");
        }
    }

    /// Checks a catalog number of a place.
    void check_catalog(const std::string& catalog, u64 disc, const std::string& where) {
        if (options_.general && catalog.size() > kMaxCatalog) {
            add(Severity::error, disc, 0, where + ": the catalog number is longer than 16 characters");
        }
    }

    /// Checks the text items of a place in all channels. limit is the most items in a channel, or 0 for no limit.
    void check_texts(const Texts& texts, u64 disc, u64 item, const std::string& where, usize limit) {
        if (!options_.text) {
            return;
        }
        for (usize c = 0; c < texts.size(); ++c) {
            if (texts[c].empty()) {
                continue;
            }
            const std::string channel = " in text channel " + std::to_string(c + 1);
            if (c >= project_.channels.size()) {
                add(Severity::error, disc, item,
                    where + ": there is text" + channel + ", which the album does not have");
                continue;
            }
            if (limit != 0 && texts[c].size() > limit) {
                add(Severity::error, disc, item, where + ": more than 10 text items" + channel);
            }
            for (const auto& t : texts[c]) {
                if (t.text.empty()) {
                    add(Severity::warning, disc, item, where + ": a text item without text" + channel);
                } else if (!encoded_size(t.text, project_.channels[c].charset)) {
                    add(Severity::error, disc, item,
                        where + ": \"" + t.text + "\" has characters outside the character set" + channel);
                }
            }
        }
    }

    /// Checks the album: the set, the discs, the catalog number, the genre, the date, the text channels and the
    /// master text.
    void check_album() {
        if (options_.general) {
            if (project_.set_size == 0) {
                add(Severity::error, 0, 0, "The album set size must be 1 to 65535");
            }
            if (project_.discs.size() != project_.set_size) {
                add(Severity::warning, 0, 0,
                    "The album has " + std::to_string(project_.discs.size()) + " disc(s), but the set size is " +
                        std::to_string(project_.set_size));
            }
            std::vector<u16> numbers;
            for (const auto& d : project_.discs) {
                numbers.push_back(d.number);
            }
            std::sort(numbers.begin(), numbers.end());
            for (usize i = 0; i < numbers.size(); ++i) {
                if (numbers[i] != i + 1) {
                    add(Severity::warning, 0, 0, "The discs are not numbered 1, 2, 3 and so on");
                    break;
                }
            }
        }
        check_catalog(project_.catalog, 0, "Album");
        check_genre(project_.genre, 0, 0, "Album");
        check_date(project_.date, 0, "Album");
        if (options_.text) {
            if (project_.channels.size() > kMaxTextChannels) {
                add(Severity::error, 0, 0, "The album has more than 8 text channels");
            }
            for (usize c = 0; c < project_.channels.size(); ++c) {
                const auto& lang = project_.channels[c].language;
                const bool good =
                    lang.empty() || (lang.size() == 2 && std::all_of(lang.begin(), lang.end(), [](char ch) {
                                         /// Tells if a character is a lower-case letter.
                                         return ch >= 'a' && ch <= 'z';
                                     }));
                if (!good) {
                    add(Severity::error, 0, 0,
                        "Text channel " + std::to_string(c + 1) +
                            ": the language must be an ISO 639 code of two "
                            "lower-case letters");
                }
            }
        }
        check_texts(project_.texts, 0, 0, "Album", 0);
    }

    /// Gives the number of tracks of an area kind on the discs before a disc.
    u32 tracks_before(usize disc_index, bool multichannel) const {
        u32 total = 0;
        for (usize i = 0; i < disc_index; ++i) {
            const auto& area = multichannel ? project_.discs[i].multichannel : project_.discs[i].stereo;
            if (area) {
                total += static_cast<u32>(area->tracks.size());
            }
        }
        return total;
    }

    /// Checks a disc and its areas.
    void check_disc(const Disc& disc, usize index) {
        const std::string where = "Disc " + std::to_string(disc.number);
        check_catalog(disc.catalog, disc.id, where);
        check_genre(disc.genre, disc.id, 0, where);
        check_date(disc.date, disc.id, where);
        if (options_.general) {
            if (!disc.stereo && !disc.multichannel) {
                add(Severity::error, disc.id, 0, where + ": the disc must have at least one area");
            }
            const bool name_ok = !disc.image_name.empty() && disc.image_name.size() <= kMaxImageName &&
                                 std::all_of(disc.image_name.begin(), disc.image_name.end(), [](char c) {
                                     /// Tells if a character is allowed in a disc image name.
                                     return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || c == '_';
                                 });
            if (!name_ok) {
                add(Severity::error, disc.id, 0,
                    where + ": the disc image name must be 1 to 32 characters of 0-9, A-Z and _");
            }
            if (index == 0 && disc.track_offset != 0) {
                add(Severity::error, disc.id, 0, where + ": the track offset of the first disc must be 0");
            } else if (index > 0) {
                const u32 expected = tracks_before(index, !disc.stereo && disc.multichannel);
                if (disc.track_offset != expected) {
                    add(Severity::warning, disc.id, 0,
                        where + ": the track offset is " + std::to_string(disc.track_offset) +
                            ", but the discs before it have " + std::to_string(expected) + " track(s)");
                }
            }
            if (disc.type == DiscType::hybrid && !project_.channels.empty() &&
                disc.cd_text_channel >= project_.channels.size()) {
                add(Severity::error, disc.id, 0, where + ": the text channel for the CD text does not exist");
            }
        }
        check_texts(disc.texts, disc.id, 0, where, 0);
        if (options_.text) {
            for (usize c = 0; c < project_.channels.size(); ++c) {
                const auto charset = project_.channels[c].charset;
                usize bytes = 0;
                if (c < project_.texts.size()) {
                    bytes += items_size(project_.texts[c], charset);
                }
                if (c < disc.texts.size()) {
                    bytes += items_size(disc.texts[c], charset);
                }
                if (bytes > kMaxMasterTextBytes) {
                    add(Severity::error, disc.id, 0,
                        where + ": the album and disc text of channel " + std::to_string(c + 1) + " is " +
                            std::to_string(bytes) + " bytes; the limit is 1984");
                }
            }
        }
        if (disc.stereo) {
            check_area(disc, *disc.stereo, where + ", " + area_name(disc.stereo->kind));
        }
        if (disc.multichannel) {
            check_area(disc, *disc.multichannel, where + ", " + area_name(disc.multichannel->kind));
        }
        if (disc.stereo && disc.multichannel && options_.sync) {
            check_sync(disc, *disc.stereo, *disc.multichannel, where);
        }
    }

    /// Checks the audio files of the clips of an area.
    void check_files(const Disc& disc, const Area& area, const std::string& where) {
        if (area.clips.empty()) {
            add(Severity::error, disc.id, 0, where + ": the audio data file is not specified (the area has no clips)");
            return;
        }
        bool plain_dsd = false;
        for (usize i = 0; i < area.clips.size(); ++i) {
            const Clip& clip = area.clips[i];
            const std::string at = where + ", clip " + std::to_string(i + 1);
            if (clip.file.empty()) {
                add(Severity::error, disc.id, clip.id, at + ": the audio data file is not specified");
                continue;
            }
            if (!options_.probe) {
                std::error_code ec;
                if (!std::filesystem::exists(path_from_utf8(clip.file), ec)) {
                    add(Severity::error, disc.id, clip.id, at + ": the audio data file cannot be opened: " + clip.file);
                }
                continue;
            }
            const auto probe = options_.probe(clip.file);
            if (!probe) {
                add(Severity::error, disc.id, clip.id, at + ": the audio data file cannot be opened: " + clip.file);
                continue;
            }
            if (probe->channels != area_channels(area.kind)) {
                add(Severity::error, disc.id, clip.id,
                    at + ": the file has " + std::to_string(probe->channels) + " channel(s); the area needs " +
                        std::to_string(area_channels(area.kind)));
            }
            if (probe->dsd && probe->sample_rate != kSacdDsdRate) {
                add(Severity::error, disc.id, clip.id,
                    at + ": the file is DSD at " + std::to_string(probe->sample_rate) +
                        " samples each second; an SACD needs DSD64 (2822400)");
            }
            if (probe->dsd && !probe->dst) {
                plain_dsd = true;
            }
            if (probe->frames != 0 && clip.source_start + clip.length > probe->frames) {
                add(Severity::error, disc.id, clip.id,
                    at + ": the clip ends at " + format_timecode(clip.source_start + clip.length) +
                        ", after the end of the file (" + format_timecode(probe->frames) + ")");
            }
        }
        if (plain_dsd && is_multichannel(area.kind)) {
            add(Severity::warning, disc.id, 0,
                where + ": the area uses plain DSD (DSD frame format); a multi-channel area normally uses DST");
        }
    }

    /// Checks the clip times of an area and its total time.
    void check_clip_times(const Disc& disc, const Area& area, const std::string& where) {
        for (usize i = 0; i < area.clips.size(); ++i) {
            const Clip& clip = area.clips[i];
            const std::string at = where + ", clip " + std::to_string(i + 1);
            if (clip.length == 0) {
                add(Severity::error, disc.id, clip.id, at + ": the clip has no length");
            } else if (clip.fade_in + clip.fade_out > clip.length) {
                add(Severity::error, disc.id, clip.id, at + ": the fades are longer than the clip");
            }
        }
        if (area_length(area) > kMaxAreaFrames) {
            add(Severity::error, disc.id, 0,
                where + ": the total play time " + format_timecode(area_length(area)) + " is longer than 255:59:74");
        }
    }

    /// Checks the channel groups of a track for its area kind.
    void check_groups(const Disc& disc, const Area& area, const Track& track, const std::string& at) {
        const auto& g = track.groups;
        const u32 n = group_channels(g);
        switch (area.kind) {
            case AreaKind::stereo:
            case AreaKind::stereo_extra:
                if (!(g.front && !g.surround && !g.center && !g.lfe)) {
                    add(Severity::error, disc.id, track.id, at + ": a stereo track can have only LF and RF");
                }
                break;
            case AreaKind::five:
                if (!g.front || n < 3 || g.lfe) {
                    add(Severity::error, disc.id, track.id,
                        at + ": a 5-channel track must have LF and RF, at least 3 channels and no LFE");
                }
                break;
            case AreaKind::six:
                if (!g.front || n < (g.lfe ? 4U : 3U)) {
                    add(Severity::error, disc.id, track.id,
                        at + ": a 6-channel track must have LF and RF and at least 3 channels (4 with LFE)");
                }
                break;
        }
    }

    /// Checks the tracks and the index points of an area.
    void check_tracks(const Disc& disc, const Area& area, const std::string& where) {
        if (options_.general) {
            if (area.tracks.empty()) {
                add(Severity::error, disc.id, 0, where + ": the area has no tracks");
            } else if (area.tracks.size() > kMaxTracks) {
                add(Severity::error, disc.id, 0, where + ": the area has more than 255 tracks");
            }
        }
        const u64 total = area_length(area);
        u64 previous_end = 0;
        usize indexes = 0;
        usize with_indexes = 0;
        for (usize i = 0; i < area.tracks.size(); ++i) {
            const Track& track = area.tracks[i];
            const std::string at = where + ", track " + std::to_string(i + 1);
            indexes += 1 + track.indexes.size();
            with_indexes += track.indexes.empty() ? 0U : 1U;
            if (options_.general) {
                check_groups(disc, area, track, at);
            }
            check_genre(track.genre, disc.id, track.id, at);
            check_texts(track.texts, disc.id, track.id, at, kMaxTextItems);
            if (options_.text && !track.isrc.empty() && !is_valid_isrc(track.isrc)) {
                add(Severity::error, disc.id, track.id,
                    at + ": the ISRC \"" + track.isrc +
                        "\" must be 2 letters, 3 letters or digits, 2 digits and 5 "
                        "digits");
            }
            if (!options_.times) {
                continue;
            }
            if (i > 0 && track.start < previous_end) {
                add(Severity::error, disc.id, track.id,
                    at + ": the track starts before the end of the track before it");
            }
            previous_end = track.start + track.length;
            if (track.length < kFramesPerSecond) {
                add(Severity::error, disc.id, track.id, at + ": the track is shorter than 1 s (75 frames)");
            }
            if (track.start + track.length > total) {
                add(Severity::error, disc.id, track.id,
                    at + ": the track ends at " + format_timecode(track.start + track.length) +
                        ", after the end of the audio (" + format_timecode(total) + ")");
            }
            if (track.indexes.size() > kMaxIndexes) {
                add(Severity::error, disc.id, track.id, at + ": the track has more than 254 index points");
            }
            u64 last = track.start;
            for (usize k = 0; k < track.indexes.size(); ++k) {
                const u64 index = track.indexes[k];
                const std::string ix = at + ", index " + std::to_string(k + 2);
                if (index <= track.start || index >= track.start + track.length) {
                    add(Severity::error, disc.id, track.id, ix + " is outside the track");
                } else if (index == last) {
                    add(Severity::error, disc.id, track.id, ix + " is at the same time as the index before it");
                } else if (index < last) {
                    add(Severity::error, disc.id, track.id, ix + " is before the index before it");
                }
                last = std::max(last, index);
            }
        }
        if (options_.times) {
            const usize limit = kIndexTableSize - (with_indexes + 2) / 3;
            if (indexes > limit) {
                add(Severity::error, disc.id, 0,
                    where + ": the area has " + std::to_string(indexes) + " index points; the limit is " +
                        std::to_string(limit));
            }
        }
    }

    /// Checks the text of an area: the channels without text, the area text size and the track text size.
    void check_area_text(const Disc& disc, const Area& area, const std::string& where) {
        check_texts(area.texts, disc.id, 0, where, 0);
        if (!options_.text) {
            return;
        }
        usize area_bytes = 0;
        usize track_bytes = 0;
        for (usize c = 0; c < project_.channels.size(); ++c) {
            const auto charset = project_.channels[c].charset;
            if (charset == CharacterSet::none) {
                continue;
            }
            const bool area_text = c < area.texts.size() && !area.texts[c].empty();
            if (area_text) {
                area_bytes += items_size(area.texts[c], charset);
            }
            bool track_text = false;
            for (const auto& t : area.tracks) {
                if (c < t.texts.size() && !t.texts[c].empty()) {
                    track_text = true;
                    track_bytes += track_items_size(t.texts[c], charset);
                }
            }
            const std::string channel = std::to_string(c + 1);
            if (!area_text && !track_text) {
                add(Severity::error, disc.id, 0, where + ": text channel " + channel + " has no area or track text");
            }
        }
        if (sectors_for(track_bytes) > kMaxTrackTextSectors) {
            add(Severity::error, disc.id, 0, where + ": the track text needs more than 30 sectors");
        }
        if (area_bytes > kMaxAreaTextBytes) {
            add(Severity::error, disc.id, 0,
                where + ": the area text is " + std::to_string(area_bytes) + " bytes; the limit is 1840");
        }
    }

    /// Checks an area: its files, its times, its tracks and its text.
    void check_area(const Disc& disc, const Area& area, const std::string& where) {
        if (options_.files) {
            check_files(disc, area, where);
        }
        if (options_.times) {
            check_clip_times(disc, area, where);
        }
        check_tracks(disc, area, where);
        check_area_text(disc, area, where);
    }

    /// Compares the tracks of the stereo and the multi-channel area of a disc.
    void check_sync(const Disc& disc, const Area& stereo, const Area& multi, const std::string& where) {
        if (stereo.tracks.size() != multi.tracks.size()) {
            add(Severity::warning, disc.id, 0,
                where + ": the stereo area has " + std::to_string(stereo.tracks.size()) +
                    " track(s) and the multi-channel area has " + std::to_string(multi.tracks.size()));
        }
        const usize n = std::min(stereo.tracks.size(), multi.tracks.size());
        for (usize i = 0; i < n; ++i) {
            const Track& a = stereo.tracks[i];
            const Track& b = multi.tracks[i];
            const std::string at = where + ", track " + std::to_string(i + 1);
            if (a.length != b.length) {
                add(Severity::warning, disc.id, a.id, at + ": the length is not the same in the two areas");
            }
            for (usize c = 0; c < project_.channels.size(); ++c) {
                if (text_of(a.texts, c, TextType::title) != text_of(b.texts, c, TextType::title)) {
                    add(Severity::warning, disc.id, a.id, at + ": the title is not the same in the two areas");
                    break;
                }
            }
            if (a.isrc != b.isrc) {
                add(Severity::warning, disc.id, a.id, at + ": the ISRC is not the same in the two areas");
            }
            if (a.genre != b.genre) {
                add(Severity::warning, disc.id, a.id, at + ": the genre is not the same in the two areas");
            }
        }
    }

    const Project& project_;       ///< The project.
    const CheckOptions& options_;  ///< The checks to do.
    std::vector<Issue> issues_;    ///< The issues found.
};

}  // namespace

/// Runs the checker over the project.
std::vector<Issue> check_project(const Project& project, const CheckOptions& options) {
    return Checker(project, options).run();
}

/// Looks for an issue of the error level.
bool has_errors(const std::vector<Issue>& issues) noexcept {
    return std::any_of(issues.begin(), issues.end(), [](const Issue& i) {
        /// Tells if an issue is an error.
        return i.severity == Severity::error;
    });
}

/// Checks each of the 12 characters against its part of the code.
bool is_valid_isrc(std::string_view isrc) noexcept {
    if (isrc.size() != 12) {
        return false;
    }
    const auto upper = [](char c) {
        /// Tells if a character is an upper-case letter.
        return c >= 'A' && c <= 'Z';
    };
    const auto digit = [](char c) {
        /// Tells if a character is a digit.
        return c >= '0' && c <= '9';
    };
    for (usize i = 0; i < 12; ++i) {
        const char c = isrc[i];
        const bool ok = i < 2 ? upper(c) : (i < 5 ? upper(c) || digit(c) : digit(c));
        if (!ok) {
            return false;
        }
    }
    return true;
}

/// Decodes the UTF-8 text and counts the bytes of each character in the set.
std::optional<usize> encoded_size(std::string_view utf8, CharacterSet charset) noexcept {
    usize bytes = 0;
    usize pos = 0;
    while (pos < utf8.size()) {
        const auto cp = next_code_point(utf8, pos);
        if (!cp || is_bad_control(*cp, charset)) {
            return std::nullopt;
        }
        switch (charset) {
            case CharacterSet::none: return std::nullopt;
            case CharacterSet::ascii:
                if (*cp >= 0x80) {
                    return std::nullopt;
                }
                bytes += 1;
                break;
            case CharacterSet::latin1:
            case CharacterSet::latin1_escape:
                if (*cp > 0xff) {
                    return std::nullopt;
                }
                bytes += 1;
                break;
            case CharacterSet::japanese:
            case CharacterSet::korean:
            case CharacterSet::chinese_gb:
            case CharacterSet::chinese_big5: bytes += *cp < 0x80 ? 1U : 2U; break;
        }
    }
    return bytes;
}

}  // namespace dc::sacd
