// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/scp.hpp>

#include <deckcast/fs/block_source.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace dc::fs {
namespace {

/// Gives four little-endian bytes.
std::vector<u8> le32(u32 v) {
    return {static_cast<u8>(v), static_cast<u8>(v >> 8U), static_cast<u8>(v >> 16U), static_cast<u8>(v >> 24U)};
}

/// Builds an SCP file by hand with one track (number 3) and one revolution with the given 16-bit flux values.
std::vector<u8> one_track(const std::vector<u16>& values, u8 resolution) {
    std::vector<u8> f(0x10 + 168 * 4, 0);
    f[0] = 'S';
    f[1] = 'C';
    f[2] = 'P';
    f[3] = 0x19;
    f[4] = 0x04;  // Amiga
    f[5] = 1;
    f[6] = 3;
    f[7] = 3;
    f[8] = 0x01;
    f[0x0B] = resolution;
    const auto at = static_cast<u32>(f.size());
    const auto t = le32(at);
    std::copy(t.begin(), t.end(), f.begin() + 0x10 + 3 * 4);
    f.insert(f.end(), {'T', 'R', 'K', 3});
    for (const u32 v : {u32{8000000}, static_cast<u32>(values.size()), u32{16}}) {
        const auto b = le32(v);
        f.insert(f.end(), b.begin(), b.end());
    }
    for (const u16 v : values) {
        f.push_back(static_cast<u8>(v >> 8U));
        f.push_back(static_cast<u8>(v));
    }
    u32 sum = 0;
    for (usize i = 0x10; i < f.size(); ++i) {
        sum += f[i];
    }
    const auto c = le32(sum);
    std::copy(c.begin(), c.end(), f.begin() + 12);
    return f;
}

/// Gives a geometry of a small double-density disk.
FloppyTrackGeometry small_disk(u32 heads) {
    FloppyTrackGeometry g;
    g.cylinders = 3;
    g.heads = heads;
    g.sectors = 9;
    g.cell_us = 2.0;
    g.track_cells = 100000;
    g.gap3 = 80;
    return g;
}

/// Gives an image with a pattern for a geometry.
std::vector<u8> pattern(const FloppyTrackGeometry& g) {
    std::vector<u8> image(usize{g.cylinders} * g.heads * g.sectors * g.sector_bytes);
    for (usize i = 0; i < image.size(); ++i) {
        image[i] = static_cast<u8>(i * 7 + (i >> 9));
    }
    return image;
}

/// Decodes the header, the overflow values (the example of the specification) and the resolution.
TEST(Scp, DecodesAFileByHand) {
    const auto bytes = one_track({0x00DA, 0x0000, 0x0000, 0x7FFF, 0x0100}, 1);
    ASSERT_TRUE(is_scp(bytes));
    const auto r = decode_scp(bytes);
    ASSERT_TRUE(r.ok()) << r.error().message;
    const auto& scp = r.value();
    EXPECT_EQ(scp.version, 0x19);
    EXPECT_EQ(scp_disk_type_name(scp.disk_type), "Amiga");
    EXPECT_TRUE(scp.checksum_ok);
    ASSERT_EQ(scp.tracks.size(), 1U);
    const auto& t = scp.tracks.at(3);
    EXPECT_EQ(t.sample_freq, 20000000U);  // Resolution 1: 50 ns.
    EXPECT_EQ(t.flux, (std::vector<u32>{0xDA, 65536 + 65536 + 32767, 0x100}));
    EXPECT_EQ(t.index, (std::vector<u32>{0}));

    auto bad_sum = bytes;
    bad_sum.back() ^= 1U;
    EXPECT_FALSE(decode_scp(bad_sum).value().checksum_ok);
}

/// Refuses files that are not SCP images or whose tracks are not in the file.
TEST(Scp, RefusesBadFiles) {
    auto bytes = one_track({0x100, 0x200}, 0);
    EXPECT_EQ(decode_scp(std::vector<u8>{'S', 'C', 'X'}).error().code, ErrorCode::parse);
    auto cut = bytes;
    cut.resize(cut.size() - 1);
    EXPECT_EQ(decode_scp(cut).error().code, ErrorCode::parse);
    auto wide = bytes;
    wide[9] = 8;
    EXPECT_EQ(decode_scp(wide).error().code, ErrorCode::parse);
    auto trk = bytes;
    trk[0x10 + 168 * 4] = 'X';
    EXPECT_EQ(decode_scp(trk).error().code, ErrorCode::parse);
    EXPECT_EQ(decode_scp(std::vector<u8>(0x10 + 100, 0)).error().code, ErrorCode::parse);
}

/// Encodes flux with long intervals and decodes the same flux at 25 ns.
TEST(Scp, EncodesAndDecodesFlux) {
    FluxTrack t;
    t.sample_freq = kScpBaseClock;
    t.flux = {100, 200, 70000, 65536, 300, 131072 + 5, 400};
    u64 first = 0;
    for (usize i = 0; i < 4; ++i) {
        first += t.flux[i];
    }
    t.index = {0, static_cast<u32>(first)};
    const std::vector<FluxTrack> tracks{t, t};
    const auto bytes = encode_scp(tracks, 2, 0x33);
    ASSERT_TRUE(bytes.ok()) << bytes.error().message;
    const auto r = decode_scp(bytes.value());
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_TRUE(r.value().checksum_ok);
    EXPECT_EQ(r.value().revolutions, 2U);
    EXPECT_EQ(r.value().disk_type, 0x33);
    ASSERT_EQ(r.value().tracks.size(), 2U);
    // 65536 cannot be stored exactly: it loses one tick.
    EXPECT_EQ(r.value().tracks.at(1).flux, (std::vector<u32>{100, 200, 70000, 65535, 300, 131072 + 5, 400}));
    EXPECT_EQ(r.value().tracks.at(1).index, (std::vector<u32>{0, 100 + 200 + 70000 + 65535}));

    EXPECT_EQ(encode_scp(tracks, 3, 0).error().code, ErrorCode::invalid_argument);
    FluxTrack no_index;
    no_index.sample_freq = kScpBaseClock;
    no_index.flux = {100};
    EXPECT_EQ(encode_scp(std::vector<FluxTrack>{no_index}, 1, 0).error().code, ErrorCode::invalid_argument);
}

/// Saves double-sided and single-sided disks as SCP images and reads the same sectors back.
TEST(Scp, SavesAndReadsImages) {
    for (const u32 heads : {2U, 1U}) {
        const auto g = small_disk(heads);
        const auto image = pattern(g);
        const auto bytes = save_scp_image(g, image);
        ASSERT_TRUE(bytes.ok()) << bytes.error().message;
        const auto scp = decode_scp(bytes.value());
        ASSERT_TRUE(scp.ok()) << scp.error().message;
        EXPECT_EQ(scp.value().heads, heads == 2 ? 0 : 1);
        EXPECT_EQ(scp.value().tracks.size(), usize{g.cylinders} * heads);
        const auto r = read_scp_image(scp.value());
        ASSERT_TRUE(r.ok()) << r.error().message;
        EXPECT_EQ(r.value().image, image) << heads << " heads";
        EXPECT_TRUE(r.value().bad.empty());
    }
    const auto g = small_disk(2);
    EXPECT_EQ(save_scp_image(g, std::vector<u8>(512)).error().code, ErrorCode::invalid_argument);
}

/// Opens an SCP file as a block source, and reads the footer.
TEST(Scp, OpensAFile) {
    const auto g = small_disk(2);
    const auto image = pattern(g);
    auto bytes = save_scp_image(g, image).value();
    // Add a footer with the drive and the program names.
    bytes[8] = static_cast<u8>(bytes[8] | kScpFooter);
    /// Adds a footer string (length, bytes and a zero) and gives its offset.
    const auto add = [&bytes](const std::string& s) {
        const auto at = static_cast<u32>(bytes.size());
        bytes.push_back(static_cast<u8>(s.size()));
        bytes.push_back(0);
        bytes.insert(bytes.end(), s.begin(), s.end());
        bytes.push_back(0);
        return at;
    };
    const u32 maker = add("TEAC");
    const u32 model = add("FD-235HF");
    const u32 app = add("DeckCast");
    for (const u32 v : {maker, model, u32{0}, u32{0}, app, u32{0}, u32{0}, u32{0}, u32{0}, u32{0}}) {
        const auto b = le32(v);
        bytes.insert(bytes.end(), b.begin(), b.end());
    }
    bytes.insert(bytes.end(), {0x10, 0, 0, 0x16, 'F', 'P', 'C', 'S'});
    const auto scp = decode_scp(bytes);
    ASSERT_TRUE(scp.ok()) << scp.error().message;
    EXPECT_EQ(scp.value().drive, "TEAC FD-235HF");
    EXPECT_EQ(scp.value().application, "DeckCast");
    EXPECT_FALSE(scp.value().checksum_ok);  // The footer was added after the checksum.

    const auto path = std::filesystem::temp_directory_path() / "dc_scp_test.scp";
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    EXPECT_TRUE(is_scp_file(path));
    auto source = open_scp_source(path);
    std::filesystem::remove(path);
    ASSERT_TRUE(source.ok()) << source.error().message;
    std::vector<u8> read(image.size());
    ASSERT_TRUE(source.value()->read(0, static_cast<u32>(image.size() / 512), read).ok());
    EXPECT_EQ(read, image);
    EXPECT_EQ(open_scp_source(path).error().code, ErrorCode::not_found);
}

}  // namespace
}  // namespace dc::fs
