// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A small ISO 9660 image writer for the tests: a root folder and subfolders one level deep, files
/// with an ISO name and a Joliet name, hidden files, and files in more than one extent. It is not
/// the builder of dc_fs: it writes only what the tests need.

#include <deckcast/base/types.hpp>

#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace dc::fs::test {

/// A file of the test image.
struct TestFile {
    std::string folder;     ///< The ISO name of the subfolder, or "" for the root.
    std::string iso_name;   ///< The ISO name, for example "README.TXT;1".
    std::u16string joliet;  ///< The Joliet name.
    std::vector<u8> data;   ///< The contents.
    usize extent_size{0};   ///< When not 0, the file is split into extents of this many bytes.
    bool hidden{false};     ///< Sets the hidden flag.
};

/// A subfolder of the root.
struct TestFolder {
    std::string iso_name;   ///< The ISO name, for example "DOCS".
    std::u16string joliet;  ///< The Joliet name.
};

/// Writes a little-endian and big-endian 32-bit pair.
inline void both32(u8* p, u32 v) {
    for (int i = 0; i < 4; ++i) {
        p[i] = static_cast<u8>(v >> (8 * i));
        p[7 - i] = static_cast<u8>(v >> (8 * i));
    }
}

/// Writes a little-endian and big-endian 16-bit pair.
inline void both16(u8* p, u16 v) {
    p[0] = static_cast<u8>(v);
    p[1] = static_cast<u8>(v >> 8);
    p[2] = static_cast<u8>(v >> 8);
    p[3] = static_cast<u8>(v);
}

/// Gives a name as UCS-2 big-endian bytes.
inline std::string ucs2(const std::u16string& s) {
    std::string out;
    for (const char16_t c : s) {
        out.push_back(static_cast<char>(c >> 8));
        out.push_back(static_cast<char>(c & 0xFF));
    }
    return out;
}

/// Writes one directory record at p and gives its length.
inline usize record(u8* p, u32 block, u32 length, u8 flags, const std::string& name) {
    const usize len = 33 + name.size() + ((name.size() % 2 == 0) ? 1 : 0);
    std::memset(p, 0, len);
    p[0] = static_cast<u8>(len);
    both32(&p[2], block);
    both32(&p[10], length);
    const std::array<u8, 7> date{126, 3, 2, 14, 30, 5, 4};  // 2026-03-02 14:30:05, UTC+1.
    std::memcpy(&p[18], date.data(), 7);
    p[25] = flags;
    both16(&p[28], 1);
    p[32] = static_cast<u8>(name.size());
    std::memcpy(&p[33], name.data(), name.size());
    return len;
}

