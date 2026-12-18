// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Small helpers that the partition table readers share: reads at a byte offset, fixed text fields, and the cut of a
/// partition at the end of the source.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/partition.hpp>

#include <algorithm>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace dc::fs::detail {

/// Gives the bytes of all blocks of the source.
[[nodiscard]] inline u64 block_bytes(const BlockSource& source) noexcept {
    return source.block_count() * source.block_size();
}

/// Reads bytes at an offset. A range past the end of the source gives invalid_argument.
[[nodiscard]] inline Result<std::vector<u8>> read_at(BlockSource& source, u64 offset, usize size) {
    if (offset > block_bytes(source) || size > block_bytes(source) - offset) {
        return fail(ErrorCode::invalid_argument, "The range is past the end of the source");
    }
    std::vector<u8> out(size);
    auto r = source.read_bytes(offset, out);
    if (!r.ok()) {
        return r.error();
    }
    return out;
}

/// Gives bytes at an offset from the first bytes of the source that the caller read before (head), or reads them
/// when head does not hold them. The table readers share one read of the start of the disk in this way.
[[nodiscard]] inline Result<std::vector<u8>> read_cached(BlockSource& source, std::span<const u8> head, u64 offset,
                                                         usize size) {
    if (offset <= head.size() && size <= head.size() - offset) {
        const auto part = head.subspan(static_cast<usize>(offset), size);
        return std::vector<u8>(part.begin(), part.end());
    }
    return read_at(source, offset, size);
}

/// Gives the text of a fixed field of 8-bit characters, up to the first zero, without the spaces at the end. Bytes
/// that are not printable ASCII become '?'.
[[nodiscard]] inline std::string fixed_text(const u8* p, usize size) {
    std::string out;
    for (usize i = 0; i < size && p[i] != 0; ++i) {
        out.push_back(p[i] >= 0x20 && p[i] < 0x7F ? static_cast<char>(p[i]) : '?');
    }
    while (!out.empty() && out.back() == ' ') {
        out.pop_back();
    }
    return out;
}

/// Writes text into a fixed field: the bytes of the text, then the fill byte up to the size. Longer text is cut.
inline void put_fixed_text(u8* p, usize size, std::string_view text, u8 fill = 0) {
    for (usize i = 0; i < size; ++i) {
        p[i] = i < text.size() ? static_cast<u8>(text[i]) : fill;
    }
}

/// Adds a partition when it starts inside the source, and cuts it at the end of the source.
inline void add_partition(PartitionTable& table, Partition p, u64 total) {
    if (p.bytes == 0 || p.offset >= total) {
        return;
    }
    p.bytes = std::min(p.bytes, total - p.offset);
    table.partitions.push_back(std::move(p));
}

}  // namespace dc::fs::detail
