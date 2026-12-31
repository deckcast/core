// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Small images of game discs for the tests and the benchmarks: a 3DO Opera volume, an Xbox XDVDFS volume and a
/// GameCube disc. Each writer makes the disc from a list of files with paths. It writes only what the tests need.

#include <deckcast/base/byte_order.hpp>
#include <deckcast/base/types.hpp>

#include <algorithm>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace dc::fs::test {

/// A file of a test disc.
struct GameFile {
    std::string path;      ///< The path without a slash at the start, for example "Art/logo.cel".
    std::vector<u8> data;  ///< The contents.
};

/// A folder or a file of the tree of a test disc.
struct GameNode {
    std::string name;            ///< The name, or an empty text for the root.
    const GameFile* file{};      ///< The file, or nullptr for a folder.
    std::vector<GameNode> kids;  ///< The contents of a folder.
};

/// Makes the tree of the files, with the names of each folder in order.
inline GameNode make_game_tree(const std::vector<GameFile>& files) {
    GameNode root;
    for (const auto& f : files) {
        GameNode* at = &root;
        std::string_view rest = f.path;
        while (true) {
            const auto slash = rest.find('/');
            const std::string name(rest.substr(0, slash));
            auto it = std::find_if(at->kids.begin(), at->kids.end(), [&](const GameNode& n) { return n.name == name; });
            if (it == at->kids.end()) {
                at->kids.push_back({name, slash == std::string_view::npos ? &f : nullptr, {}});
                it = at->kids.end() - 1;
            }
            at = &*it;
            if (slash == std::string_view::npos) {
                break;
            }
            rest.remove_prefix(slash + 1);
        }
    }
    /// Sorts a folder and the folders in it.
    const auto sort = [](auto& self, GameNode& n) -> void {
        std::sort(n.kids.begin(), n.kids.end(), [](const auto& a, const auto& b) { return a.name < b.name; });
        for (auto& k : n.kids) {
            self(self, k);
        }
    };
    sort(sort, root);
    return root;
}

/// Writes a text into bytes, without a NUL.
inline void put_text(std::vector<u8>& out, usize at, std::string_view text) {
    std::copy(text.begin(), text.end(), out.begin() + static_cast<std::ptrdiff_t>(at));
}

/// Adds zeros up to a multiple of a size, then bytes, and gives the place of the bytes.
inline usize append_aligned(std::vector<u8>& out, const std::vector<u8>& bytes, usize align) {
    out.resize((out.size() + align - 1) / align * align);
    const usize at = out.size();
    out.insert(out.end(), bytes.begin(), bytes.end());
    return at;
}

