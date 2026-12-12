// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A small ISO 9660 image writer for the tests: a root folder and subfolders one level deep, files
/// with an ISO name and a Joliet name, hidden files, and files in more than one extent. It is not
/// the builder of dc_fs: it writes only what the tests need.

#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace dc::fs::test {

/// A file of the test image.
struct TestFile {
    std::string folder;              ///< The ISO name of the subfolder, or "" for the root.
    std::string iso_name;            ///< The ISO name, for example "README.TXT;1".
    std::u16string joliet;           ///< The Joliet name.
    std::vector<std::uint8_t> data;  ///< The contents.
    std::size_t extent_size{0};      ///< When not 0, the file is split into extents of this many bytes.
    bool hidden{false};              ///< Sets the hidden flag.
};

/// A subfolder of the root.
struct TestFolder {
    std::string iso_name;   ///< The ISO name, for example "DOCS".
    std::u16string joliet;  ///< The Joliet name.
};

/// Writes a little-endian and big-endian 32-bit pair.
inline void both32(std::uint8_t* p, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) {
        p[i] = static_cast<std::uint8_t>(v >> (8 * i));
        p[7 - i] = static_cast<std::uint8_t>(v >> (8 * i));
    }
}

/// Writes a little-endian and big-endian 16-bit pair.
inline void both16(std::uint8_t* p, std::uint16_t v) {
    p[0] = static_cast<std::uint8_t>(v);
    p[1] = static_cast<std::uint8_t>(v >> 8);
    p[2] = static_cast<std::uint8_t>(v >> 8);
    p[3] = static_cast<std::uint8_t>(v);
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
inline std::size_t record(std::uint8_t* p, std::uint32_t block, std::uint32_t length, std::uint8_t flags,
                          const std::string& name) {
    const std::size_t len = 33 + name.size() + ((name.size() % 2 == 0) ? 1 : 0);
    std::memset(p, 0, len);
    p[0] = static_cast<std::uint8_t>(len);
    both32(&p[2], block);
    both32(&p[10], length);
    const std::array<std::uint8_t, 7> date{126, 3, 2, 14, 30, 5, 4};  // 2026-03-02 14:30:05, UTC+1.
    std::memcpy(&p[18], date.data(), 7);
    p[25] = flags;
    both16(&p[28], 1);
    p[32] = static_cast<std::uint8_t>(name.size());
    std::memcpy(&p[33], name.data(), name.size());
    return len;
}

/// Builds the image. The layout: 16 empty blocks, the primary descriptor, the Joliet descriptor,
/// the terminator, then the folders (ISO and Joliet), then the file data.
inline std::vector<std::uint8_t> build_iso(const std::vector<TestFolder>& folders, const std::vector<TestFile>& files,
                                           const std::string& label = "TEST_DISC") {
    constexpr std::size_t B = 2048;
    const std::size_t folder_count = 1 + folders.size();
    const std::uint32_t first_folder = 19;
    // ISO folders first, then the Joliet folders. Each folder takes one block.
    auto iso_folder = [&](std::size_t i) { return static_cast<std::uint32_t>(first_folder + i); };
    auto joliet_folder = [&](std::size_t i) { return static_cast<std::uint32_t>(first_folder + folder_count + i); };
    std::uint32_t next = first_folder + static_cast<std::uint32_t>(2 * folder_count);
    std::vector<std::uint32_t> file_block;
    for (const auto& f : files) {
        file_block.push_back(next);
        next += static_cast<std::uint32_t>((f.data.size() + B - 1) / B + 1);
    }
    std::vector<std::uint8_t> img(static_cast<std::size_t>(next) * B, 0);

    auto descriptor = [&](std::size_t block, std::uint8_t type, bool joliet) {
        std::uint8_t* d = &img[block * B];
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
            for (std::size_t i = 40; i < 72; i += 2) {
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
            for (std::size_t i : {std::size_t{8}, std::size_t{190}}) {
                const std::size_t end = i == 8 ? 40 : 702;
                for (std::size_t k = i; k < end; k += 2) {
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
        for (std::size_t fi = 0; fi < folder_count; ++fi) {
            const std::uint32_t self = joliet ? joliet_folder(fi) : iso_folder(fi);
            const std::uint32_t root = joliet ? joliet_folder(0) : iso_folder(0);
            std::uint8_t* p = &img[self * B];
            std::size_t pos = record(p, self, B, 0x02, std::string(1, '\0'));
            pos += record(p + pos, root, B, 0x02, std::string(1, '\1'));
            const std::string name = fi == 0 ? "" : folders[fi - 1].iso_name;
            if (fi == 0) {
                for (std::size_t s = 0; s < folders.size(); ++s) {
                    const std::string n = joliet ? ucs2(folders[s].joliet) : folders[s].iso_name;
                    pos += record(p + pos, joliet ? joliet_folder(s + 1) : iso_folder(s + 1), B, 0x02, n);
                }
            }
            for (std::size_t k = 0; k < files.size(); ++k) {
                const auto& f = files[k];
                if (f.folder != name) {
                    continue;
                }
                const std::string n = joliet ? ucs2(f.joliet) : f.iso_name;
                const std::uint8_t hidden = f.hidden ? 0x01 : 0x00;
                if (f.extent_size == 0) {
                    pos += record(p + pos, file_block[k], static_cast<std::uint32_t>(f.data.size()), hidden, n);
                    continue;
                }
                // Each extent starts on a block edge, so its size must be a multiple of the block size.
                std::size_t left = f.data.size();
                std::uint32_t block = file_block[k];
                while (left > 0) {
                    const std::size_t part = std::min(left, f.extent_size);
                    left -= part;
                    pos += record(p + pos, block, static_cast<std::uint32_t>(part),
                                  static_cast<std::uint8_t>(hidden | (left > 0 ? 0x80 : 0x00)), n);
                    block += static_cast<std::uint32_t>(part / B);
                }
            }
        }
    }
    for (std::size_t k = 0; k < files.size(); ++k) {
        if (!files[k].data.empty()) {
            std::memcpy(&img[file_block[k] * B], files[k].data.data(), files[k].data.size());
        }
    }
    return img;
}

}  // namespace dc::fs::test
