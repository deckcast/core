// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/cd/crc.hpp>

#include <deckcast/base/types.hpp>

namespace dc::cd {

/// Adds each run of samples that are not zero with one update, so that the CRC can use its eight-byte steps.
void Crc32SkipZero::update(std::span<const u8> data) noexcept {
    const usize end = data.size() & ~usize{1};
    usize start = 0;
    for (usize i = 0; i < end; i += 2) {
        if (data[i] == 0 && data[i + 1] == 0) {
            if (i > start) {
                crc_.update(data.subspan(start, i - start));
            }
            start = i + 2;
        }
    }
    if (end > start) {
        crc_.update(data.subspan(start, end - start));
    }
}

}  // namespace dc::cd
