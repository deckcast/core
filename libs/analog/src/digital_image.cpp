// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analog/export.hpp>
#include <deckcast/analog/sound.hpp>
#include <deckcast/base/file_bytes.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/fs/bin_cue.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/disc_image.hpp>

#include <algorithm>
#include <array>
#include <fstream>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace dc::analog {

namespace {

constexpr usize kSectorBytes = fs::kRawSectorBytes;
/// The first 12 bytes of a data sector.
constexpr std::array<u8, 12> kSync = {0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0};
/// The largest distance between the address in a data sector and the Q sub-channel, in sectors. The standard permits
/// one second.
constexpr u32 kMaxHeaderOffset = 75;
/// The first number of the track field for the lead-out.
constexpr u8 kLeadOut = 100;

/// Puts the sectors of the digital track in a BIN file, and keeps the tracks.
class ImageBuilder {
public:
    /// Makes the builder on an open file.
    explicit ImageBuilder(std::ofstream& bin) : bin_(bin) {}

    /// Adds a section of the digital track.
    void add(const DigitalSection& section) {
        if (section.position) {
            next_ = section.position->absolute;
            control_ = section.position->control;
            in_programme_ = section.position->track < kLeadOut;
            if (in_programme_) {
                note_track(*section.position);
            }
        }
        if (!next_) {
            return;
        }
        // A section with a damaged Q sub-channel continues the last one.
        const u32 address = *next_;
        ++*next_;
        if (!in_programme_) {
            stream_.clear();
            stream_bad_.clear();
        } else if ((control_ & fs::kControlData) == 0) {
            stream_.clear();
            stream_bad_.clear();
            put(address, section.data, section.bad_bytes != 0);
        } else {
            stream_.insert(stream_.end(), section.data.begin(), section.data.end());
            stream_bad_.insert(stream_bad_.end(), section.bad.begin(), section.bad.end());
            take_data_sectors(address);
        }
    }

    /// Tells if a write failed.
    [[nodiscard]] bool failed() const { return !bin_; }

    /// Gives the tracks and fills the numbers of the report.
    fs::DiscLayout finish(DigitalImageReport& report) const {
        fs::DiscLayout layout;
        if (states_.empty()) {
            return layout;
        }
        const auto sectors = static_cast<s32>(states_.size());
        report.first_sector = *base_;
        report.sectors = static_cast<u32>(states_.size());
        report.missing = static_cast<u32>(std::count(states_.begin(), states_.end(), State::missing));
        report.damaged = static_cast<u32>(std::count(states_.begin(), states_.end(), State::damaged));
        const auto place = [&](u32 address) {
            return std::clamp(static_cast<s32>(address) - static_cast<s32>(*base_), 0, sectors);
        };
        for (const auto& [number, track] : tracks_) {
            fs::ImageTrack out;
            out.number = number;
            out.control = track.control;
            const bool data = (track.control & fs::kControlData) != 0;
            out.mode = !data ? fs::TrackMode::audio : track.mode == 2 ? fs::TrackMode::mode2 : fs::TrackMode::mode1;
            out.start = place(track.start.value_or(track.last));
            out.pregap = std::min(place(track.first), out.start);
            for (const u32 index : track.indexes) {
                out.indexes.push_back(place(index));
            }
            // A track ends where the next track starts.
            if (!layout.tracks.empty()) {
                fs::ImageTrack& before = layout.tracks.back();
                before.end = out.pregap;
                if (before.end <= before.start || (!before.indexes.empty() && before.end <= before.indexes.back())) {
                    out.pregap = before.pregap;
                    layout.tracks.pop_back();
                }
            }
            layout.tracks.push_back(out);
        }
        layout.tracks.back().end = sectors;
        layout.sessions.push_back({1, sectors, 0});
        report.tracks = layout.tracks.size();
        report.data_tracks = static_cast<usize>(std::count_if(
            layout.tracks.begin(), layout.tracks.end(), [](const auto& t) { return t.mode != fs::TrackMode::audio; }));
        return layout;
    }

private:
    /// What the image has for a sector.
    enum class State : u8 { missing, damaged, good };

    /// The facts of a track, with disc times in 1/75 s.
    struct Track {
        u8 control{0};
        u8 mode{1};                ///< The mode in the headers of the data sectors.
        u32 first{0};              ///< The first sector, which can be in the pregap.
        std::optional<u32> start;  ///< The start of index 1.
        std::vector<u32> indexes;  ///< The starts of index 2 and more.
        u32 last{0};               ///< The last sector.
    };

    /// Adds a position to the facts of its track.
    void note_track(const DigitalPosition& position) {
        const auto [it, fresh] = tracks_.try_emplace(position.track);
        Track& track = it->second;
        if (fresh) {
            track.control = position.control;
            track.first = position.absolute;
        }
        track.first = std::min(track.first, position.absolute);
        track.last = std::max(track.last, position.absolute);
        if (position.index == 0) {
            return;
        }
        if (!track.start && position.absolute >= position.relative) {
            track.start = position.absolute - position.relative;
        }
        // Only a change that the capture shows gives the start of an index.
        if (position.index == last_index_ + 1 && position.track == last_track_ &&
            position.index == track.indexes.size() + 2) {
            track.indexes.push_back(position.absolute);
        }
        last_index_ = position.index;
        last_track_ = position.track;
    }

