// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/fs/extent_read.hpp"

#include <algorithm>

namespace dc::fs {

/// Walks the extents, skips the bytes before the offset, and copies from each extent (or zeros for a hole) until the
/// request is full.
Result<usize> read_byte_extents(BlockSource& source, const Entry& file, u64 offset, std::span<u8> out) {
    if (file.folder) {
        return fail(ErrorCode::invalid_argument, "The entry is a folder");
    }
    if (offset >= file.size) {
        return usize{0};
    }
    const u64 want = std::min<u64>(out.size(), file.size - offset);
    u64 done = 0;
    u64 pos = 0;
    for (const auto& e : file.extents) {
        if (done == want) {
            break;
        }
        if (offset + done < pos + e.length) {
            const u64 inside = offset + done - pos;
            const u64 n = std::min(e.length - inside, want - done);
            const auto part = out.subspan(static_cast<usize>(done), static_cast<usize>(n));
            if (e.block == kHoleExtent) {
                std::fill(part.begin(), part.end(), u8{0});
            } else if (auto r = source.read_bytes(e.block + inside, part); !r.ok()) {
                return r.error();
            }
            done += n;
        }
        pos += e.length;
    }
    return static_cast<usize>(done);
}

}  // namespace dc::fs
