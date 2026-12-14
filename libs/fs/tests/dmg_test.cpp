// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/dmg.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <string>
#include <utility>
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

/// Gives the bytes of an ISO-like image of 2048-byte sectors: a pattern, with a run of zero sectors.
std::vector<u8> iso_bytes(usize sectors) {
    std::vector<u8> iso(sectors * kUserSectorBytes);
    u32 x = 12345;
    for (usize i = 0; i < iso.size(); ++i) {
        const usize sector = i / kUserSectorBytes;
        if (sector >= 300 && sector < 900) {
            continue;  // Zeros: a zero chunk.
        }
        x = x * 1103515245U + 12345U;
        iso[i] = sector < 100 ? static_cast<u8>(i % 7) : static_cast<u8>(x >> 24U);
    }
    return iso;
}

/// Writes a big-endian value of n bytes.
void put_be(u8* p, u64 v, usize n) {
    for (usize i = 0; i < n; ++i) {
        p[n - 1 - i] = static_cast<u8>(v >> (8 * i));
    }
}

/// Encodes bytes as base64.
std::string base64(const std::vector<u8>& bytes) {
    static constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (usize i = 0; i < bytes.size(); i += 3) {
        const u32 v = (u32{bytes[i]} << 16U) | (i + 1 < bytes.size() ? u32{bytes[i + 1]} << 8U : 0U) |
                      (i + 2 < bytes.size() ? u32{bytes[i + 2]} : 0U);
        out += kAlphabet[(v >> 18U) & 63U];
        out += kAlphabet[(v >> 12U) & 63U];
        out += i + 1 < bytes.size() ? kAlphabet[(v >> 6U) & 63U] : '=';
        out += i + 2 < bytes.size() ? kAlphabet[v & 63U] : '=';
    }
    return out;
}

/// One chunk of a test table.
struct TestChunk {
    u32 type;     ///< The chunk type.
    u64 sector;   ///< The first sector in the table.
    u64 sectors;  ///< The sectors.
    u64 offset;   ///< The offset from the data offset of the table.
    u64 length;   ///< The stored bytes.
};

/// Gives a "mish" table.
std::vector<u8> mish(u64 first, u64 sectors, u64 data_offset, const std::vector<TestChunk>& chunks) {
    std::vector<u8> t(204 + chunks.size() * 40, 0);
    std::memcpy(t.data(), "mish", 4);
    put_be(&t[4], 1, 4);
    put_be(&t[8], first, 8);
    put_be(&t[16], sectors, 8);
    put_be(&t[24], data_offset, 8);
    put_be(&t[200], chunks.size(), 4);
    for (usize i = 0; i < chunks.size(); ++i) {
        u8* c = &t[204 + i * 40];
        put_be(c, chunks[i].type, 4);
        put_be(c + 8, chunks[i].sector, 8);
        put_be(c + 16, chunks[i].sectors, 8);
        put_be(c + 24, chunks[i].offset, 8);
        put_be(c + 32, chunks[i].length, 8);
    }
    return t;
}

/// The CRC-32 check value and the ADC codes: literals, a 2-byte match and a 3-byte match.
TEST(Dmg, Crc32AndAdc) {
    const std::string check = "123456789";
    EXPECT_EQ(crc32_of(std::span<const u8>(reinterpret_cast<const u8*>(check.data()), check.size())), 0xCBF43926U);

    const std::vector<u8> adc{0x83, 'A', 'B', 'C', 'D', 0x00, 0x03, 0x41, 0x00, 0x06};
    std::vector<u8> out(12);
    auto n = adc_decompress(adc, out);
    ASSERT_TRUE(n.ok()) << n.error().message;
    EXPECT_EQ(n.value(), 12U);
    EXPECT_EQ(std::string(out.begin(), out.end()), "ABCDABCABCDA");
    // A match before the start, a short buffer and a cut code are damaged data.
    EXPECT_FALSE(adc_decompress(std::vector<u8>{0x00, 0x00}, out).ok());
    std::vector<u8> small(3);
    EXPECT_FALSE(adc_decompress(adc, small).ok());
    EXPECT_FALSE(adc_decompress(std::vector<u8>{0x83, 'A'}, out).ok());
}

