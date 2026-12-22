// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "area_lists.hpp"

#include "sector_bytes.hpp"
#include "text_rules.hpp"

#include <deckcast/sacd/image.hpp>

#include <algorithm>
#include <string>

namespace dc::sacd {
namespace {

/// The first byte of the text items in the track text.
constexpr usize kTrackTextStart = 4096;
/// The most sectors of the track text.
constexpr usize kMaxTrackTextListSectors = 32;
/// The first byte of the times in the index list.
constexpr usize kIndexStart = 524;
/// The most sectors of the index list.
constexpr usize kMaxIndexListSectors = 10;
/// The first byte of the entries in the access list, and the bytes of an entry.
constexpr usize kAccessStart = 16;
constexpr usize kAccessEntry = 5;
/// The most entries of the access list.
constexpr usize kMaxAccessEntries = 6550;
/// The frames of a step of the access list are a multiple of this number.
constexpr usize kAccessStepUnit = 10;
/// The frames of an average of the byte rate.
constexpr usize kRateFrames = 15;

/// Gives the code of a text item type: 1 to 7, with bit 7 for the phonetic form.
u8 item_code(const TextItem& item) noexcept {
    const auto code = static_cast<u8>(static_cast<u8>(item.type) + 1U);
    return item.phonetic ? static_cast<u8>(code | 0x80U) : code;
}

/// Gives the text items that have text, in the order of their codes.
std::vector<const TextItem*> sorted_items(const std::vector<TextItem>& items) {
    std::vector<const TextItem*> out;
    for (const auto& item : items) {
        if (!item.text.empty()) {
            out.push_back(&item);
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const TextItem* a, const TextItem* b) {
        /// Compares the codes of two items.
        return item_code(*a) < item_code(*b);
    });
    return out;
}

/// Makes the list a number of whole sectors, or fails when it is larger than its limit.
Result<std::vector<u8>> whole_sectors(std::vector<u8> list, usize limit, const char* what) {
    const usize sectors = sectors_for(list.size());
    if (sectors > limit) {
        return fail(ErrorCode::invalid_argument, std::string(what) + " needs " + std::to_string(sectors) +
                                                     " sectors; the limit is " + std::to_string(limit) + ".");
    }
    list.resize(sectors * kSectorBytes);
    return list;
}

}  // namespace

/// Puts the block of each track after the table of positions: the item count, 3 zero bytes and the items.
Result<std::vector<u8>> build_track_text(std::span<const TextChannel> channels, const Area& area) {
    std::vector<u8> out(kTrackTextStart, 0);
    put_signature(out.data(), "SACDTTxt");
    const usize tracks = area.tracks.size();
    for (usize c = 0; c < channels.size(); ++c) {
        for (usize t = 0; t < tracks; ++t) {
            const Texts& texts = area.tracks[t].texts;
            if (c >= texts.size()) {
                continue;
            }
            const auto items = sorted_items(texts[c]);
            if (items.empty()) {
                continue;
            }
            // A position after 32 sectors does not fit in 16 bits, but then the size check fails too.
            put16(out.data() + 8 + 2 * (c * tracks + t), static_cast<u32>(out.size()));
            out.insert(out.end(), {static_cast<u8>(items.size()), 0, 0, 0});
            for (const TextItem* item : items) {
                auto bytes = encode_sacd_text(item->text, channels[c].charset);
                if (!bytes) {
                    return fail(bytes.error().code,
                                "The text of track " + std::to_string(t + 1) + ": " + bytes.error().message);
                }
                const std::string& text = bytes.value();
                const usize end = out.size() + track_item_bytes(text.size(), channels[c].charset);
                out.push_back(item_code(*item));
                out.push_back(0x20);
                out.insert(out.end(), text.begin(), text.end());
                out.resize(end, 0);
            }
        }
    }
    if (out.size() == kTrackTextStart) {
        return std::vector<u8>{};
    }
    return whole_sectors(std::move(out), kMaxTrackTextListSectors, "The track text of an area");
}

/// Puts the count and the times of each track with index points after the table of positions.
Result<std::vector<u8>> build_index_list(const Area& area) {
    std::vector<u8> out(kIndexStart, 0);
    put_signature(out.data(), "SACD_Ind");
    for (usize t = 0; t < area.tracks.size(); ++t) {
        const auto& indexes = area.tracks[t].indexes;
        if (indexes.empty()) {
            continue;
        }
        const usize at = out.size();
        put16(out.data() + 8 + 2 * t, static_cast<u32>(at));
        out.resize(at + 1 + 3 * indexes.size());
        out[at] = static_cast<u8>(indexes.size());
        for (usize i = 0; i < indexes.size(); ++i) {
            put_time(out.data() + at + 1 + 3 * i, indexes[i]);
        }
    }
    if (out.size() == kIndexStart) {
        return std::vector<u8>{};
    }
    return whole_sectors(std::move(out), kMaxIndexListSectors, "The index list of an area");
}

/// Uses the smallest step that gives at most 6550 entries. The longest area needs a step of 180 frames.
std::vector<u8> build_access_list(std::span<const u32> frame_starts, u32 last_sector) {
    std::vector<u8> out(usize{kAccessListSectors} * kSectorBytes, 0);
    put_signature(out.data(), "SACD_ACC");
    const usize total = frame_starts.size();
    if (total == 0) {
        return out;
    }
    usize step = kAccessStepUnit;
    while ((total - 1) / step + 1 > kMaxAccessEntries) {
        step += kAccessStepUnit;
    }
    const usize entries = (total - 1) / step + 1;
    put16(out.data() + 8, static_cast<u32>(entries));
    out[10] = static_cast<u8>(step);
    for (usize n = 0; n < entries; ++n) {
        const usize first = n * step;
        const bool last = n + 1 == entries;
        const usize frames = last ? total - first : step;
        const u32 start = frame_starts[first];
        // The last step has no entry after it, so its estimate goes to the end of the area.
        const u64 span = (last ? last_sector : frame_starts[first + step]) - start;
        u64 margin = 0;
        for (usize f = 0; f < frames; ++f) {
            const u64 estimate = start + f * span / frames;
            const u64 real = frame_starts[first + f];
            margin = std::max(margin, estimate > real ? estimate - real : 0);
        }
        u8* entry = out.data() + kAccessStart + kAccessEntry * n;
        put16(entry, static_cast<u32>(margin));
        put24(entry + 2, start);
    }
    return out;
}

/// Compares the start of each frame with the start of the frame 15 frames after it.
u32 dst_byte_rate(std::span<const u32> frame_starts) noexcept {
    u32 sectors = 0;
    for (usize n = 0; n + kRateFrames < frame_starts.size(); ++n) {
        sectors = std::max(sectors, frame_starts[n + kRateFrames] - frame_starts[n]);
    }
    return static_cast<u32>(sectors * kSectorBytes * (kFramesPerSecond / kRateFrames));
}

}  // namespace dc::sacd
