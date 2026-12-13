// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/wim_split.hpp>

#include <gtest/gtest.h>

#include <cstring>
#include <string>
#include <vector>

namespace dc::fs {
namespace {

/// Reads a little-endian value of n bytes.
u64 get(const u8* p, usize n) {
    u64 v = 0;
    for (usize i = 0; i < n; ++i) {
        v |= u64{p[i]} << (8 * i);
    }
    return v;
}

/// Writes a little-endian value of n bytes.
void put(u8* p, u64 v, usize n) {
    for (usize i = 0; i < n; ++i) {
        p[i] = static_cast<u8>(v >> (8 * i));
    }
}

/// One resource of a test image: its stored size, flags and reference count.
struct TestResource {
    u64 size;   ///< The stored size.
    u8 flags;   ///< 2 for metadata, 4 for compressed, 0 for a file stored as it is.
    u32 count;  ///< The reference count.
};

/// A WIM image made for a test: the header, the resources in order, the lookup table and the XML data.
struct TestWim {
    std::vector<u8> bytes;           ///< The file.
    std::vector<u64> offsets;        ///< The offset of each resource.
    std::vector<TestResource> list;  ///< The resources, in the order of the lookup table.
    u64 xml_size{0};                 ///< The size of the XML data.
};

/// Writes a resource header of 24 bytes.
void put_header(u8* p, u64 size, u8 flags, u64 offset, u64 original) {
    put(p, size, 7);
    p[7] = flags;
    put(p + 8, offset, 8);
    put(p + 16, original, 8);
}

/// Makes an image: the resources follow the header, then the lookup table, the XML data and an integrity table.
TestWim make_wim(const std::vector<TestResource>& list, u32 boot_index = 0, u64 xml_size = 1552) {
    TestWim w;
    w.list = list;
    w.xml_size = xml_size;
    w.bytes.assign(0xD0, 0);
    std::memcpy(w.bytes.data(), "MSWIM\0\0\0", 8);
    put(&w.bytes[0x08], 0xD0, 4);
    put(&w.bytes[0x0C], 0x10D00, 4);
    put(&w.bytes[0x10], 0x40082, 4);
    put(&w.bytes[0x14], 32768, 4);
    for (usize i = 0; i < 16; ++i) {
        w.bytes[0x18 + i] = static_cast<u8>(0xA0 + i);
    }
    put(&w.bytes[0x28], 1, 2);
    put(&w.bytes[0x2A], 1, 2);
    put(&w.bytes[0x2C], 1, 4);
    for (usize i = 0; i < list.size(); ++i) {
        w.offsets.push_back(w.bytes.size());
        for (u64 b = 0; b < list[i].size; ++b) {
            w.bytes.push_back(static_cast<u8>(b * 7 + i * 31));
        }
    }
    std::vector<u8> table(list.size() * 50, 0);
    for (usize i = 0; i < list.size(); ++i) {
        u8* e = &table[i * 50];
        put_header(e, list[i].size, list[i].flags, w.offsets[i], list[i].size * 3);
        put(e + 24, 1, 2);
        put(e + 26, list[i].count, 4);
        for (usize k = 0; k < 20; ++k) {
            e[30 + k] = static_cast<u8>(i * 20 + k);
        }
    }
    const u64 table_at = w.bytes.size();
    w.bytes.insert(w.bytes.end(), table.begin(), table.end());
    const u64 xml_at = w.bytes.size();
    for (u64 b = 0; b < xml_size; ++b) {
        w.bytes.push_back(static_cast<u8>('x' + b % 3));
    }
    const u64 integrity_at = w.bytes.size();
    w.bytes.resize(w.bytes.size() + 64, 0x11);
    put_header(&w.bytes[0x30], table.size(), 2, table_at, table.size());
    put_header(&w.bytes[0x48], xml_size, 2, xml_at, xml_size);
    put(&w.bytes[0x78], boot_index, 4);
    if (boot_index != 0) {
        put_header(&w.bytes[0x60], list[1].size, list[1].flags, w.offsets[1], list[1].size * 3);
    }
    put_header(&w.bytes[0x7C], 64, 0, integrity_at, 64);
    return w;
}

/// Gives a reader of a byte vector.
FatReader reader(const std::vector<u8>& bytes) {
    return [&bytes](u64 offset, std::span<u8> out) -> Result<void> {
        if (offset + out.size() > bytes.size()) {
            return fail(ErrorCode::io, "outside");
        }
        std::memcpy(out.data(), bytes.data() + offset, out.size());
        return {};
    };
}

/// Reads a whole part.
std::vector<u8> read_all(const WimPart& part) {
    std::vector<u8> bytes(static_cast<usize>(part.size));
    EXPECT_TRUE(part.read(0, bytes).ok());
    return bytes;
}

/// The resources of the image that DISM split in the check of the layout: two metadata resources and nine files.
std::vector<TestResource> dism_like() {
    return {{560, 6, 1}, {308, 6, 1},     {66, 4, 2},      {8388608, 0, 2}, {8388608, 0, 1}, {8388608, 0, 1},
            {68, 4, 1},  {8388608, 0, 1}, {8388608, 0, 1}, {8388608, 0, 1}, {14, 0, 1}};
}

/// Splits an image as DISM /Split-Image /FileSize:20 did: the same parts, sizes and resource offsets.
TEST(WimSplit, SplitsAsDism) {
    const auto w = make_wim(dism_like());
    WimSplitOptions options;
    options.max_part_bytes = u64{20} << 20;
    auto parts = split_wim(w.bytes.size(), reader(w.bytes), "install", options);
    ASSERT_TRUE(parts.ok()) << parts.error().message;
    ASSERT_EQ(parts.value().size(), 3U);
    EXPECT_EQ(parts.value()[0].name, "install.swm");
    EXPECT_EQ(parts.value()[1].name, "install2.swm");
    EXPECT_EQ(parts.value()[2].name, "install3.swm");
    // The sizes of the parts that DISM made.
    EXPECT_EQ(parts.value()[0].size, 16780160U);
    EXPECT_EQ(parts.value()[1].size, 16779194U);
    EXPECT_EQ(parts.value()[2].size, 16779140U);

    // Which resources each part has, in the order of the image.
    const std::vector<std::vector<usize>> expected{{0, 1, 2, 3, 4}, {5, 6, 7}, {8, 9, 10}};
    std::array<u8, 16> guid{};
    for (usize p = 0; p < 3; ++p) {
        const auto bytes = read_all(parts.value()[p]);
        ASSERT_EQ(bytes.size(), parts.value()[p].size);
        EXPECT_EQ(std::memcmp(bytes.data(), w.bytes.data(), 0x10), 0);
        EXPECT_EQ(get(&bytes[0x10], 4), 0x4008AU);  // The spanned flag is set.
        if (p == 0) {
            std::memcpy(guid.data(), &bytes[0x18], 16);
            EXPECT_NE(std::memcmp(guid.data(), &w.bytes[0x18], 16), 0);
        } else {
            EXPECT_EQ(std::memcmp(guid.data(), &bytes[0x18], 16), 0);
        }
        EXPECT_EQ(get(&bytes[0x28], 2), p + 1);
        EXPECT_EQ(get(&bytes[0x2A], 2), 3U);
        EXPECT_EQ(get(&bytes[0x2C], 4), 1U);
        EXPECT_EQ(get(&bytes[0x7C], 24), 0U);  // No integrity table.
        // The lookup table and the XML data are at the end.
        const auto table_at = static_cast<usize>(get(&bytes[0x38], 8));
        const u64 table_size = get(&bytes[0x30], 7);
        ASSERT_EQ(table_size, expected[p].size() * 50);
        EXPECT_EQ(bytes[0x37], 2);
        const auto xml_at = static_cast<usize>(get(&bytes[0x50], 8));
        EXPECT_EQ(xml_at, table_at + table_size);
        EXPECT_EQ(get(&bytes[0x48], 7), w.xml_size);
        EXPECT_EQ(xml_at + w.xml_size, bytes.size());
        EXPECT_EQ(std::memcmp(&bytes[xml_at], &w.bytes[static_cast<usize>(get(&w.bytes[0x50], 8))],
                              static_cast<usize>(w.xml_size)),
                  0);
        usize at = 0xD0;
        for (usize i = 0; i < expected[p].size(); ++i) {
            const usize r = expected[p][i];
            const u8* e = &bytes[table_at + i * 50];
            EXPECT_EQ(get(e, 7), w.list[r].size);
            EXPECT_EQ(e[7], w.list[r].flags);
            EXPECT_EQ(get(e + 8, 8), at) << p << " " << i;
            EXPECT_EQ(get(e + 16, 8), w.list[r].size * 3);
            EXPECT_EQ(get(e + 24, 2), p + 1);
            EXPECT_EQ(get(e + 26, 4), w.list[r].count);
            EXPECT_EQ(e[30], static_cast<u8>(r * 20));
            EXPECT_EQ(
                std::memcmp(&bytes[at], &w.bytes[static_cast<usize>(w.offsets[r])], static_cast<usize>(w.list[r].size)),
                0);
            at += static_cast<usize>(w.list[r].size);
        }
        EXPECT_EQ(at, table_at);
    }
}

/// Reads a part in small pieces that cross the segments.
TEST(WimSplit, ReadsAcrossSegments) {
    const auto w = make_wim({{100, 2, 1}, {3, 0, 1}, {0, 0, 1}, {200, 4, 1}}, 0, 10);
    auto parts = split_wim(w.bytes.size(), reader(w.bytes), "boot");
    ASSERT_TRUE(parts.ok()) << parts.error().message;
    ASSERT_EQ(parts.value().size(), 1U);
    const auto whole = read_all(parts.value()[0]);
    for (usize step : {1U, 7U, 64U}) {
        std::vector<u8> pieces;
        for (u64 at = 0; at < whole.size(); at += step) {
            std::vector<u8> piece(static_cast<usize>(std::min<u64>(step, whole.size() - at)));
            ASSERT_TRUE(parts.value()[0].read(at, piece).ok());
            pieces.insert(pieces.end(), piece.begin(), piece.end());
        }
        EXPECT_EQ(pieces, whole);
    }
    std::vector<u8> past(2);
    EXPECT_FALSE(parts.value()[0].read(whole.size() - 1, past).ok());
}

/// Moves the boot metadata resource with its image.
TEST(WimSplit, KeepsTheBootImage) {
    const auto w = make_wim({{100, 2, 1}, {120, 2, 1}, {5000, 0, 1}, {6000, 0, 1}}, 2, 10);
    WimSplitOptions options;
    options.max_part_bytes = 6000 + 0xD0 + 50 + 10;
    auto parts = split_wim(w.bytes.size(), reader(w.bytes), "install", options);
    ASSERT_TRUE(parts.ok()) << parts.error().message;
    ASSERT_EQ(parts.value().size(), 2U);
    const auto first = read_all(parts.value()[0]);
    EXPECT_EQ(get(&first[0x78], 4), 2U);
    EXPECT_EQ(get(&first[0x60], 7), 120U);
    EXPECT_EQ(get(&first[0x68], 8), 0xD0U + 100U);
    const auto second = read_all(parts.value()[1]);
    EXPECT_EQ(get(&second[0x60], 24), 0U);
}

/// Refuses what is not a WIM image, an image that is already split, solid resources and resources that do not fit.
TEST(WimSplit, Refusals) {
    const std::vector<u8> junk(4096, 0x55);
    auto bad = split_wim(junk.size(), reader(junk), "install");
    ASSERT_FALSE(bad.ok());
    EXPECT_EQ(bad.error().code, ErrorCode::parse);

    auto spanned = make_wim({{100, 2, 1}});
    put(&spanned.bytes[0x2A], 2, 2);
    auto r = split_wim(spanned.bytes.size(), reader(spanned.bytes), "install");
    ASSERT_FALSE(r.ok());
    EXPECT_EQ(r.error().code, ErrorCode::unsupported);

    const auto solid = make_wim({{100, 2, 1}, {300, 0x14, 1}});
    r = split_wim(solid.bytes.size(), reader(solid.bytes), "install");
    ASSERT_FALSE(r.ok());
    EXPECT_EQ(r.error().code, ErrorCode::unsupported);

    const auto large = make_wim({{100, 2, 1}, {5000, 0, 1}}, 0, 10);
    WimSplitOptions options;
    options.max_part_bytes = 4000;
    r = split_wim(large.bytes.size(), reader(large.bytes), "install", options);
    ASSERT_FALSE(r.ok());
    EXPECT_EQ(r.error().code, ErrorCode::unsupported);

    const auto none = make_wim({{5000, 0, 1}}, 0, 10);
    r = split_wim(none.bytes.size(), reader(none.bytes), "install");
    ASSERT_FALSE(r.ok());
    EXPECT_EQ(r.error().code, ErrorCode::parse);
}

}  // namespace
}  // namespace dc::fs