/// Writes an ISO file as a DMG file (raw, zlib, bzip2, LZFSE and LZMA) and reads it back, as sectors and as a disc
/// image.
TEST(Dmg, WritesAndReads) {
    const Folder folder("dc_dmg_write");
    const auto iso = iso_bytes(1500);
    write_file(folder / "in.iso", iso);
    auto image = open_disc_image(folder / "in.iso");
    ASSERT_TRUE(image.ok());
    const std::array<std::pair<DmgCompression, const char*>, 5> kinds{{{DmgCompression::raw, "raw.dmg"},
                                                                       {DmgCompression::zlib, "zlib.dmg"},
                                                                       {DmgCompression::bzip2, "bzip2.dmg"},
                                                                       {DmgCompression::lzfse, "lzfse.dmg"},
                                                                       {DmgCompression::lzma, "lzma.dmg"}}};
    for (const auto& [compression, name] : kinds) {
        const auto dmg = folder / name;
        DmgOptions options;
        options.compression = compression;
        options.chunk_sectors = 256;  // 128 KiB, so the run of zero sectors has whole zero chunks.
        std::vector<f64> steps;
        auto written = write_dmg(dmg, *image.value(), options, [&steps](f64 f) { steps.push_back(f); });
        if (!dmg_compression_available(compression)) {
            ASSERT_FALSE(written.ok());
            EXPECT_EQ(written.error().code, ErrorCode::unsupported);
            continue;
        }
        ASSERT_TRUE(written.ok()) << written.error().message;
        ASSERT_FALSE(steps.empty());
        EXPECT_DOUBLE_EQ(steps.back(), 1.0);
        EXPECT_EQ(detect_image_format(dmg), ImageFormat::dmg);
        // The zero sectors take no space; each compression makes the pattern of the first 100 sectors smaller.
        EXPECT_LT(std::filesystem::file_size(dmg), iso.size() * 2 / 3);
        if (compression != DmgCompression::raw) {
            EXPECT_LT(std::filesystem::file_size(dmg), std::filesystem::file_size(folder / "raw.dmg"));
        }

        auto source = open_dmg_source(dmg);
        ASSERT_TRUE(source.ok()) << source.error().message;
        EXPECT_EQ(source.value()->block_size(), 512U);
        ASSERT_EQ(source.value()->block_count(), iso.size() / 512);
        std::vector<u8> back(iso.size());
        // Reads that start and end inside chunks.
        ASSERT_TRUE(source.value()->read(0, 3, std::span<u8>(back.data(), 3 * 512)).ok());
        ASSERT_TRUE(source.value()
                        ->read(3, static_cast<u32>(iso.size() / 512 - 3),
                               std::span<u8>(back.data() + 3 * 512, iso.size() - 3 * 512))
                        .ok());
        EXPECT_EQ(back, iso);

        auto disc = open_disc_image(dmg);
        ASSERT_TRUE(disc.ok()) << disc.error().message;
        EXPECT_EQ(disc.value()->layout().end(), 1500);
        std::vector<u8> raw(kRawSectorBytes);
        ASSERT_TRUE(disc.value()->read_raw(1234, 1, raw).ok());
        EXPECT_EQ(std::memcmp(raw.data() + 16, iso.data() + 1234 * kUserSectorBytes, kUserSectorBytes), 0);
    }

    // The same image as a Toast file and a CDR file.
    ASSERT_TRUE(write_user_data_image(folder / "copy.toast", *image.value()).ok());
    EXPECT_EQ(detect_image_format(folder / "copy.toast"), ImageFormat::toast);
    auto toast = open_disc_image(folder / "copy.toast");
    ASSERT_TRUE(toast.ok());
    EXPECT_EQ(toast.value()->layout().end(), 1500);
    std::ifstream in(folder / "copy.toast", std::ios::binary);
    const std::vector<u8> copy((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT_EQ(copy, iso);
    EXPECT_EQ(detect_image_format(folder / "x.cdr"), ImageFormat::cdr);
}

/// Reads a DMG file with two tables, raw, ADC, zero and free chunks, and a sector that no chunk holds.
TEST(Dmg, ReadsTablesAndAdc) {
    const Folder folder("dc_dmg_tables");
    std::vector<u8> file;
    // Table 1: sectors 0 and 1 raw (A5h), sector 2 ADC (a literal "Hi" and zeros made by a match), sectors 3 to 4
    // free. Table 2 starts at sector 6: sector 6 zero, sector 7 raw (3Ch). Sector 5 is in no chunk.
    std::vector<u8> raw1(1024, 0xA5);
    file.insert(file.end(), raw1.begin(), raw1.end());
    std::vector<u8> adc{0x80, 'H', 0x81, 'i', 0x00};  // "H", then "i" and 0: then copy the 0 byte many times.
    for (int i = 0; i < 28; ++i) {
        adc.push_back(0x3C);  // A 2-byte match of 18 bytes at distance 1.
        adc.push_back(0x00);
    }
    std::vector<u8> expanded(512, 0);
    expanded[0] = 'H';
    expanded[1] = 'i';
    const usize adc_at = file.size();
    file.insert(file.end(), adc.begin(), adc.end());
    std::vector<u8> raw2(512, 0x3C);
    const usize raw2_at = file.size();
    file.insert(file.end(), raw2.begin(), raw2.end());
    const usize data_end = file.size();

    // 3 + 1 + 28 matches of 18 bytes = 2 + 1 + 504 = 507 bytes; the rest of the sector is zeros already.
    const auto table1 = mish(0, 5, 0,
                             {{kDmgRaw, 0, 2, 0, 1024},
                              {kDmgAdc, 2, 1, adc_at, adc.size()},
                              {kDmgFree, 3, 2, 0, 0},
                              {kDmgTerminator, 5, 0, 0, 0}});
    const auto table2 = mish(6, 2, raw2_at, {{kDmgZero, 0, 1, 0, 0}, {kDmgRaw, 1, 1, 0, 512}});
    const std::string xml =
        "<plist><dict><key>resource-fork</key><dict><key>blkx</key><array>"
        "<dict><key>Data</key><data>" +
        base64(table1) + "</data></dict><dict><key>Data</key><data>\n\t" + base64(table2) +
        "\n</data></dict></array></dict></dict></plist>";
    file.insert(file.end(), xml.begin(), xml.end());
    std::vector<u8> koly(512, 0);
    std::memcpy(koly.data(), "koly", 4);
    put_be(&koly[216], data_end, 8);
    put_be(&koly[224], xml.size(), 8);
    put_be(&koly[492], 8, 8);
    file.insert(file.end(), koly.begin(), koly.end());
    write_file(folder / "two.dmg", file);

    auto source = open_dmg_source(folder / "two.dmg");
    ASSERT_TRUE(source.ok()) << source.error().message;
    ASSERT_EQ(source.value()->block_count(), 8U);
    std::vector<u8> all(8 * 512);
    ASSERT_TRUE(source.value()->read(0, 8, all).ok());
    EXPECT_EQ(std::vector<u8>(all.begin(), all.begin() + 1024), raw1);
    const std::vector<u8> sector2(all.begin() + 1024, all.begin() + 1536);
    EXPECT_EQ(sector2[0], 'H');
    EXPECT_EQ(sector2[1], 'i');
    EXPECT_TRUE(std::all_of(sector2.begin() + 2, sector2.end(), [](u8 b) { return b == 0; }));
    EXPECT_TRUE(std::all_of(all.begin() + 1536, all.begin() + 7 * 512, [](u8 b) { return b == 0; }));
    EXPECT_EQ(std::vector<u8>(all.begin() + 7 * 512, all.end()), raw2);
}

/// Gives a DMG file with one table of one chunk of a type, stored as the bytes, for one 512-byte sector.
std::vector<u8> one_chunk_dmg(u32 type, const std::vector<u8>& stored) {
    std::vector<u8> file(stored);
    const auto table = mish(0, 1, 0, {{type, 0, 1, 0, stored.size()}, {kDmgTerminator, 1, 0, 0, 0}});
    const std::string xml =
        "<plist><dict><key>resource-fork</key><dict><key>blkx</key><array><dict><key>Data</key>"
        "<data>" +
        base64(table) + "</data></dict></array></dict></dict></plist>";
    file.insert(file.end(), xml.begin(), xml.end());
    std::vector<u8> koly(512, 0);
    std::memcpy(koly.data(), "koly", 4);
    put_be(&koly[216], stored.size(), 8);
    put_be(&koly[224], xml.size(), 8);
    put_be(&koly[492], 1, 8);
    file.insert(file.end(), koly.begin(), koly.end());
    return file;
}

/// A damaged bzip2, LZFSE or LZMA chunk gives parse, or unsupported in a build without its library. A chunk of
/// an unknown type gives unsupported.
TEST(Dmg, DamagedChunks) {
    const Folder folder("dc_dmg_damaged");
    const std::vector<u8> junk(64, 0x5A);
    const std::array<std::pair<u32, DmgCompression>, 3> kinds{
        {{kDmgBzip2, DmgCompression::bzip2}, {kDmgLzfse, DmgCompression::lzfse}, {kDmgLzma, DmgCompression::lzma}}};
    for (const auto& [type, compression] : kinds) {
        write_file(folder / "bad.dmg", one_chunk_dmg(type, junk));
        auto source = open_dmg_source(folder / "bad.dmg");
        ASSERT_TRUE(source.ok()) << source.error().message;
        std::vector<u8> sector(512);
        auto r = source.value()->read(0, 1, sector);
        ASSERT_FALSE(r.ok());
        EXPECT_EQ(r.error().code, dmg_compression_available(compression) ? ErrorCode::parse : ErrorCode::unsupported);
    }
    write_file(folder / "odd.dmg", one_chunk_dmg(0x80000009U, junk));
    auto source = open_dmg_source(folder / "odd.dmg");
    ASSERT_TRUE(source.ok());
    std::vector<u8> sector(512);
    EXPECT_EQ(source.value()->read(0, 1, sector).error().code, ErrorCode::unsupported);
}

/// Refuses a file without a trailer, an encrypted image without its password or with a cipher that Dub does not
/// know, and a missing file.
TEST(Dmg, Refusals) {
    const Folder folder("dc_dmg_refusals");
    write_file(folder / "plain.dmg", std::vector<u8>(4096, 1));
    EXPECT_EQ(open_dmg_source(folder / "plain.dmg").error().code, ErrorCode::parse);
    std::vector<u8> encrypted(4096, 0);
    std::memcpy(encrypted.data(), "encrcdsa", 8);
    write_file(folder / "secret.dmg", encrypted);
    EXPECT_EQ(open_dmg_source(folder / "secret.dmg").error().code,
              dmg_encryption_available() ? ErrorCode::invalid_argument : ErrorCode::unsupported);
    EXPECT_EQ(open_dmg_source(folder / "secret.dmg", {"pw"}).error().code, ErrorCode::unsupported);
    EXPECT_EQ(open_dmg_source(folder / "none.dmg").error().code, ErrorCode::not_found);
    MemorySource odd(std::vector<u8>(300, 0), 100);
    EXPECT_EQ(write_dmg(folder / "odd.dmg", odd).error().code, ErrorCode::invalid_argument);
}

}  // namespace
}  // namespace dc::fs
