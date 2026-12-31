// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Makes Akai S900 and S1000 floppy images for the tests, in the layout that fs/akai.hpp describes.

#include <deckcast/base/types.hpp>

#include <string>
#include <vector>

namespace dc::fs::test {

/// One file to put on a test Akai disk.
struct AkaiTestFile {
    std::string name;      ///< The name: ASCII for S900, the characters of the Akai code for S1000.
    char type{'S'};        ///< The file type.
    std::vector<u8> data;  ///< The bytes of the file.
};

/// Writes a 16-bit value, least significant byte first.
inline void akai_put16(std::vector<u8>& b, usize at, u32 v) {
    b[at] = static_cast<u8>(v);
    b[at + 1] = static_cast<u8>(v >> 8U);
}

/// Gives the Akai code of a character: digits 0 to 9, space 10, A to Z 11 to 36. Other characters give a space.
inline u8 akai_code(char c) {
    if (c >= '0' && c <= '9') {
        return static_cast<u8>(c - '0');
    }
    if (c >= 'A' && c <= 'Z') {
        return static_cast<u8>(11 + c - 'A');
    }
    if (c >= 'a' && c <= 'z') {
        return static_cast<u8>(11 + c - 'a');
    }
    return 10;
}

/// The layout of a test Akai disk.
enum class AkaiTestLayout {
    s900,   ///< 4 system blocks, ASCII names, directory at 0.
    s1000,  ///< 4 system blocks (5 on a high density disk), Akai code names, directory at 0.
    s3000,  ///< 17 system blocks, Akai code names, directory at 1400h.
};

/// Makes a disk of 800 blocks (or 1600 when high) with the files in a layout. The files take blocks after the system
/// blocks, in reverse order of the blocks, so that each chain jumps back through the FAT.
inline std::vector<u8> make_akai_disk(AkaiTestLayout layout, const std::vector<AkaiTestFile>& files,
                                      bool high = false) {
    constexpr usize kBlock = 1024;
    const bool s1000 = layout != AkaiTestLayout::s900;
    const usize blocks = high ? 1600 : 800;
    std::vector<u8> img(blocks * kBlock, 0);
    const u32 end_mark = s1000 ? 0xC000 : 0x8000;
    const u32 system = layout == AkaiTestLayout::s900 ? 4 : (layout == AkaiTestLayout::s3000 ? 17 : (high ? 5 : 4));
    const usize dir_at = layout == AkaiTestLayout::s3000 ? 0x1400 : 0;
    if (s1000) {
        for (u32 b = 0; b < system; ++b) {
            akai_put16(img, 0x600 + b * 2, 0x4000);
        }
    }
    u32 next_free = system;
    for (usize i = 0; i < files.size(); ++i) {
        const auto& f = files[i];
        const usize at = dir_at + i * 24;
        for (usize k = 0; k < 12; ++k) {
            const char c = k < f.name.size() ? f.name[k] : ' ';
            if (s1000) {
                img[at + k] = akai_code(c);
            } else if (k < 10) {
                img[at + k] = static_cast<u8>(c);
            }
        }
        if (s1000) {
            for (usize k = 12; k < 16; ++k) {
                img[at + k] = ' ';
            }
        }
        img[at + 16] = static_cast<u8>(f.type);
        const u32 size = static_cast<u32>(f.data.size());
        img[at + 17] = static_cast<u8>(size);
        img[at + 18] = static_cast<u8>(size >> 8U);
        img[at + 19] = static_cast<u8>(size >> 16U);
        const u32 count = static_cast<u32>((f.data.size() + kBlock - 1) / kBlock);
        std::vector<u32> chain;
        for (u32 k = 0; k < count; ++k) {
            chain.push_back(next_free + count - 1 - k);
        }
        next_free += count;
        akai_put16(img, at + 20, chain.empty() ? 0 : chain[0]);
        for (u32 k = 0; k < count; ++k) {
            akai_put16(img, 0x600 + chain[k] * 2, k + 1 < count ? chain[k + 1] : end_mark);
            for (usize j = 0; j < kBlock && k * kBlock + j < f.data.size(); ++j) {
                img[chain[k] * kBlock + j] = f.data[k * kBlock + j];
            }
        }
    }
    return img;
}

/// Makes an S900 disk (s1000 false) or an S1000 disk (s1000 true).
inline std::vector<u8> make_akai_disk(bool s1000, const std::vector<AkaiTestFile>& files, bool high = false) {
    return make_akai_disk(s1000 ? AkaiTestLayout::s1000 : AkaiTestLayout::s900, files, high);
}

}  // namespace dc::fs::test