    /// Writes a sector to its place. A good sector is not replaced.
    void put(u32 address, std::span<const u8> sector, bool damaged) {
        if (address < fs::kSectorAddressOffset) {
            return;  // The pause before the first track is not in an image.
        }
        if (!base_) {
            base_ = address;
        }
        if (address < *base_) {
            return;
        }
        const usize place = address - *base_;
        if (place >= states_.size()) {
            states_.resize(place + 1, State::missing);
        }
        if (states_[place] != State::missing && (damaged || states_[place] == State::good)) {
            return;
        }
        states_[place] = damaged ? State::damaged : State::good;
        bin_.seekp(static_cast<std::streamoff>(place * kSectorBytes));
        bin_.write(reinterpret_cast<const char*>(sector.data()), static_cast<std::streamsize>(sector.size()));
    }

    /// Takes the complete sectors out of the stream of a data track.
    /// @param address  The disc time of the last section.
    void take_data_sectors(u32 address) {
        usize at = 0;
        while (at + kSectorBytes <= stream_.size()) {
            const auto sync = std::search(stream_.begin() + static_cast<std::ptrdiff_t>(at), stream_.end(),
                                          kSync.begin(), kSync.end());
            const auto found = static_cast<usize>(sync - stream_.begin());
            if (found + kSectorBytes > stream_.size()) {
                at = std::max(at, std::min(found, stream_.size() - kSync.size()));
                break;
            }
            std::array<u8, kSectorBytes> sector{};
            std::copy_n(sync, kSectorBytes, sector.begin());
            fs::scramble_cd_sector(sector);
            const auto is_bcd = [](u8 byte) { return (byte & 0x0FU) <= 9 && (byte >> 4U) <= 9; };
            const u32 header = fs::frames_of({sector[12], sector[13], sector[14]});
            const u32 distance = header > address ? header - address : address - header;
            if (!is_bcd(sector[12]) || !is_bcd(sector[13]) || !is_bcd(sector[14]) || distance > kMaxHeaderOffset) {
                at = found + 1;  // Not a sector, or a sector with a wrong header.
                continue;
            }
            tracks_[last_track_].mode = sector[15] == 2 ? 2 : 1;
            const auto bad = stream_bad_.begin() + static_cast<std::ptrdiff_t>(found);
            put(header, sector, std::find(bad, bad + kSectorBytes, u8{1}) != bad + kSectorBytes);
            at = found + kSectorBytes;
        }
        stream_.erase(stream_.begin(), stream_.begin() + static_cast<std::ptrdiff_t>(at));
        stream_bad_.erase(stream_bad_.begin(), stream_bad_.begin() + static_cast<std::ptrdiff_t>(at));
    }

    std::ofstream& bin_;
    std::map<int, Track> tracks_;
    std::vector<State> states_;  // One for each sector of the image.
    std::optional<u32> base_;    // The disc time of the first sector of the image.
    std::optional<u32> next_;    // The disc time of the next section.
    std::vector<u8> stream_;     // The bytes of a data track that are not in a complete sector.
    std::vector<u8> stream_bad_;
    u8 control_{0};
    bool in_programme_{false};
    u8 last_index_{0};
    u8 last_track_{0};
};

}  // namespace

/// Reads the track one time and writes each section at the place of its disc time, then writes the CUE sheet.
Result<DigitalImageReport> DigitalImageExport::execute(const JobControl& control) {
    const u64 frames = capture_.info().frames;
    if (options_.range.first >= frames || options_.range.count == 0) {
        return fail(ErrorCode::invalid_argument, "The range has no frames of the capture");
    }
    DigitalTrackReader reader;
    if (auto done = reader.open(capture_); !done) {
        return done.error();
    }
    std::filesystem::path bin_file = cue_;
    bin_file.replace_extension(".bin");
    auto bin_part = outputs().add(bin_file, options_.overwrite);
    if (!bin_part) {
        return bin_part.error();
    }
    auto cue_part = outputs().add(cue_, options_.overwrite);
    if (!cue_part) {
        return cue_part.error();
    }
    std::ofstream bin(bin_part.value(), std::ios::binary | std::ios::trunc);
    if (!bin) {
        return fail(ErrorCode::io, "Cannot make the BIN file");
    }
    ImageBuilder builder(bin);
    DigitalDecoder decoder({}, [&builder](const DigitalSection& section) { builder.add(section); });
    const u64 first = options_.range.first;
    const u64 count = std::min(options_.range.count, frames - first);
    // The sectors of the last frames are still in the delay memory at the end, so the decoder gets some frames more.
    const u64 last = std::min(frames, first + count + 5);
    for (u64 frame = first; frame < last; ++frame) {
        if (auto go = control.check(); !go) {
            return go.error();
        }
        auto values = reader.read(capture_, frame);
        if (!values) {
            return values.error();
        }
        decoder.feed(values.value());
        if (builder.failed()) {
            return fail(ErrorCode::io, "Cannot write the BIN file");
        }
        control.report(frame - first + 1, last - first);
    }
    DigitalImageReport report;
    const fs::DiscLayout layout = builder.finish(report);
    report.statistics = decoder.statistics();
    bin.close();
    if (!bin) {
        return fail(ErrorCode::io, "Cannot write the BIN file");
    }
    if (!layout.valid()) {
        return fail(ErrorCode::not_found, "The digital track has no sectors with a place on the disc");
    }
    const std::string sheet = fs::format_bin_cue(layout, path_to_utf8(bin_file.filename()));
    if (auto done = write_file_atomic(cue_part.value(), sheet); !done) {
        return done.error();
    }
    return report;
}

}  // namespace dc::analog