/// Makes a 3DO disc. Each folder has at most entries_per_block entries in a block, so a small number makes a chain of
/// blocks. Each entry has two avatars; the second is a place that is not on the disc, so a reader must use the first.
inline std::vector<u8> make_opera_disc(const std::vector<GameFile>& files, usize entries_per_block = 20) {
    constexpr usize kBlock = 2048;
    constexpr usize kEntry = 0x44 + 2 * 4;
    std::vector<u8> out(kBlock);
    /// Writes a folder and gives its first block.
    const auto write_folder = [&](auto& self, const GameNode& folder) -> u32 {
        const usize blocks = std::max<usize>(1, (folder.kids.size() + entries_per_block - 1) / entries_per_block);
        const usize at = out.size();
        out.resize(at + blocks * kBlock);
        for (usize b = 0; b < blocks; ++b) {
            const usize first = b * entries_per_block;
            const usize count = std::min(entries_per_block, folder.kids.size() - std::min(first, folder.kids.size()));
            const usize block = at + b * kBlock;
            endian::put_be32(&out[block], b + 1 < blocks ? static_cast<u32>(b + 1) : 0xFFFFFFFFU);
            endian::put_be32(&out[block + 4], b == 0 ? 0xFFFFFFFFU : static_cast<u32>(b - 1));
            endian::put_be32(&out[block + 12], static_cast<u32>(20 + count * kEntry));
            endian::put_be32(&out[block + 16], 20);
            for (usize i = 0; i < count; ++i) {
                const GameNode& n = folder.kids[first + i];
                u32 start = 0;
                u32 bytes = 0;
                if (n.file != nullptr) {
                    start = static_cast<u32>(append_aligned(out, n.file->data, kBlock) / kBlock);
                    out.resize((out.size() + kBlock - 1) / kBlock * kBlock);
                    bytes = static_cast<u32>(n.file->data.size());
                } else {
                    start = self(self, n);
                    bytes = kBlock;
                }
                const usize e = block + 20 + i * kEntry;
                u32 flags = n.file != nullptr ? 2 : 7;
                flags |= i + 1 == count ? 0x40000000U : 0;
                flags |= first + i + 1 == folder.kids.size() ? 0x80000000U : 0;
                endian::put_be32(&out[e], flags);
                endian::put_be32(&out[e + 4], static_cast<u32>(e));
                put_text(out, e + 8, n.file != nullptr ? "data" : "*dir");
                endian::put_be32(&out[e + 0x0C], kBlock);
                endian::put_be32(&out[e + 0x10], bytes);
                endian::put_be32(&out[e + 0x14], static_cast<u32>((bytes + kBlock - 1) / kBlock));
                put_text(out, e + 0x20, n.name);
                endian::put_be32(&out[e + 0x40], 1);
                endian::put_be32(&out[e + 0x44], start);
                endian::put_be32(&out[e + 0x48], 0x00FFFFFF);
            }
        }
        return static_cast<u32>(at / kBlock);
    };
    const u32 root = write_folder(write_folder, make_game_tree(files));
    out[0] = 1;
    std::fill_n(out.begin() + 1, 5, u8{0x5A});
    out[6] = 1;
    put_text(out, 0x28, "CD-ROM");
    endian::put_be32(&out[0x48], 0x12345678);
    endian::put_be32(&out[0x4C], kBlock);
    endian::put_be32(&out[0x50], static_cast<u32>(out.size() / kBlock));
    endian::put_be32(&out[0x58], 1);
    endian::put_be32(&out[0x5C], kBlock);
    endian::put_be32(&out[0x64], root);
    return out;
}

