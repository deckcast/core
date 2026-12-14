// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "../src/codecs.hpp"

#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/disc_image.hpp>
#include <deckcast/fs/packed_image.hpp>
#include <deckcast/fs/virtual_disk.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <random>
#include <string>
#include <vector>

namespace dc::fs {
namespace {

/// A folder for the files of one test, removed at the end.
class Folder {
public:
    /// Makes an empty folder with a name.
    explicit Folder(const std::string& name) : path_(std::filesystem::temp_directory_path() / name) {
        std::filesystem::remove_all(path_);
        std::filesystem::create_directories(path_);
    }
    /// Removes the folder.
    ~Folder() {
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
    }
    Folder(const Folder&) = delete;
    Folder& operator=(const Folder&) = delete;

    /// Gives the path of a file in the folder.
    [[nodiscard]] std::filesystem::path operator/(const std::string& name) const { return path_ / name; }

private:
    std::filesystem::path path_;
};

/// Writes bytes to a file.
void write_file(const std::filesystem::path& file, const std::vector<u8>& bytes) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

/// Gives an image of 2048-byte sectors: text-like sectors, random sectors and zero sectors, and "CD001" at 32769.
std::vector<u8> image_bytes(usize sectors, u32 seed = 7) {
    std::vector<u8> bytes(sectors * kUserSectorBytes);
    std::mt19937 random(seed);
    for (usize s = 0; s < sectors; ++s) {
        u8* p = bytes.data() + s * kUserSectorBytes;
        switch (s % 5) {
            case 0:
            case 1:
                for (usize i = 0; i < kUserSectorBytes; ++i) {
                    p[i] = static_cast<u8>(static_cast<usize>("DeckCast Dub image "[i % 19]) + s % 3);
                }
                break;
            case 2:
                for (usize i = 0; i < kUserSectorBytes; ++i) {
                    p[i] = static_cast<u8>(random());
                }
                break;
            default: break;
        }
    }
    if (bytes.size() > 32774) {
        std::memcpy(bytes.data() + 32769, "CD001", 5);
    }
    return bytes;
}

/// Reads all bytes of a source.
std::vector<u8> read_all(BlockSource& source, u64 size) {
    std::vector<u8> out(static_cast<usize>(source.block_count() * source.block_size()));
    EXPECT_TRUE(source.read(0, static_cast<u32>(source.block_count()), out).ok());
    out.resize(static_cast<usize>(size));
    return out;
}

/// Compresses text, random bytes and runs with LZ4 and expands them again.
TEST(Lz4, RoundTripsTextRandomAndRuns) {
    std::vector<u8> data = image_bytes(40);
    data.insert(data.end(), 70000, 0xAB);  // A run longer than 65535 and match lengths over 255.
    const auto packed = detail::lz4_compress(data);
    EXPECT_LT(packed.size(), data.size());
    std::vector<u8> back(data.size());
    auto n = detail::lz4_decompress(packed, back);
    ASSERT_TRUE(n.ok()) << n.error().message;
    EXPECT_EQ(n.value(), data.size());
    EXPECT_EQ(back, data);
}

/// Compresses empty and small inputs, and refuses damaged LZ4 blocks.
TEST(Lz4, SmallInputsAndDamage) {
    for (usize size : {usize{0}, usize{1}, usize{5}, usize{12}, usize{13}, usize{20}}) {
        std::vector<u8> data(size, 'x');
        const auto packed = detail::lz4_compress(data);
        std::vector<u8> back(size);
        auto n = detail::lz4_decompress(packed, back);
        ASSERT_TRUE(n.ok());
        EXPECT_EQ(back, data);
    }
    // An offset of zero and an offset before the start are damage.
    const std::vector<u8> bad{0x14, 'a', 0, 0};
    std::vector<u8> out(64);
    EXPECT_FALSE(detail::lz4_decompress(bad, out).ok());
    const std::vector<u8> before{0x14, 'a', 9, 0};
    EXPECT_FALSE(detail::lz4_decompress(before, out).ok());
}

/// Expands LZO1X streams made by hand from the documented codes.
TEST(Lzo, ExpandsHandMadeStreams) {
    // First byte 17 + 4: four literals; then a match "01LDDDSS" of 3 bytes at distance 4; then the end (0x11 0 0).
    const std::vector<u8> stream{21, 'a', 'b', 'c', 'd', 0x40 | (3U << 2U), 0, 0x11, 0, 0};
    std::vector<u8> out(16);
    auto n = detail::lzo1x_decompress(stream, out);
    ASSERT_TRUE(n.ok()) << n.error().message;
    EXPECT_EQ(std::string(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(n.value())), "abcdabc");
    // A long literal run: state 0, 0000LLLL with L = 0 and one zero byte: 15 + 255 + 3 + extension byte.
    std::vector<u8> long_run{0, 0, 2};
    const usize count = 15 + 255 + 2 + 3;
    for (usize i = 0; i < count; ++i) {
        long_run.push_back(static_cast<u8>('A' + i % 26));
    }
    // A match of 8 bytes at distance 26 (1LLDDDSS: L = 3, D = (26 - 1) & 7, H = (26 - 1) >> 3).
    long_run.push_back(static_cast<u8>(0x80U | (3U << 5U) | (((26U - 1U) & 7U) << 2U)));
    long_run.push_back(static_cast<u8>((26U - 1U) >> 3U));
    long_run.insert(long_run.end(), {0x11, 0, 0});
    std::vector<u8> big(400);
    auto m = detail::lzo1x_decompress(long_run, big);
    ASSERT_TRUE(m.ok()) << m.error().message;
    ASSERT_EQ(m.value(), count + 8);
    for (usize i = 0; i < 8; ++i) {
        EXPECT_EQ(big[count + i], big[count - 26 + i]);
    }
    // A stream without its end is damage.
    EXPECT_FALSE(detail::lzo1x_decompress(std::vector<u8>{21, 'a', 'b', 'c', 'd'}, out).ok());
}

/// The formats that the library writes, and what each write must give back.
class PackRoundTrip : public ::testing::TestWithParam<PackOptions> {};

/// Writes an image in each compressed format and reads it back.
TEST_P(PackRoundTrip, WritesAndReadsBack) {
    Folder folder("dc_packed_round_trip");
    const auto bytes = image_bytes(301);
    MemorySource source(bytes, kUserSectorBytes);
    const PackOptions options = GetParam();
    const auto file = folder / "image.out";
    auto w = write_packed_image(file, source, options);
    ASSERT_TRUE(w.ok()) << w.error().message;
    EXPECT_EQ(detect_packed_format(file), options.format);
    EXPECT_LT(std::filesystem::file_size(file), bytes.size());
    auto opened = open_packed_source(file);
    ASSERT_TRUE(opened.ok()) << opened.error().message;
    auto& s = *opened.value();
    EXPECT_EQ(s.block_size(), kUserSectorBytes);
    ASSERT_EQ(s.block_count(), 301U);
    const PackedInfo* info = packed_info(s);
    ASSERT_NE(info, nullptr);
    EXPECT_EQ(info->size, bytes.size());
    EXPECT_EQ(read_all(s, bytes.size()), bytes);
    // Reads at random, backwards and across blocks.
    std::mt19937 random(3);
    for (int i = 0; i < 40; ++i) {
        const u64 first = random() % 300;
        const u32 count = 1 + static_cast<u32>(random() % std::min<u64>(9, 301 - first));
        std::vector<u8> part(count * kUserSectorBytes);
        ASSERT_TRUE(s.read(first, count, part).ok());
        EXPECT_TRUE(std::equal(part.begin(), part.end(), bytes.begin() + static_cast<std::ptrdiff_t>(first * 2048)));
    }
    // As a disc image: one Mode 1 track.
    auto disc = open_packed_image(file);
    ASSERT_TRUE(disc.ok());
    EXPECT_EQ(disc.value()->layout().tracks.size(), 1U);
    EXPECT_EQ(disc.value()->layout().end(), 301);
}

/// Gives the options of one format.
PackOptions pack(PackedFormat format, u8 cso_version = 1, u32 block = 2048) {
    PackOptions o;
    o.format = format;
    o.cso_version = cso_version;
    o.block_bytes = block;
    return o;
}

/// Tells if the build has the compression library that a format needs to write.
bool available(PackedFormat format) {
    switch (format) {
        case PackedFormat::bzip2: return detail::have_bzip2();
        case PackedFormat::zso: return true;
        default: return detail::have_zlib();
    }
}

/// Gives the formats and options of the round trip that the build can write.
std::vector<PackOptions> pack_cases() {
    std::vector<PackOptions> all{pack(PackedFormat::cso),           pack(PackedFormat::cso, 2),
                                 pack(PackedFormat::cso, 1, 16384), pack(PackedFormat::zso),
                                 pack(PackedFormat::dax),           pack(PackedFormat::gzip),
                                 pack(PackedFormat::bzip2),         pack(PackedFormat::zip)};
    std::erase_if(all, [](const PackOptions& o) { return !available(o.format); });
    return all;
}

INSTANTIATE_TEST_SUITE_P(Formats, PackRoundTrip, ::testing::ValuesIn(pack_cases()));

/// Reads the last block of an image whose size is not a multiple of the block size.
TEST(PackedImage, ReadsTheLastBlockOfASizeThatIsNotAMultiple) {
    Folder folder("dc_packed_odd");
    auto bytes = image_bytes(20);
    bytes.resize(bytes.size() - 1000);  // Not a multiple of 2048 or of the CSO block.
    // A ByteSource in memory with the exact size: MemorySource rounds up, so write the bytes as a ZIP of a file
    // through a gzip stream and read them back.
    MemorySource source(bytes, 8);
    for (PackedFormat f : {PackedFormat::cso, PackedFormat::zso, PackedFormat::gzip, PackedFormat::bzip2,
                           PackedFormat::zip, PackedFormat::dax}) {
        if (!available(f)) {
            continue;
        }
        const auto file = folder / (std::string("odd.") + to_string(f));
        ASSERT_TRUE(write_packed_image(file, source, pack(f)).ok()) << to_string(f);
        auto opened = open_packed_source(file);
        ASSERT_TRUE(opened.ok()) << to_string(f) << ": " << opened.error().message;
        EXPECT_EQ(packed_info(*opened.value())->size, bytes.size()) << to_string(f);
        EXPECT_EQ(opened.value()->block_size(), 512U) << to_string(f);
        EXPECT_EQ(read_all(*opened.value(), bytes.size()), bytes) << to_string(f);
    }
}

/// Reads a gzip file with more than one member and a bzip2 file with more than one stream.
TEST(PackedImage, ReadsMultiMemberGzipAndMultiStreamBzip2) {
    Folder folder("dc_packed_multi");
    const auto a = image_bytes(17, 1);
    const auto b = image_bytes(23, 2);
    for (PackedFormat f : {PackedFormat::gzip, PackedFormat::bzip2}) {
        if (!available(f)) {
            continue;
        }
        MemorySource sa(a, kUserSectorBytes);
        MemorySource sb(b, kUserSectorBytes);
        ASSERT_TRUE(write_packed_image(folder / "a", sa, pack(f)).ok());
        ASSERT_TRUE(write_packed_image(folder / "b", sb, pack(f)).ok());
        std::vector<u8> joined;
        for (const char* n : {"a", "b"}) {
            std::ifstream in(folder / n, std::ios::binary);
            joined.insert(joined.end(), std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        }
        write_file(folder / "joined", joined);
        auto opened = open_packed_source(folder / "joined");
        ASSERT_TRUE(opened.ok()) << opened.error().message;
        std::vector<u8> both = a;
        both.insert(both.end(), b.begin(), b.end());
        EXPECT_EQ(read_all(*opened.value(), both.size()), both) << to_string(f);
    }
}

/// Reads gzip blocks in a random order through the access points.
TEST(PackedImage, GzipAccessPointsGiveRandomReads) {
    Folder folder("dc_packed_points");
    // 24 MiB: three access points of 8 MiB.
    const auto bytes = image_bytes(12 * 1024, 9);
    MemorySource source(bytes, kUserSectorBytes);
    ASSERT_TRUE(write_packed_image(folder / "big.gz", source, pack(PackedFormat::gzip)).ok());
    auto opened = open_packed_source(folder / "big.gz");
    ASSERT_TRUE(opened.ok());
    auto& s = *opened.value();
    for (u64 first : {u64{12000}, u64{10}, u64{8191}, u64{4096}, u64{4095}, u64{100}}) {
        std::vector<u8> part(4 * kUserSectorBytes);
        ASSERT_TRUE(s.read(first, 4, part).ok());
        EXPECT_TRUE(std::equal(part.begin(), part.end(), bytes.begin() + static_cast<std::ptrdiff_t>(first * 2048)))
            << first;
    }
}

/// Selects the image entry in a ZIP archive that holds other files.
TEST(PackedImage, FindsTheImageInAZipWithOtherFiles) {
    Folder folder("dc_packed_zip_pick");
    const auto bytes = image_bytes(40);
    MemorySource source(bytes, kUserSectorBytes);
    PackOptions o = pack(PackedFormat::zip);
    o.inner_name = "game.iso";
    ASSERT_TRUE(write_packed_image(folder / "a.zip", source, o).ok());
    auto opened = open_packed_source(folder / "a.zip");
    ASSERT_TRUE(opened.ok());
    EXPECT_EQ(packed_info(*opened.value())->inner_name, std::filesystem::path("game.iso"));
}

/// Opens raw 2352-byte sectors as one track of the mode of the first sector.
TEST(PackedImage, ReadsARawCdImageAsATrackOfItsMode) {
    Folder folder("dc_packed_raw");
    std::vector<u8> raw(30 * kRawSectorBytes);
    std::array<u8, kUserSectorBytes> user{};
    for (u32 s = 0; s < 30; ++s) {
        user.fill(static_cast<u8>(s));
        encode_mode1_sector(s, user, std::span<u8, kRawSectorBytes>(raw.data() + s * kRawSectorBytes, kRawSectorBytes));
    }
    MemorySource source(raw, kRawSectorBytes);
    ASSERT_TRUE(write_packed_image(folder / "raw.bin.gz", source, pack(PackedFormat::gzip)).ok());
    auto disc = open_packed_image(folder / "raw.bin.gz");
    ASSERT_TRUE(disc.ok());
    ASSERT_EQ(disc.value()->layout().end(), 30);
    EXPECT_EQ(disc.value()->layout().tracks[0].mode, TrackMode::mode1);
    std::vector<u8> back(kRawSectorBytes);
    ASSERT_TRUE(disc.value()->read_raw(7, 1, back).ok());
    EXPECT_TRUE(std::equal(back.begin(), back.end(), raw.begin() + 7 * kRawSectorBytes));
}

/// Refuses damaged and cut files without a crash.
TEST(PackedImage, RejectsDamagedFiles) {
    Folder folder("dc_packed_damage");
    const auto bytes = image_bytes(50);
    MemorySource source(bytes, kUserSectorBytes);
    std::mt19937 random(11);
    for (PackedFormat f : {PackedFormat::cso, PackedFormat::zso, PackedFormat::dax, PackedFormat::gzip,
                           PackedFormat::bzip2, PackedFormat::zip}) {
        if (!available(f)) {
            continue;
        }
        const auto file = folder / "d";
        auto w = write_packed_image(file, source, pack(f));
        ASSERT_TRUE(w.ok()) << to_string(f) << ": " << w.error().message;
        std::ifstream in(file, std::ios::binary);
        std::vector<u8> good((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        in.close();
        // Damage at random places; the reader must give an error or bytes, never crash.
        for (int i = 0; i < 30; ++i) {
            auto bad = good;
            for (int k = 0; k < 4; ++k) {
                bad[random() % bad.size()] ^= static_cast<u8>(1U + random() % 255);
            }
            if (i % 5 == 0) {
                bad.resize(random() % bad.size());
            }
            write_file(file, bad);
            auto opened = open_packed_source(file);
            if (opened.ok()) {
                std::vector<u8> out(static_cast<usize>(opened.value()->block_size()));
                for (u64 b = 0; b < opened.value()->block_count(); ++b) {
                    (void)opened.value()->read(b, 1, out);
                }
            }
        }
    }
}

/// Writes the data track of a disc image as a CSO file.
TEST(PackedImage, WritesTheFirstDataTrackOfADiscImage) {
    Folder folder("dc_packed_disc");
    const auto bytes = image_bytes(64);
    write_file(folder / "in.iso", bytes);
    auto disc = open_disc_image(folder / "in.iso");
    ASSERT_TRUE(disc.ok());
    ASSERT_TRUE(write_packed_image(folder / "out.cso", *disc.value(), pack(PackedFormat::cso)).ok());
    auto back = open_packed_source(folder / "out.cso");
    ASSERT_TRUE(back.ok());
    EXPECT_EQ(read_all(*back.value(), bytes.size()), bytes);
}

/// Finds the compressed and virtual disk formats by their signature and opens them as disc images.
TEST(PackedImage, OpenDiscImageKnowsTheNewFormatsWithoutTheirExtensions) {
    Folder folder("dc_packed_detect");
    const auto bytes = image_bytes(64);
    MemorySource source(bytes, kUserSectorBytes);
    struct Case {
        const char* name;
        PackedFormat packed;
        VirtualDiskFormat disk;
        ImageFormat expected;
    };
    const std::array<Case, 6> cases{{
        {"a.bin", PackedFormat::cso, VirtualDiskFormat::unknown, ImageFormat::cso},
        {"b.bin", PackedFormat::gzip, VirtualDiskFormat::unknown, ImageFormat::gzip},
        {"c.bin", PackedFormat::bzip2, VirtualDiskFormat::unknown, ImageFormat::bzip2},
        {"d.bin", PackedFormat::unknown, VirtualDiskFormat::vhd, ImageFormat::vhd},
        {"e.bin", PackedFormat::unknown, VirtualDiskFormat::vdi, ImageFormat::vdi},
        {"f.bin", PackedFormat::unknown, VirtualDiskFormat::qcow2, ImageFormat::qcow},
    }};
    for (const auto& c : cases) {
        const auto file = folder / c.name;
        if (c.packed != PackedFormat::unknown && !available(c.packed)) {
            continue;
        }
        if (c.packed != PackedFormat::unknown) {
            ASSERT_TRUE(write_packed_image(file, source, pack(c.packed)).ok()) << c.name;
        } else {
            VirtualDiskOptions options;
            options.format = c.disk;
            ASSERT_TRUE(write_virtual_disk(file, source, options).ok()) << c.name;
        }
        EXPECT_EQ(detect_image_format(file), c.expected) << c.name;
        auto disc = open_disc_image(file);
        ASSERT_TRUE(disc.ok()) << c.name;
        auto track = disc.value()->track_source(0);
        ASSERT_TRUE(track.ok()) << c.name;
        EXPECT_EQ(read_all(*track.value(), bytes.size()), bytes) << c.name;
    }
}

/// Refuses a write of a format without a writer, and a bad block size.
TEST(PackedImage, RefusesFormatsWithoutAWriter) {
    Folder folder("dc_packed_refuse");
    MemorySource source(image_bytes(4), kUserSectorBytes);
    EXPECT_EQ(write_packed_image(folder / "x.jso", source, pack(PackedFormat::jso)).error().code,
              ErrorCode::invalid_argument);
    EXPECT_EQ(write_packed_image(folder / "x.cso", source, pack(PackedFormat::cso, 1, 3000)).error().code,
              ErrorCode::invalid_argument);
    EXPECT_FALSE(std::filesystem::exists(folder / "x.cso"));
    EXPECT_FALSE(std::filesystem::exists(folder / "x.cso.part"));
}

/// Writes a JSO file by hand from its documented header: blocks of 2048 bytes, LZO and plain blocks.
TEST(PackedImage, ReadsAHandMadeJso) {
    Folder folder("dc_packed_jso");
    std::vector<u8> block0(2048, 'Q');
    std::vector<u8> block1(2048);
    std::mt19937 random(5);
    for (auto& b : block1) {
        b = static_cast<u8>(random());
    }
    // LZO for block 0: 4 literals "QQQQ", then one long match at distance 4 of 2044 bytes (001LLLLL with L = 0:
    // 31 + 255 * n + b + 2 = 2044), then the end.
    std::vector<u8> lzo{21, 'Q', 'Q', 'Q', 'Q', 0x20};
    usize left = 2044 - 2 - 31;
    while (left > 255) {
        lzo.push_back(0);
        left -= 255;
    }
    lzo.push_back(static_cast<u8>(left));
    lzo.push_back(static_cast<u8>((4 - 1) << 2));
    lzo.push_back(0);
    lzo.insert(lzo.end(), {0x11, 0, 0});
    std::vector<u8> file(48);
    std::memcpy(file.data(), "JISO", 4);
    file[4] = 3;
    file[5] = 1;
    file[6] = 0x00;
    file[7] = 0x08;  // 2048
    file[10] = 0;    // LZO
    const u32 size = 4096;
    std::memcpy(&file[12], &size, 4);
    file[32] = 48;
    const u32 i0 = 48 + 12;
    const u32 i1 = i0 + static_cast<u32>(lzo.size());
    const u32 i2 = i1 + 2048;
    for (u32 v : {i0, i1, i2}) {
        file.push_back(static_cast<u8>(v));
        file.push_back(static_cast<u8>(v >> 8U));
        file.push_back(static_cast<u8>(v >> 16U));
        file.push_back(static_cast<u8>(v >> 24U));
    }
    file.insert(file.end(), lzo.begin(), lzo.end());
    file.insert(file.end(), block1.begin(), block1.end());
    write_file(folder / "x.jso", file);
    EXPECT_EQ(detect_packed_format(folder / "x.jso"), PackedFormat::jso);
    auto opened = open_packed_source(folder / "x.jso");
    ASSERT_TRUE(opened.ok()) << opened.error().message;
    auto all = read_all(*opened.value(), 4096);
    EXPECT_TRUE(std::equal(block0.begin(), block0.end(), all.begin()));
    EXPECT_TRUE(std::equal(block1.begin(), block1.end(), all.begin() + 2048));
}

/// Writes an ISZ file by hand from the ISZ specification: zlib, data and zero chunks, a 3-byte chunk table.
TEST(PackedImage, ReadsAHandMadeIsz) {
    Folder folder("dc_packed_isz");
    const auto bytes = image_bytes(8);  // Sectors 3, 4 are zeros.
    const u32 chunk = 4096;             // Two sectors in each chunk.
    std::vector<std::vector<u8>> stored;
    std::vector<u32> flags;
    for (usize c = 0; c < 4; ++c) {
        const std::span<const u8> part(bytes.data() + c * chunk, chunk);
        if (std::all_of(part.begin(), part.end(), [](u8 b) { return b == 0; })) {
            stored.emplace_back();
            flags.push_back(0);
        } else if (c == 1) {
            stored.emplace_back(part.begin(), part.end());
            flags.push_back(1);
        } else {
            auto z = detail::deflate_block(part, detail::DeflateWrap::zlib, 9);
            ASSERT_TRUE(z.ok());
            stored.push_back(z.value());
            flags.push_back(2);
        }
    }
    std::vector<u8> file(48);
    std::memcpy(file.data(), "IsZ!", 4);
    file[4] = 48;
    file[5] = 1;
    const auto put = [&](usize at, u64 v, usize n) {
        for (usize i = 0; i < n; ++i) {
            file[at + i] = static_cast<u8>(v >> (8 * i));
        }
    };
    put(10, 2048, 2);
    put(12, 8, 4);
    put(25, 4, 4);
    put(29, chunk, 4);
    file[33] = 3;
    put(35, 48, 4);
    put(43, 48 + 4 * 3, 4);
    static constexpr std::array<u8, 4> kCode{0xB6, 0x8C, 0xA5, 0xDE};
    std::vector<u8> table;
    for (usize c = 0; c < 4; ++c) {
        const u32 v = (flags[c] << 22U) | static_cast<u32>(stored[c].size());
        table.push_back(static_cast<u8>(v));
        table.push_back(static_cast<u8>(v >> 8U));
        table.push_back(static_cast<u8>(v >> 16U));
    }
    for (usize i = 0; i < table.size(); ++i) {
        table[i] ^= kCode[i % 4];
    }
    file.insert(file.end(), table.begin(), table.end());
    for (const auto& s : stored) {
        file.insert(file.end(), s.begin(), s.end());
    }
    write_file(folder / "x.isz", file);
    auto opened = open_packed_source(folder / "x.isz");
    ASSERT_TRUE(opened.ok()) << opened.error().message;
    EXPECT_EQ(read_all(*opened.value(), bytes.size()), bytes);
    // A password gives unsupported.
    file[16] = 2;
    write_file(folder / "x.isz", file);
    EXPECT_EQ(open_packed_source(folder / "x.isz").error().code, ErrorCode::unsupported);
}

}  // namespace
}  // namespace dc::fs