/// Builds the image. The layout: 16 empty blocks, the primary descriptor, the Joliet descriptor,
/// the terminator, then the folders (ISO and Joliet), then the file data. The folders start at
/// block first_folder. A larger number leaves empty blocks after the terminator.
inline std::vector<u8> build_iso(const std::vector<TestFolder>& folders, const std::vector<TestFile>& files,
                                 const std::string& label = "TEST_DISC", u32 first_folder = 19) {
    constexpr usize B = 2048;
    const usize folder_count = 1 + folders.size();
    // ISO folders first, then the Joliet folders. Each folder takes one block.
    auto iso_folder = [&](usize i) { return static_cast<u32>(first_folder + i); };
    auto joliet_folder = [&](usize i) { return static_cast<u32>(first_folder + folder_count + i); };
    u32 next = first_folder + static_cast<u32>(2 * folder_count);
    std::vector<u32> file_block;
    for (const auto& f : files) {
        file_block.push_back(next);
        next += static_cast<u32>((f.data.size() + B - 1) / B + 1);
    }
    std::vector<u8> img(static_cast<usize>(next) * B, 0);

    auto descriptor = [&](usize block, u8 type, bool joliet) {
        u8* d = &img[block * B];
        d[0] = type;
        std::memcpy(&d[1], "CD001", 5);
        d[6] = 1;
        if (type == 255) {
            return;
        }
        std::memset(&d[8], ' ', 32);
        std::memset(&d[40], ' ', 32);
        if (joliet) {
            // Joliet text fields are padded with UCS-2 spaces.
            for (usize i = 40; i < 72; i += 2) {
                d[i] = 0;
                d[i + 1] = ' ';
            }
            const std::string l = ucs2(u"Test disc ÄÖ");
            std::memcpy(&d[40], l.data(), l.size());
            d[88] = '%';
            d[89] = '/';
            d[90] = 'E';
        } else {
            std::memcpy(&d[40], label.data(), label.size());
        }
        both32(&d[80], next);
        both16(&d[120], 1);
        both16(&d[124], 1);
        both16(&d[128], 2048);
        record(&d[156], joliet ? joliet_folder(0) : iso_folder(0), B, 0x02, std::string(1, '\0'));
        std::memset(&d[190], ' ', 128 * 4);
        std::memcpy(&d[446], "DECKCAST TEST", 13);
        if (joliet) {
            // The Joliet identifiers are UCS-2 too, and keep the case.
            for (usize i : {usize{8}, usize{190}}) {
                const usize end = i == 8 ? 40 : 702;
                for (usize k = i; k < end; k += 2) {
                    d[k] = 0;
                    d[k + 1] = ' ';
                }
            }
            const std::string p = ucs2(u"DeckCast test");
            std::memcpy(&d[446], p.data(), p.size());
        }
        std::memcpy(&d[813], "2026030214300500", 16);
        d[829] = 4;
    };
    descriptor(16, 1, false);
    descriptor(17, 2, true);
    descriptor(18, 255, false);

    for (int joliet = 0; joliet < 2; ++joliet) {
        for (usize fi = 0; fi < folder_count; ++fi) {
            const u32 self = joliet ? joliet_folder(fi) : iso_folder(fi);
            const u32 root = joliet ? joliet_folder(0) : iso_folder(0);
            u8* p = &img[self * B];
            usize pos = record(p, self, B, 0x02, std::string(1, '\0'));
            pos += record(p + pos, root, B, 0x02, std::string(1, '\1'));
            const std::string name = fi == 0 ? "" : folders[fi - 1].iso_name;
            if (fi == 0) {
                for (usize s = 0; s < folders.size(); ++s) {
                    const std::string n = joliet ? ucs2(folders[s].joliet) : folders[s].iso_name;
                    pos += record(p + pos, joliet ? joliet_folder(s + 1) : iso_folder(s + 1), B, 0x02, n);
                }
            }
            for (usize k = 0; k < files.size(); ++k) {
                const auto& f = files[k];
                if (f.folder != name) {
                    continue;
                }
                const std::string n = joliet ? ucs2(f.joliet) : f.iso_name;
                const u8 hidden = f.hidden ? 0x01 : 0x00;
                if (f.extent_size == 0) {
                    pos += record(p + pos, file_block[k], static_cast<u32>(f.data.size()), hidden, n);
                    continue;
                }
                // Each extent starts on a block edge, so its size must be a multiple of the block size.
                usize left = f.data.size();
                u32 block = file_block[k];
                while (left > 0) {
                    const usize part = std::min(left, f.extent_size);
                    left -= part;
                    pos += record(p + pos, block, static_cast<u32>(part),
                                  static_cast<u8>(hidden | (left > 0 ? 0x80 : 0x00)), n);
                    block += static_cast<u32>(part / B);
                }
            }
        }
    }
    for (usize k = 0; k < files.size(); ++k) {
        if (!files[k].data.empty()) {
            std::memcpy(&img[file_block[k] * B], files[k].data.data(), files[k].data.size());
        }
    }
    return img;
}

/// Builds a disc with four folder trees over the same file "hello" (5 bytes): ISO 9660 "/README.TXT", Joliet level 3
/// "/A long name of the file.txt", a second Joliet descriptor (level 1) with the short name "/Readme.txt", and an
/// enhanced descriptor (ISO 9660:1999) that uses the folders of ISO 9660. The descriptors are in blocks 16 to 19.
inline std::vector<u8> build_iso_with_four_trees() {
    constexpr usize B = 2048;
    constexpr u32 kShortRoot = 21;
    auto img =
        build_iso({}, {{"", "README.TXT;1", u"A long name of the file.txt", {'h', 'e', 'l', 'l', 'o'}, 0, false}},
                  "TEST_DISC", kShortRoot + 1);
    /// Gives a block of the image.
    const auto block = [&img](usize n) { return &img[n * B]; };
    std::memcpy(block(20), block(18), B);  // The terminator.
    std::memcpy(block(18), block(17), B);  // The second Joliet descriptor.
    block(18)[90] = '@';
    record(&block(18)[156], kShortRoot, B, 0x02, std::string(1, '\0'));
    std::memcpy(block(19), block(16), B);  // The enhanced descriptor.
    block(19)[0] = 2;
    block(19)[6] = 2;
    // The root folder with the short name. The ISO 9660 root is at kShortRoot + 1, the Joliet root and the file follow.
    u8* p = block(kShortRoot);
    p += record(p, kShortRoot, B, 0x02, std::string(1, '\0'));
    p += record(p, kShortRoot, B, 0x02, std::string(1, '\1'));
    record(p, kShortRoot + 3, 5, 0, ucs2(u"Readme.txt"));
    return img;
}

}  // namespace dc::fs::test