/// Makes an XDVDFS game partition that starts at byte partition of the image. The bytes before it are zeros.
inline std::vector<u8> make_xdvdfs_disc(const std::vector<GameFile>& files, usize partition = 0) {
    constexpr usize kSector = 2048;
    constexpr usize kDescriptor = 32 * kSector;
    constexpr std::string_view kSignature = "MICROSOFT*XBOX*MEDIA";
    std::vector<u8> out(partition + kDescriptor + kSector);
    /// Writes a folder and gives its sector in the partition and its size.
    const auto write_folder = [&](auto& self, const GameNode& folder) -> std::pair<u32, u32> {
        if (folder.kids.empty()) {
            return {0, 0};
        }
        // The place of each entry in the table. An entry must not cross the end of a sector.
        std::vector<usize> places;
        usize table = 0;
        for (const auto& n : folder.kids) {
            const usize bytes = (14 + n.name.size() + 3) / 4 * 4;
            if (table / kSector != (table + bytes - 1) / kSector) {
                table = (table / kSector + 1) * kSector;
            }
            places.push_back(table);
            table += bytes;
        }
        table = (table + kSector - 1) / kSector * kSector;
        const usize at = append_aligned(out, std::vector<u8>(table, 0xFF), kSector);
        // A chain: each entry has only a right link. The names are in order, so it is a valid tree.
        for (usize i = 0; i < folder.kids.size(); ++i) {
            const GameNode& n = folder.kids[i];
            std::pair<u32, u32> where{0, 0};
            if (n.file != nullptr) {
                const usize data = append_aligned(out, n.file->data, kSector);
                where = {static_cast<u32>((data - partition) / kSector), static_cast<u32>(n.file->data.size())};
            } else {
                where = self(self, n);
            }
            u8* p = &out[at + places[i]];
            endian::put_le16(p, 0);
            endian::put_le16(p + 2, i + 1 < places.size() ? static_cast<u16>(places[i + 1] / 4) : u16{0});
            endian::put_le32(p + 4, where.first);
            endian::put_le32(p + 8, where.second);
            p[12] = n.file != nullptr ? 0x20 : 0x10;
            p[13] = static_cast<u8>(n.name.size());
            std::copy(n.name.begin(), n.name.end(), p + 14);
        }
        return {static_cast<u32>((at - partition) / kSector), static_cast<u32>(table)};
    };
    const auto root = write_folder(write_folder, make_game_tree(files));
    out.resize((out.size() + kSector - 1) / kSector * kSector);
    const usize d = partition + kDescriptor;
    put_text(out, d, kSignature);
    endian::put_le32(&out[d + 0x14], root.first);
    endian::put_le32(&out[d + 0x18], root.second);
    endian::put_le64(&out[d + 0x1C], 126'779'196'239'020'000ULL);  // 2002-09-30, from a public example.
    put_text(out, d + 0x7EC, kSignature);
    return out;
}

/// Makes a GameCube disc, or the data of a decrypted Wii partition, whose offsets are in units of 4 bytes.
inline std::vector<u8> make_nintendo_disc(const std::vector<GameFile>& files, bool wii = false) {
    constexpr usize kApploader = 0x2440;
    const u32 shift = wii ? 2 : 0;
    std::vector<u8> out(kApploader + 0x20 + 0x60);
    put_text(out, 0, "GTSE99");
    out[7] = 1;
    endian::put_be32(&out[wii ? 0x18 : 0x1C], wii ? 0x5D1C9EA3U : 0xC2339F3DU);
    put_text(out, 0x20, "Test Disc");
    endian::put_be32(&out[kApploader + 0x14], 0x40);
    endian::put_be32(&out[kApploader + 0x18], 0x20);
    // A program with one section of 64 bytes.
    std::vector<u8> dol(0x140, 0xD0);
    std::fill_n(dol.begin(), 0x100, u8{0});
    endian::put_be32(dol.data(), 0x100);
    endian::put_be32(&dol[0x90], 0x40);
    const usize dol_at = append_aligned(out, dol, 256);

    // The table in depth-first order. The offsets of the files come after the size of the table is known.
    struct Row {
        const GameNode* node;
        u32 parent;
        u32 next;
    };
    const GameNode root = make_game_tree(files);
    std::vector<Row> rows{{&root, 0, 0}};
    /// Adds the rows of a folder.
    const auto add = [&](auto& self, const GameNode& folder, u32 number) -> void {
        for (const auto& n : folder.kids) {
            rows.push_back({&n, number, 0});
            const auto mine = static_cast<u32>(rows.size() - 1);
            if (n.file == nullptr) {
                self(self, n, mine);
                rows[mine].next = static_cast<u32>(rows.size());
            }
        }
    };
    add(add, root, 0);
    rows[0].next = static_cast<u32>(rows.size());
    std::vector<u8> table(rows.size() * 12);
    std::vector<u8> names;
    for (usize i = 0; i < rows.size(); ++i) {
        u8* p = &table[i * 12];
        endian::put_be32(p, static_cast<u32>(names.size()) | (rows[i].node->file == nullptr ? 0x01000000U : 0));
        endian::put_be32(p + 4, rows[i].parent);
        endian::put_be32(p + 8, rows[i].next);
        if (i > 0) {
            names.insert(names.end(), rows[i].node->name.begin(), rows[i].node->name.end());
            names.push_back(0);
        }
    }
    table.insert(table.end(), names.begin(), names.end());
    table.resize((table.size() + 3) / 4 * 4);
    const usize fst_at = append_aligned(out, table, 256);
    for (usize i = 0; i < rows.size(); ++i) {
        if (rows[i].node->file != nullptr) {
            const usize at = append_aligned(out, rows[i].node->file->data, 32);
            endian::put_be32(&out[fst_at + i * 12 + 4], static_cast<u32>(at >> shift));
            endian::put_be32(&out[fst_at + i * 12 + 8], static_cast<u32>(rows[i].node->file->data.size()));
        }
    }
    endian::put_be32(&out[0x420], static_cast<u32>(dol_at >> shift));
    endian::put_be32(&out[0x424], static_cast<u32>(fst_at >> shift));
    endian::put_be32(&out[0x428], static_cast<u32>(table.size() >> shift));
    out.resize((out.size() + 2047) / 2048 * 2048);
    return out;
}

}  // namespace dc::fs::test
