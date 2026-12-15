// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/kryoflux.hpp>

#include <deckcast/fs/block_source.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

namespace dc::fs {
namespace {

/// The rounded ticks of one second of the KryoFlux sample clock.
const u32 kSck = static_cast<u32>(std::llround(kKryoFluxSampleClock));

/// Adds an out-of-band block with its data.
void oob(std::vector<u8>& s, u8 type, std::vector<u8> data) {
    s.push_back(0x0D);
    s.push_back(type);
    s.push_back(static_cast<u8>(data.size()));
    s.push_back(static_cast<u8>(data.size() >> 8U));
    s.insert(s.end(), data.begin(), data.end());
}

/// Gives four little-endian bytes.
std::vector<u8> le(u32 a, u32 b = 0, u32 c = 0, int words = 1) {
    std::vector<u8> out;
    for (const u32 v : {a, b, c}) {
        if (words-- <= 0) {
            break;
        }
        for (u32 i = 0; i < 4; ++i) {
            out.push_back(static_cast<u8>(v >> (8 * i)));
        }
    }
    return out;
}

/// A folder that is removed at the end of the test.
struct TempFolder {
    std::filesystem::path path;  ///< The folder.

    /// Makes an empty folder with a name for the test.
    explicit TempFolder(const std::string& name)
        : path(std::filesystem::temp_directory_path() / ("dc_kryoflux_" + name)) {
        std::filesystem::remove_all(path);
        std::filesystem::create_directories(path);
    }

