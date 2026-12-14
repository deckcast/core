// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "byte_source.hpp"

#include <deckcast/base/path.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/disc_image.hpp>
#include <deckcast/fs/packed_image.hpp>

#include <algorithm>
#include <array>
#include <cstring>

namespace dc::fs {

namespace detail {

/// Reads the bytes of the blocks; the part after the end of the image is zeros.
Result<void> ByteSource::read(u64 first, u32 count, std::span<u8> out) {
    const u64 bytes = u64{count} * block_;
    if (first + count > block_count() || out.size() < bytes) {
        return fail(ErrorCode::invalid_argument, "The read is past the end of the image");
    }
    return read_image(first * block_, out.first(static_cast<usize>(bytes)));
}

/// Cuts the read at the end of the image.
Result<void> ByteSource::read_image(u64 offset, std::span<u8> out) {
    const u64 have = offset >= size_ ? 0 : std::min<u64>(out.size(), size_ - offset);
    std::fill(out.begin() + static_cast<std::ptrdiff_t>(have), out.end(), u8{0});
    if (have == 0) {
        return {};
    }
    return read_at(offset, out.first(static_cast<usize>(have)));
}

/// The sync pattern is 00h, ten FFh bytes and 00h.
Result<void> ByteSource::pick_block_size() {
    if (size_ >= kRawSectorBytes && size_ % kRawSectorBytes == 0) {
        std::array<u8, 16> head{};
        if (auto r = read_at(0, head); !r.ok()) {
            return r;
        }
        static constexpr std::array<u8, 12> kSync{0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0};
        if (std::memcmp(head.data(), kSync.data(), kSync.size()) == 0 && (head[15] == 1 || head[15] == 2)) {
            block_ = kRawSectorBytes;
            return {};
        }
    }
    block_ = size_ % kUserSectorBytes == 0 ? kUserSectorBytes : 512;
    return {};
}

}  // namespace detail

/// A 2352-byte source is a raw track of the mode of its first sector; another source is read as 2048-byte sectors.
Result<std::unique_ptr<DiscImage>> disc_image_of_source(std::shared_ptr<BlockSource> source,
                                                        const std::filesystem::path& file) {
    const u64 bytes = source->block_count() * source->block_size();
    const bool raw = source->block_size() == kRawSectorBytes;
    const u32 stored = raw ? kRawSectorBytes : kUserSectorBytes;
    const u64 sectors = (bytes + stored - 1) / stored;
    if (sectors == 0 || sectors > 0x7FFFFFFF) {
        return fail(ErrorCode::parse, path_to_utf8(file) + " is empty or too large for a disc");
    }
    TrackMode mode = TrackMode::mode1;
    if (raw) {
        std::array<u8, kRawSectorBytes> first{};
        if (auto r = source->read(0, 1, first); !r.ok()) {
            return r.error();
        }
        mode = first[15] == 2 ? TrackMode::mode2 : TrackMode::mode1;
    }
    DiscLayout layout;
    const auto end = static_cast<s32>(sectors);
    layout.sessions.push_back({1, end, 0});
    ImageTrack t;
    t.mode = mode;
    t.control = kControlData;
    t.end = end;
    layout.tracks.push_back(t);
    ImageExtent e;
    e.count = static_cast<u32>(sectors);
    e.sector_bytes = stored;
    e.stride = stored;
    e.mode = mode;
    ImageReader reader = [source, bytes](u64 offset, std::span<u8> out) -> Result<void> {
        std::fill(out.begin(), out.end(), u8{0});
        if (offset >= bytes) {
            return {};
        }
        const u64 n = std::min<u64>(out.size(), bytes - offset);
        return source->read_bytes(offset, out.first(static_cast<usize>(n)));
    };
    return std::make_unique<DiscImage>(std::move(layout), std::vector<std::filesystem::path>{file},
                                       std::vector<ImageReader>{std::move(reader)}, std::vector<ImageExtent>{e});
}

}  // namespace dc::fs
