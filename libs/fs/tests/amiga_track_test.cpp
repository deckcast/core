// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/amiga.hpp>
#include <deckcast/fs/amiga_track.hpp>
#include <deckcast/fs/greaseweazle.hpp>
#include <deckcast/fs/hfe.hpp>
#include <deckcast/fs/scp.hpp>

#include <gtest/gtest.h>

#include <cstring>
#include <vector>

namespace dc::fs {
namespace {

/// Gives an ADF image with a few files.
std::vector<u8> sample_adf(bool high_density) {
    std::vector<u8> big(30000);
    for (usize i = 0; i < big.size(); ++i) {
        big[i] = static_cast<u8>(i * 31 + 7);
    }
    const std::vector<AmigaNewFile> files{{"Samples", true, {}, ""}, {"Samples/Pad.raw", false, big, ""}};
    AdfOptions o;
    o.label = "Flux";
    o.high_density = high_density;
    return make_adf_image(o, files).value();
}

/// Gives the 11 or 22 sectors of one track side of an ADF image.
std::vector<std::vector<u8>> track_sectors(const std::vector<u8>& adf, u32 track, u32 per_track) {
    std::vector<std::vector<u8>> out;
    for (u32 s = 0; s < per_track; ++s) {
        const auto at = adf.begin() + static_cast<std::ptrdiff_t>((usize{track} * per_track + s) * 512);
        out.emplace_back(at, at + 512);
    }
    return out;
}

/// Encodes one track and decodes it again; a changed cell spoils the data checksum of its sector only.
TEST(AmigaTrack, EncodesAndDecodes) {
    const auto adf = sample_adf(false);
    const auto sectors = track_sectors(adf, 33, 11);
    auto cells = encode_amiga_mfm_track(33, sectors);
    ASSERT_TRUE(cells.ok()) << cells.error().message;
    EXPECT_EQ(cells.value().count, 100000U);
    auto found = decode_amiga_mfm_track(cells.value().bits, cells.value().count);
    ASSERT_EQ(found.size(), 11U);
    for (u32 s = 0; s < 11; ++s) {
        EXPECT_EQ(found[s].track, 33U);
        EXPECT_EQ(found[s].sector, s);
        EXPECT_EQ(found[s].until_gap, 11 - s);
        EXPECT_TRUE(found[s].header_ok);
        EXPECT_TRUE(found[s].data_ok);
        EXPECT_EQ(found[s].data, sectors[s]);
    }
    // A data cell in the middle of sector 4 (sector start + 64 sync cells + 14 longs + a few longs of data).
    auto bad = cells.value();
    const usize cell = 4 * kAmigaSectorTrackBytes * 8 + 64 + 14 * 32 + 200 * 32 + 3;
    bad.bits[cell / 8] = static_cast<u8>(bad.bits[cell / 8] ^ (1U << (cell % 8)));
    found = decode_amiga_mfm_track(bad.bits, bad.count);
    ASSERT_EQ(found.size(), 11U);
    for (u32 s = 0; s < 11; ++s) {
        EXPECT_EQ(found[s].data_ok, s != 4) << s;
    }
    EXPECT_FALSE(encode_amiga_mfm_track(0, std::vector<std::vector<u8>>(10, std::vector<u8>(512))).ok());
    EXPECT_FALSE(encode_amiga_mfm_track(0, std::vector<std::vector<u8>>(11, std::vector<u8>(256))).ok());
}

/// Writes the flux of an ADF image as an SCP file and reads the ADF image back from it, for both densities.
TEST(AmigaTrack, ReadsAnAmigaScpImage) {
    for (const bool hd : {false, true}) {
        const auto adf = sample_adf(hd);
        const u32 per_track = hd ? 22 : 11;
        const double cell_us = hd ? 1.0 : 2.0;
        std::vector<FluxTrack> tracks;
        for (u32 t = 0; t < 160; ++t) {
            auto cells = encode_amiga_mfm_track(t, track_sectors(adf, t, per_track)).value();
            FluxTrack f;
            f.sample_freq = kScpBaseClock;
            f.flux = cells_to_flux(cells, cell_us, kScpBaseClock);
            u64 total = 0;
            for (const u32 v : f.flux) {
                total += v;
            }
            const usize once = f.flux.size();
            for (usize i = 0; i < once; ++i) {
                f.flux.push_back(f.flux[i]);
            }
            f.index = {0, static_cast<u32>(total)};
            tracks.push_back(std::move(f));
        }
        auto scp = encode_scp(tracks, 2, hd ? 0x08 : 0x04);
        ASSERT_TRUE(scp.ok()) << scp.error().message;
        auto image = decode_scp(scp.value());
        ASSERT_TRUE(image.ok()) << image.error().message;
        auto report = read_scp_image(image.value());
        ASSERT_TRUE(report.ok()) << report.error().message;
        EXPECT_TRUE(report.value().bad.empty());
        ASSERT_EQ(report.value().image.size(), adf.size());
        EXPECT_EQ(report.value().image, adf);
        MemorySource source(report.value().image, 512);
        auto volume = open_amiga(source);
        ASSERT_TRUE(volume.ok()) << volume.error().message;
        EXPECT_EQ(volume.value().info().label, "Flux");
    }
}

/// An SCP image saved with the Amiga geometry holds Amiga tracks, and reads back as the same ADF image.
TEST(AmigaTrack, SavesAnAmigaScpImage) {
    const auto adf = sample_adf(false);
    auto scp = save_scp_image(amiga_track_geometry(false), adf);
    ASSERT_TRUE(scp.ok()) << scp.error().message;
    auto image = decode_scp(scp.value());
    ASSERT_TRUE(image.ok()) << image.error().message;
    auto report = read_scp_image(image.value());
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_TRUE(report.value().bad.empty());
    EXPECT_EQ(report.value().image, adf);
}

/// Writes an HFE file with the Amiga MFM encoding and reads the ADF image back from it.
TEST(AmigaTrack, ReadsAnAmigaHfeFile) {
    const auto adf = sample_adf(false);
    std::vector<u8> file(1024, 0xFF);
    std::memcpy(file.data(), "HXCPICFE", 8);
    file[8] = 0;
    file[9] = 80;
    file[10] = 2;
    file[11] = 0x01;  // Amiga MFM.
    file[12] = 250;
    file[13] = 0;
    file[14] = 0;
    file[15] = 0;
    file[16] = 0x07;
    file[17] = 1;
    file[18] = 1;  // The track list is in block 1.
    file[19] = 0;
    for (u32 c = 0; c < 80; ++c) {
        std::vector<u8> sides[2];
        for (u32 h = 0; h < 2; ++h) {
            sides[h] = encode_amiga_mfm_track(c * 2 + h, track_sectors(adf, c * 2 + h, 11)).value().bits;
        }
        const usize side_bytes = sides[0].size();
        const usize offset = file.size();
        const usize blocks = (side_bytes + 255) / 256;
        file.resize(offset + blocks * 512, 0);
        for (usize b = 0; b < blocks; ++b) {
            for (u32 h = 0; h < 2; ++h) {
                for (usize i = 0; i < 256 && b * 256 + i < side_bytes; ++i) {
                    file[offset + b * 512 + h * 256 + i] = sides[h][b * 256 + i];
                }
            }
        }
        const usize length = side_bytes * 2;
        file[512 + c * 4] = static_cast<u8>(offset / 512);
        file[512 + c * 4 + 1] = static_cast<u8>((offset / 512) >> 8);
        file[512 + c * 4 + 2] = static_cast<u8>(length);
        file[512 + c * 4 + 3] = static_cast<u8>(length >> 8);
    }
    auto disk = decode_hfe(file);
    ASSERT_TRUE(disk.ok()) << disk.error().message;
    EXPECT_EQ(disk.value().info.encoding, HfeEncoding::amiga_mfm);
    EXPECT_EQ(disk.value().sectors_per_track, 11U);
    EXPECT_EQ(disk.value().first_sector, 0U);
    EXPECT_EQ(disk.value().missing, 0U);
    EXPECT_EQ(disk.value().image, adf);
}

}  // namespace
}  // namespace dc::fs