    /// Removes the folder.
    ~TempFolder() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

/// Makes the flux of a track side: two revolutions of an MFM track and an index pulse at the start of each.
FluxTrack mfm_flux(u32 cylinder, u32 head, u32 sectors, double cell_us, usize cells, u32 seed) {
    std::vector<std::vector<u8>> data(sectors, std::vector<u8>(512));
    for (u32 s = 0; s < sectors; ++s) {
        for (u32 i = 0; i < 512; ++i) {
            data[s][i] = static_cast<u8>(i * 3 + s * 17 + seed);
        }
    }
    MfmTrackLayout layout;
    layout.cylinder = cylinder;
    layout.head = head;
    layout.cells = cells;
    layout.gap3 = 80;
    const auto encoded = encode_mfm_track(layout, data).value();
    FluxTrack t;
    t.sample_freq = kSck;
    t.flux = cells_to_flux(encoded, cell_us, kSck);
    u64 revolution = 0;
    for (const u32 f : t.flux) {
        revolution += f;
    }
    const auto once = t.flux;
    t.flux.insert(t.flux.end(), once.begin(), once.end());
    t.index = {0, static_cast<u32>(revolution)};
    return t;
}

/// Gives the expected sector data of mfm_flux().
std::vector<u8> mfm_sector(u32 sector, u32 seed) {
    std::vector<u8> out(512);
    for (u32 i = 0; i < 512; ++i) {
        out[i] = static_cast<u8>(i * 3 + (sector - 1) * 17 + seed);
    }
    return out;
}

/// Decodes each kind of block that the stream documentation describes.
TEST(KryoFlux, DecodesEachBlockKind) {
    std::vector<u8> s;
    const std::string info = "name=KryoFlux DiskSystem, sck=24000000.0, ick=3000000.0";
    std::vector<u8> text(info.begin(), info.end());
    text.push_back(0);
    oob(s, 0x04, text);
    oob(s, 0x01, le(0, 0, 0, 2));
    s.push_back(0x20);                      // Flux1: 32 at position 0
    s.insert(s.end(), {0x01, 0x00});        // Flux2: 256 at 1
    s.insert(s.end(), {0x09, 0xAA});        // Nop2 at 3
    s.insert(s.end(), {0x0C, 0x12, 0x34});  // Flux3: 1234h at 5
    oob(s, 0x02, le(9, 10, 5000, 3));       // the pulse before the flux at 9, 10 ticks after the overflow
    s.push_back(0x0B);                      // Ovl16 at 8
    s.push_back(0x10);                      // Flux1 with overflow: 10010h at 9
    s.push_back(0x08);                      // Nop1 at 10
    s.insert(s.end(), {0x0A, 0x00, 0x00});  // Nop3 at 11
    oob(s, 0x03, le(14, 0, 0, 2));
    oob(s, 0x0D, {});
    s.back() = 0x0D;

    const auto r = decode_kryoflux_stream(s);
    ASSERT_TRUE(r.ok()) << r.error().message;
    const auto& k = r.value();
    EXPECT_EQ(k.track.flux, (std::vector<u32>{32, 256, 0x1234, 0x10010}));
    EXPECT_DOUBLE_EQ(k.sample_clock, 24000000.0);
    EXPECT_DOUBLE_EQ(k.index_clock, 3000000.0);
    EXPECT_EQ(k.track.sample_freq, 24000000U);
    EXPECT_EQ(k.info, info);
    ASSERT_EQ(k.track.index.size(), 1U);
    EXPECT_EQ(k.track.index[0], 32U + 256 + 0x1234 + 0x10000 + 10);
    EXPECT_EQ(k.index_counter, std::vector<u32>{5000});
    EXPECT_EQ(k.status, 0U);
}

/// Refuses streams that lost data, end in a block or have an unknown out-of-band block.
TEST(KryoFlux, RefusesBadStreams) {
    std::vector<u8> lost{0x20, 0x20};
    oob(lost, 0x01, le(5, 0, 0, 2));
    EXPECT_EQ(decode_kryoflux_stream(lost).error().code, ErrorCode::parse);

    const std::vector<u8> cut{0x20, 0x0C, 0x12};
    EXPECT_EQ(decode_kryoflux_stream(cut).error().code, ErrorCode::parse);

    std::vector<u8> unknown{0x20};
    oob(unknown, 0x07, {1, 2});
    EXPECT_EQ(decode_kryoflux_stream(unknown).error().code, ErrorCode::parse);

    std::vector<u8> short_index{0x20};
    oob(short_index, 0x02, {1, 2, 3});
    EXPECT_EQ(decode_kryoflux_stream(short_index).error().code, ErrorCode::parse);
}

/// Encodes random flux with long intervals and index pulses, and decodes the same flux and pulses.
TEST(KryoFlux, EncodesAndDecodesFlux) {
    std::mt19937 rng(7);
    std::uniform_int_distribution<u32> small(0, 3000);
    FluxTrack t;
    t.sample_freq = kSck;
    for (u32 i = 0; i < 20000; ++i) {
        t.flux.push_back(i % 997 == 0 ? 0x10000 * (1 + i % 3) + small(rng) : small(rng) % 300 + 1);
    }
    u64 total = 0;
    for (const u32 f : t.flux) {
        total += f;
    }
    // A pulse at the start, one in the middle of a long interval, one at the end of the flux and one after it.
    t.index = {0, t.flux[0] + 0x10005, static_cast<u32>(total - t.flux[0] - 0x10005), 77};

    const auto stream = encode_kryoflux_stream(t);
    const auto r = decode_kryoflux_stream(stream);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(r.value().track.flux, t.flux);
    EXPECT_EQ(r.value().track.index, t.index);
    EXPECT_EQ(r.value().track.sample_freq, kSck);
    EXPECT_EQ(r.value().index_counter.size(), 4U);
}

/// Converts flux of another clock to the KryoFlux clock and keeps the time.
TEST(KryoFlux, ConvertsTheClock) {
    FluxTrack t;
    t.sample_freq = 72000000;
    t.flux.assign(1000, 144);  // 2 µs each
    t.index = {720};           // 10 µs
    const auto r = decode_kryoflux_stream(encode_kryoflux_stream(t));
    ASSERT_TRUE(r.ok());
    u64 total = 0;
    for (const u32 f : r.value().track.flux) {
        total += f;
    }
    EXPECT_NEAR(static_cast<double>(total) / kKryoFluxSampleClock, 2e-3, 1e-7);
    ASSERT_EQ(r.value().track.index.size(), 1U);
    EXPECT_NEAR(r.value().track.index[0] / kKryoFluxSampleClock, 10e-6, 1e-7);
}

/// Recognizes the names of track files.
TEST(KryoFlux, RecognizesTrackNames) {
    EXPECT_TRUE(is_kryoflux_track_name("track00.0.raw"));
    EXPECT_TRUE(is_kryoflux_track_name("/dumps/disk/TRACK79.1.RAW"));
    EXPECT_FALSE(is_kryoflux_track_name("track00.2.raw"));
    EXPECT_FALSE(is_kryoflux_track_name("track.0.raw"));
    EXPECT_FALSE(is_kryoflux_track_name("track00.0.bin"));
    EXPECT_FALSE(is_kryoflux_track_name("disk.raw"));
}

/// Writes a dump of a double-density disk with double steps and reads its sectors back, with one bad track side.
TEST(KryoFlux, ReadsADump) {
    TempFolder folder("dump");
    constexpr u32 kCylinders = 3;
    std::vector<FluxTrack> tracks;
    for (u32 c = 0; c < kCylinders; ++c) {
        for (u32 h = 0; h < 2; ++h) {
            tracks.push_back(mfm_flux(c, h, 9, 2.0, 100000, c * 2 + h));
        }
    }
    // Cylinder 2, head 1 has no flux at all.
    tracks.back().flux.assign(100, 4800);
    tracks.back().index.clear();
    // The drive stepped twice for each cylinder: the files are tracks 0, 2 and 4.
    TempFolder stepped("stepped");
    ASSERT_TRUE(write_kryoflux_dump(folder.path, 2, tracks).ok());
    for (u32 c = 0; c < kCylinders; ++c) {
        for (u32 h = 0; h < 2; ++h) {
            const std::string from = "track0" + std::to_string(c) + "." + std::to_string(h) + ".raw";
            const std::string to = "track0" + std::to_string(c * 2) + "." + std::to_string(h) + ".raw";
            std::filesystem::copy_file(folder.path / from, stepped.path / to);
        }
    }

    const auto r = read_kryoflux_dump(stepped.path / "track00.0.raw");
    ASSERT_TRUE(r.ok()) << r.error().message;
    const auto& report = r.value();
    ASSERT_EQ(report.image.size(), usize{kCylinders} * 2 * 9 * 512);
    for (u32 c = 0; c < kCylinders; ++c) {
        for (u32 h = 0; h < 2; ++h) {
            if (c == 2 && h == 1) {
                continue;
            }
            for (u32 s = 1; s <= 9; ++s) {
                const auto at = ((usize{c} * 2 + h) * 9 + (s - 1)) * 512;
                EXPECT_TRUE(std::equal(report.image.begin() + static_cast<std::ptrdiff_t>(at),
                                       report.image.begin() + static_cast<std::ptrdiff_t>(at + 512),
                                       mfm_sector(s, c * 2 + h).begin()))
                    << "cylinder " << c << " head " << h << " sector " << s;
            }
        }
    }
    ASSERT_EQ(report.bad.size(), 9U);
    EXPECT_EQ(report.bad[0].cylinder, 2U);
    EXPECT_EQ(report.bad[0].head, 1U);
    EXPECT_EQ(report.bad[0].problem, "not found");

    auto source = open_kryoflux_source(folder.path / "track01.1.raw");
    ASSERT_TRUE(source.ok());
    EXPECT_EQ(source.value()->block_count() * source.value()->block_size(), report.image.size());
}

/// Finds a high-density track and refuses a folder without track files.
TEST(KryoFlux, FindsTheDensity) {
    TempFolder folder("hd");
    const std::vector<FluxTrack> tracks{mfm_flux(0, 0, 18, 1.0, 200000, 5)};
    ASSERT_TRUE(write_kryoflux_dump(folder.path, 1, tracks).ok());
    const auto r = read_kryoflux_dump(folder.path / "track00.0.raw");
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(r.value().image.size(), 18U * 512);
    EXPECT_TRUE(r.value().bad.empty());

    TempFolder empty("empty");
    EXPECT_EQ(read_kryoflux_dump(empty.path / "track00.0.raw").error().code, ErrorCode::not_found);
}

/// Saves a 720 KB image as a dump and reads the same sectors back.
TEST(KryoFlux, SavesAnImage) {
    TempFolder folder("save");
    FloppyTrackGeometry g;
    g.cylinders = 2;
    g.heads = 2;
    g.sectors = 9;
    g.cell_us = 2.0;
    g.track_cells = 100000;
    g.gap3 = 80;
    std::vector<u8> image(usize{2} * 2 * 9 * 512);
    for (usize i = 0; i < image.size(); ++i) {
        image[i] = static_cast<u8>(i * 13 + (i >> 9));
    }
    ASSERT_TRUE(save_kryoflux_image(folder.path, g, image).ok());
    EXPECT_TRUE(std::filesystem::exists(folder.path / "track01.1.raw"));
    const auto r = read_kryoflux_dump(folder.path / "track00.0.raw");
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(r.value().image, image);
    EXPECT_TRUE(r.value().bad.empty());
    EXPECT_EQ(save_kryoflux_image(folder.path, g, std::span<const u8>(image).first(512)).error().code,
              ErrorCode::invalid_argument);
}

}  // namespace
}  // namespace dc::fs
