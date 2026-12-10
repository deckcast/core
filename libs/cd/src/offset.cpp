// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/cd/offset.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <map>

namespace dc::cd {

namespace {

/// The samples of one sector.
constexpr std::int64_t kSectorSamples = 588;

/// The bytes of one record of the drive offset list.
constexpr std::size_t kRecordBytes = 69;

/// The bytes of the drive name in a record.
constexpr std::size_t kNameBytes = 33;

/// The address of the drive offset list.
constexpr const char* kDriveOffsetsUrl = "https://www.accuraterip.com/accuraterip/DriveOffsets.bin";

/// Reads sample i of the bytes as one 32-bit value (left in the low half).
std::uint32_t sample_at(std::span<const std::uint8_t> bytes, std::int64_t i) noexcept {
    const auto at = static_cast<std::size_t>(i * 4);
    return std::uint32_t{bytes[at]} | (std::uint32_t{bytes[at + 1]} << 8U) | (std::uint32_t{bytes[at + 2]} << 16U) |
           (std::uint32_t{bytes[at + 3]} << 24U);
}

/// Sorts the votes: the most tracks, then the most confidence, then the smallest offset.
void sort_votes(std::vector<OffsetVote>& votes) {
    std::sort(votes.begin(), votes.end(), [](const OffsetVote& a, const OffsetVote& b) {
        if (a.tracks != b.tracks) {
            return a.tracks > b.tracks;
        }
        if (a.confidence != b.confidence) {
            return a.confidence > b.confidence;
        }
        return std::abs(a.offset) < std::abs(b.offset);
    });
}

/// Gives the text in lower case.
std::string lower(std::string_view text) {
    std::string out(text);
    for (auto& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

}  // namespace

/// Adds (i + 1) times sample i.
std::uint32_t frame_checksum(std::span<const std::uint8_t> frame) noexcept {
    std::uint32_t sum = 0;
    const std::int64_t n = std::min<std::int64_t>(kSectorSamples, static_cast<std::int64_t>(frame.size() / 4));
    for (std::int64_t i = 0; i < n; ++i) {
        sum += static_cast<std::uint32_t>(i + 1) * sample_at(frame, i);
    }
    return sum;
}

/// Rounds the range up to whole sectors.
std::int32_t offset_margin_sectors(std::int32_t range) noexcept {
    range = std::clamp(range, 1, offset_search_range_max);
    return (range + static_cast<std::int32_t>(kSectorSamples) - 1) / static_cast<std::int32_t>(kSectorSamples);
}

/// Slides the frame by one sample at a time: when the frame moves, each sample loses 1 from its
/// multiplier, the first sample goes out and the new sample comes in with the multiplier 588.
std::vector<OffsetVote> find_read_offsets(const std::vector<AccurateRipEntry>& entries, const AccurateRipId& id,
                                          const std::vector<std::vector<std::uint8_t>>& raw, std::int32_t range) {
    range = std::clamp(range, 1, offset_search_range_max);
    const std::int64_t margin = std::int64_t{offset_margin_sectors(range)} * kSectorSamples;
    const auto expected_bytes = static_cast<std::size_t>((2 * margin + kSectorSamples) * 4);
    std::map<std::int32_t, OffsetVote> by_offset;
    for (std::size_t track = 0; track < raw.size(); ++track) {
        const auto& bytes = raw[track];
        if (bytes.size() < expected_bytes) {
            continue;
        }
        std::map<std::uint32_t, int> wanted;  // Frame 450 checksum to confidence.
        for (const auto& e : entries) {
            if (e.id.id1 != id.id1 || e.id.id2 != id.id2 || e.id.freedb != id.freedb || track >= e.tracks.size()) {
                continue;
            }
            const auto& t = e.tracks[track];
            if (t.frame450 != 0) {
                wanted[t.frame450] += t.confidence;
            }
        }
        if (wanted.empty()) {
            continue;
        }
        const std::span<const std::uint8_t> span(bytes);
        // Sample index in the buffer of the frame at shift s: margin + s.
        std::int64_t first = margin - range;
        std::uint32_t weighted = frame_checksum(span.subspan(static_cast<std::size_t>(first * 4)));
        std::uint32_t sum = 0;
        for (std::int64_t i = 0; i < kSectorSamples; ++i) {
            sum += sample_at(span, first + i);
        }
        for (std::int32_t s = -range; s <= range; ++s) {
            if (const auto it = wanted.find(weighted); it != wanted.end()) {
                auto& v = by_offset[s];
                v.offset = s;
                ++v.tracks;
                v.confidence += it->second;
            }
            if (s == range) {
                break;
            }
            const std::uint32_t out = sample_at(span, first);
            const std::uint32_t in = sample_at(span, first + kSectorSamples);
            weighted = weighted - sum + static_cast<std::uint32_t>(kSectorSamples) * in;
            sum = sum - out + in;
            ++first;
        }
    }
    std::vector<OffsetVote> votes;
    for (const auto& [offset, v] : by_offset) {
        votes.push_back(v);
    }
    sort_votes(votes);
    return votes;
}

/// Reads 2m + 1 sectors around sector 450 of each track that ends after them.
Result<std::vector<OffsetVote>> detect_read_offset(SectorReader& reader, const Toc& toc,
                                                   const std::vector<AccurateRipEntry>& entries, std::int32_t range) {
    if (range < 1 || range > offset_search_range_max) {
        return fail(ErrorCode::invalid_argument, "The offset search range must be 1 to 5880 samples");
    }
    const auto id = accuraterip_disc_id(toc);
    if (!id) {
        return id.error();
    }
    const auto audio = toc.audio_tracks();
    const std::int32_t m = offset_margin_sectors(range);
    const auto count = static_cast<std::uint32_t>(2 * m + 1);
    std::vector<std::vector<std::uint8_t>> raw(audio.size());
    for (std::size_t k = 0; k < audio.size(); ++k) {
        const std::int32_t start = toc.tracks[audio[k]].lba;
        const std::int32_t end = k + 1 < audio.size() ? toc.tracks[audio[k + 1]].lba : toc.audio_leadout();
        const std::int32_t first = start + 450 - m;
        if (first + static_cast<std::int32_t>(count) > end) {
            continue;  // The track is too short for frame 450 and the margin.
        }
        raw[k].assign(std::size_t{count} * sector_bytes, 0);
        if (auto r = reader.read(first, count, raw[k], {}); !r) {
            return r.error();
        }
    }
    return find_read_offsets(entries, id.value(), raw, range);
}

/// Adds the tracks and the confidence of equal offsets.
std::vector<OffsetVote> merge_offset_votes(std::vector<OffsetVote> votes, const std::vector<OffsetVote>& more) {
    for (const auto& v : more) {
        const auto it =
            std::find_if(votes.begin(), votes.end(), [&](const OffsetVote& x) { return x.offset == v.offset; });
        if (it == votes.end()) {
            votes.push_back(v);
        } else {
            it->tracks += v.tracks;
            it->confidence += v.confidence;
        }
    }
    sort_votes(votes);
    return votes;
}

/// Adds the votes, and counts one disc for each offset that the disc matches.
void OffsetFinder::add_disc(const std::vector<OffsetVote>& votes) {
    votes_ = merge_offset_votes(std::move(votes_), votes);
    for (const auto& v : votes) {
        const auto it = std::find_if(discs_.begin(), discs_.end(), [&](const auto& d) { return d.first == v.offset; });
        if (it == discs_.end()) {
            discs_.emplace_back(v.offset, 1);
        } else {
            ++it->second;
        }
    }
}

/// The best vote must have enough discs and tracks, and more tracks than the second vote.
OffsetDecision OffsetFinder::decision() const {
    OffsetDecision out;
    if (votes_.empty()) {
        return out;
    }
    const auto& best = votes_.front();
    out.offset = best.offset;
    out.tracks = best.tracks;
    for (const auto& [offset, n] : discs_) {
        if (offset == best.offset) {
            out.discs = n;
        }
    }
    const bool clear = votes_.size() == 1 || votes_[1].tracks < best.tracks;
    out.found = clear && out.discs >= min_discs_ && out.tracks >= min_tracks_;
    return out;
}

/// Pads the vendor to 8 characters.
std::string accuraterip_drive_name(const DriveIdentity& identity) {
    std::string vendor = identity.vendor;
    while (!vendor.empty() && (vendor.back() == ' ' || vendor.back() == '\0')) {
        vendor.pop_back();
    }
    if (vendor.size() < 8) {
        vendor.append(8 - vendor.size(), ' ');
    }
    std::string product = identity.product;
    while (!product.empty() && (product.back() == ' ' || product.back() == '\0')) {
        product.pop_back();
    }
    return vendor + " - " + product;
}

/// Gives the list address.
std::string drive_offsets_url() {
    return kDriveOffsetsUrl;
}

/// Reads each 69-byte record.
Result<std::vector<DriveOffset>> parse_drive_offsets(std::span<const std::uint8_t> data) {
    if (data.size() % kRecordBytes != 0) {
        return fail(ErrorCode::parse, "The drive offset list is not a whole number of 69-byte records");
    }
    std::vector<DriveOffset> out;
    for (std::size_t at = 0; at < data.size(); at += kRecordBytes) {
        DriveOffset d;
        d.offset = static_cast<std::int16_t>(data[at] | (data[at + 1] << 8U));
        const auto* name = reinterpret_cast<const char*>(data.data() + at + 2);
        std::size_t len = kNameBytes;
        while (len > 0 && name[len - 1] == '\0') {
            --len;
        }
        d.name.assign(name, std::find(name, name + len, '\0'));
        out.push_back(std::move(d));
    }
    return out;
}

/// Compares the names in lower case.
std::optional<std::int32_t> find_drive_offset(const std::vector<DriveOffset>& list, std::string_view name) {
    const auto want = lower(name);
    for (const auto& d : list) {
        if (lower(d.name) == want) {
            return d.offset;
        }
    }
    return std::nullopt;
}

}  // namespace dc::cd
