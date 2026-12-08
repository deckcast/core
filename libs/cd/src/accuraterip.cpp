// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/cd/accuraterip.hpp>
#include <deckcast/cd/mmc.hpp>

#include <cstdio>

namespace dc::cd {

namespace {

/// The samples at the start of the first track and at the end of the last track that AccurateRip
/// does not count: 5 sectors.
constexpr std::uint64_t skipped_samples = 5 * samples_per_sector;

/// Gives the sum of the decimal digits of a number.
std::uint32_t digit_sum(std::uint32_t n) noexcept {
    std::uint32_t sum = 0;
    while (n > 0) {
        sum += n % 10;
        n /= 10;
    }
    return sum;
}

/// Reads a little-endian 32-bit value.
std::uint32_t le32(std::span<const std::uint8_t> data, std::size_t offset) noexcept {
    return std::uint32_t{data[offset]} | (std::uint32_t{data[offset + 1]} << 8U) |
           (std::uint32_t{data[offset + 2]} << 16U) | (std::uint32_t{data[offset + 3]} << 24U);
}

}  // namespace

/// Calculates the freedb disc ID of a TOC.
std::uint32_t freedb_disc_id(const Toc& toc) noexcept {
    if (toc.tracks.empty()) {
        return 0;
    }
    std::uint32_t n = 0;
    for (const auto& track : toc.tracks) {
        n += digit_sum(static_cast<std::uint32_t>((track.lba + 150) / sectors_per_second));
    }
    const auto first = static_cast<std::uint32_t>((toc.tracks.front().lba + 150) / sectors_per_second);
    const auto end = static_cast<std::uint32_t>((toc.leadout + 150) / sectors_per_second);
    const std::uint32_t t = end - first;
    return ((n % 0xFFU) << 24U) | (t << 8U) | static_cast<std::uint32_t>(toc.tracks.size());
}

/// Gives the database file name.
std::string AccurateRipId::file_name() const {
    char name[64];
    std::snprintf(name, sizeof name, "dBAR-%03d-%08x-%08x-%08x.bin", track_count, static_cast<unsigned>(id1),
                  static_cast<unsigned>(id2), static_cast<unsigned>(freedb));
    return name;
}

/// Gives the URL of the database file.
std::string AccurateRipId::url() const {
    char folders[16];
    std::snprintf(folders, sizeof folders, "%x/%x/%x/", static_cast<unsigned>(id1 & 0xFU),
                  static_cast<unsigned>((id1 >> 4U) & 0xFU), static_cast<unsigned>((id1 >> 8U) & 0xFU));
    return std::string("http://www.accuraterip.com/accuraterip/") + folders + file_name();
}

/// Calculates the AccurateRip identity of a TOC.
Result<AccurateRipId> accuraterip_disc_id(const Toc& toc) {
    if (!toc.valid()) {
        return fail(ErrorCode::invalid_argument, "The TOC is not valid");
    }
    const auto audio = toc.audio_tracks();
    if (audio.empty()) {
        return fail(ErrorCode::invalid_argument, "The disc has no audio tracks");
    }
    AccurateRipId id;
    id.track_count = static_cast<int>(audio.size());
    std::uint32_t number = 1;
    for (const std::size_t index : audio) {
        const auto offset = static_cast<std::uint32_t>(toc.tracks[index].lba);
        id.id1 += offset;
        id.id2 += (offset == 0 ? 1U : offset) * number;
        ++number;
    }
    const auto leadout = static_cast<std::uint32_t>(toc.audio_leadout());
    id.id1 += leadout;
    id.id2 += leadout * number;
    id.freedb = freedb_disc_id(toc);
    return id;
}

/// Starts a checksum for a track.
AccurateRipChecksum::AccurateRipChecksum(std::uint64_t track_samples, bool first, bool last) noexcept
    : from_(first ? skipped_samples : 1),
      to_(last && track_samples >= skipped_samples ? track_samples - skipped_samples : track_samples) {}

/// Adds one sample.
void AccurateRipChecksum::add(std::uint32_t sample) noexcept {
    ++position_;  // The multiplier is the position of the sample in the track, from 1.
    if (position_ >= from_ && position_ <= to_) {
        const std::uint64_t product = std::uint64_t{sample} * position_;
        low_ += static_cast<std::uint32_t>(product);
        high_ += static_cast<std::uint32_t>(product >> 32U);
    }
}

/// Adds audio bytes.
void AccurateRipChecksum::update(std::span<const std::uint8_t> audio) noexcept {
    std::size_t i = 0;
    while (partial_size_ > 0 && partial_size_ < 4 && i < audio.size()) {
        partial_[partial_size_++] = audio[i++];
        if (partial_size_ == 4) {
            add(le32(partial_, 0));
            partial_size_ = 0;
        }
    }
    for (; i + 4 <= audio.size(); i += 4) {
        add(le32(audio, i));
    }
    for (; i < audio.size(); ++i) {
        partial_[partial_size_++] = audio[i];
    }
}

/// Reads an AccurateRip database file.
Result<std::vector<AccurateRipEntry>> parse_accuraterip(std::span<const std::uint8_t> data) {
    std::vector<AccurateRipEntry> entries;
    std::size_t pos = 0;
    while (pos < data.size()) {
        if (data.size() - pos < 13) {
            return fail(ErrorCode::parse, "The AccurateRip file ends inside an entry header");
        }
        AccurateRipEntry entry;
        entry.id.track_count = data[pos];
        entry.id.id1 = le32(data, pos + 1);
        entry.id.id2 = le32(data, pos + 5);
        entry.id.freedb = le32(data, pos + 9);
        pos += 13;
        const auto count = static_cast<std::size_t>(entry.id.track_count);
        if (data.size() - pos < count * 9) {
            return fail(ErrorCode::parse, "The AccurateRip file ends inside an entry");
        }
        for (std::size_t t = 0; t < count; ++t) {
            AccurateRipTrack track;
            track.confidence = data[pos];
            track.checksum = le32(data, pos + 1);
            track.frame450 = le32(data, pos + 5);
            entry.tracks.push_back(track);
            pos += 9;
        }
        entries.push_back(std::move(entry));
    }
    return entries;
}

/// Compares the checksums of a track with the entries of a database file.
AccurateRipMatch match_accuraterip(const std::vector<AccurateRipEntry>& entries, const AccurateRipId& id,
                                   std::size_t track, std::uint32_t v1, std::uint32_t v2) noexcept {
    AccurateRipMatch match;
    for (const auto& entry : entries) {
        if (entry.id.id1 != id.id1 || entry.id.id2 != id.id2 || entry.id.freedb != id.freedb ||
            track >= entry.tracks.size()) {
            continue;
        }
        const auto& t = entry.tracks[track];
        match.total += t.confidence;
        if (t.checksum == v1) {
            match.confidence_v1 += t.confidence;
        }
        if (t.checksum == v2) {
            match.confidence_v2 += t.confidence;
        }
    }
    return match;
}

}  // namespace dc::cd
