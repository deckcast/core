// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/recover.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs {
namespace {

/// Bytes that the tests build a file from.
using Bytes = std::vector<u8>;

/// Appends text.
void put(Bytes& b, std::string_view text) {
    b.insert(b.end(), text.begin(), text.end());
}

/// Appends a big-endian u16.
void be16(Bytes& b, u32 v) {
    b.push_back(static_cast<u8>(v >> 8U));
    b.push_back(static_cast<u8>(v));
}

/// Appends a big-endian u32.
void be32(Bytes& b, u32 v) {
    be16(b, v >> 16U);
    be16(b, v & 0xFFFFU);
}

/// Appends a little-endian u16.
void le16(Bytes& b, u32 v) {
    b.push_back(static_cast<u8>(v));
    b.push_back(static_cast<u8>(v >> 8U));
}

/// Appends a little-endian u32.
void le32(Bytes& b, u32 v) {
    le16(b, v & 0xFFFFU);
    le16(b, v >> 16U);
}

/// Appends count bytes of a pattern that has no FFh byte, so that it cannot look like a JPEG marker.
void filler(Bytes& b, usize count, u32 seed) {
    u32 x = seed * 2654435761U + 1;
    for (usize i = 0; i < count; ++i) {
        x = x * 1664525U + 1013904223U;
        b.push_back(static_cast<u8>((x >> 24U) % 0xFE));
    }
}

/// A JPEG file: SOI, APP0, DQT, SOF0, SOS, entropy-coded data with a stuffed FF00 byte and a restart marker, EOI.
Bytes jpeg() {
    Bytes b{0xFF, 0xD8};
    for (const u8 m : {u8{0xE0}, u8{0xDB}, u8{0xC0}}) {
        b.push_back(0xFF);
        b.push_back(m);
        be16(b, 18);
        filler(b, 16, m);
    }
    b.push_back(0xFF);
    b.push_back(0xDA);
    be16(b, 8);
    filler(b, 6, 1);
    filler(b, 3000, 2);
    b.push_back(0xFF);
    b.push_back(0x00);
    filler(b, 700, 3);
    b.push_back(0xFF);
    b.push_back(0xD3);
    filler(b, 900, 4);
    b.push_back(0xFF);
    b.push_back(0xD9);
    return b;
}

/// A PNG file: the signature, IHDR, two IDAT chunks and IEND. The CRCs are not checked by the search.
Bytes png() {
    Bytes b;
    put(b, "\x89PNG\r\n\x1A\n");
    for (const auto& [type, size] :
         std::vector<std::pair<std::string, u32>>{{"IHDR", 13}, {"IDAT", 5000}, {"IDAT", 2000}, {"IEND", 0}}) {
        be32(b, size);
        put(b, type);
        filler(b, size, size);
        be32(b, 0x12345678);
    }
    return b;
}

/// A GIF89a file with a global color table, a graphic control extension, one image and the trailer.
Bytes gif() {
    Bytes b;
    put(b, "GIF89a");
    le16(b, 10);
    le16(b, 10);
    b.push_back(0x81);  // A global color table of 4 colors.
    b.push_back(0);
    b.push_back(0);
    filler(b, 12, 5);
    b.insert(b.end(), {0x21, 0xF9, 4, 0, 0, 0, 0, 0});
    b.push_back(0x2C);
    filler(b, 8, 6);
    b.push_back(0);  // No local color table.
    b.push_back(2);  // The LZW minimum code size.
    for (int i = 0; i < 20; ++i) {
        b.push_back(200);
        filler(b, 200, static_cast<u32>(i));
    }
    b.push_back(0);
    b.push_back(0x3B);
    return b;
}

/// A WAV file of 8000 bytes of audio.
Bytes wav() {
    Bytes b;
    put(b, "RIFF");
    le32(b, 4 + 24 + 8 + 8000);
    put(b, "WAVEfmt ");
    le32(b, 16);
    filler(b, 16, 7);
    put(b, "data");
    le32(b, 8000);
    filler(b, 8000, 8);
    return b;
}

/// An MP4 file: ftyp, moov and mdat boxes. A free box with a 64-bit size is in the middle.
Bytes mp4() {
    Bytes b;
    be32(b, 20);
    put(b, "ftypisom");
    be32(b, 0x200);
    put(b, "isom");
    be32(b, 1000);
    put(b, "moov");
    filler(b, 992, 9);
    be32(b, 1);
    put(b, "free");
    be32(b, 0);
    be32(b, 116);
    filler(b, 100, 10);
    be32(b, 9008);
    put(b, "mdat");
    filler(b, 9000, 11);
    return b;
}

/// An MP3 file: an ID3v2.4 tag of 300 bytes, 20 frames of MPEG-1 layer III at 128 kbit/s and 44.1 kHz (417 or 418
/// bytes with padding), and an ID3v1 tag.
Bytes mp3() {
    Bytes b;
    put(b, "ID3");
    b.insert(b.end(), {4, 0, 0, 0, 0, 2, 44});  // 2 * 128 + 44 = 300 bytes.
    filler(b, 300, 12);
    for (int i = 0; i < 20; ++i) {
        const bool padding = i % 3 == 0;
        b.insert(b.end(), {0xFF, 0xFB, static_cast<u8>(0x90 | (padding ? 0x02 : 0x00)), 0x00});
        filler(b, padding ? 414 : 413, static_cast<u32>(i));
    }
    put(b, "TAG");
    filler(b, 125, 13);
    return b;
}

/// Appends an Ogg page with one packet of size bytes and the header type flags.
void ogg_page(Bytes& b, u8 flags, u32 serial, std::string_view packet_start, usize size) {
    put(b, "OggS");
    b.push_back(0);
    b.push_back(flags);
    for (int i = 0; i < 8; ++i) {
        b.push_back(0);
    }
    le32(b, serial);
    le32(b, 0);
    le32(b, 0);  // The CRC, which the search does not check.
    const usize segments = size / 255 + 1;
    b.push_back(static_cast<u8>(segments));
    for (usize i = 0; i + 1 < segments; ++i) {
        b.push_back(255);
    }
    b.push_back(static_cast<u8>(size % 255));
    put(b, packet_start);
    filler(b, size - packet_start.size(), static_cast<u32>(size));
}

/// An Opus file in Ogg pages: the identification header, then three pages, the last with the end-of-stream flag.
Bytes ogg() {
    Bytes b;
    ogg_page(b, 0x02, 77, "OpusHead", 19);
    ogg_page(b, 0x00, 77, "OpusTags", 600);
    ogg_page(b, 0x00, 77, "", 3000);
    ogg_page(b, 0x04, 77, "", 900);
    return b;
}

/// A ZIP file with two stored entries ("[Content_Types].xml" and "word/document.xml"), so a Word document.
Bytes docx() {
    Bytes b;
    std::vector<std::pair<std::string, u32>> files{{"[Content_Types].xml", 0}, {"word/document.xml", 0}};
    for (auto& [name, offset] : files) {
        offset = static_cast<u32>(b.size());
        put(b, "PK\x03\x04");
        le16(b, 20);
        le16(b, 0);
        le16(b, 0);  // Stored.
        le32(b, 0);
        le32(b, 0);  // The CRC.
        le32(b, 1500);
        le32(b, 1500);
        le16(b, static_cast<u32>(name.size()));
        le16(b, 0);
        put(b, name);
        filler(b, 1500, offset);
    }
    const auto central = static_cast<u32>(b.size());
    for (const auto& [name, offset] : files) {
        put(b, "PK\x01\x02");
        le16(b, 20);
        le16(b, 20);
        le16(b, 0);
        le16(b, 0);
        le32(b, 0);
        le32(b, 0);
        le32(b, 1500);
        le32(b, 1500);
        le16(b, static_cast<u32>(name.size()));
        le16(b, 0);
        le16(b, 0);
        le16(b, 0);
        le16(b, 0);
        le32(b, 0);
        le32(b, offset);
        put(b, name);
    }
    const auto size = static_cast<u32>(b.size()) - central;
    put(b, "PK\x05\x06");
    le32(b, 0);
    le16(b, 2);
    le16(b, 2);
    le32(b, size);
    le32(b, central);
    le16(b, 0);
    return b;
}

/// A PDF file with an incremental update: two "%%EOF" lines; the file ends after the second one.
Bytes pdf() {
    Bytes b;
    put(b, "%PDF-1.7\n");
    filler(b, 3000, 14);
    put(b, "\n%%EOF\n");
    filler(b, 1200, 15);
    put(b, "\n%%EOF\r\n");
    return b;
}

/// A 7z file: the start header with the place and the size of the next header.
Bytes sevenzip() {
    Bytes b;
    put(b, std::string_view("7z\xBC\xAF\x27\x1C\x00\x04", 8));
    le32(b, 0);  // The CRC of the start header.
    le32(b, 4000);
    le32(b, 0);
    le32(b, 100);
    le32(b, 0);
    le32(b, 0);
    filler(b, 4100, 16);
    return b;
}

/// Puts files at aligned offsets in a source of junk bytes, with gaps between them. Gives the source and the offset
/// of each file.
std::pair<Bytes, std::map<std::string, std::pair<usize, Bytes>>> layout(
    const std::vector<std::pair<std::string, Bytes>>& files) {
    Bytes source;
    std::map<std::string, std::pair<usize, Bytes>> placed;
    filler(source, 4096, 99);
    for (const auto& [name, data] : files) {
        source.resize((source.size() + 511) / 512 * 512, 0);
        placed[name] = {source.size(), data};
        source.insert(source.end(), data.begin(), data.end());
        filler(source, 1500, static_cast<u32>(source.size()));
    }
    source.resize((source.size() + 511) / 512 * 512 + 4096, 0);
    return {source, placed};
}

/// Reads all of a recovered file.
Bytes read_item(BlockSource& source, const RecoveredFile& item) {
    Bytes out(static_cast<usize>(item.entry.size));
    auto n = read_recovered(source, item, 0, out);
    EXPECT_TRUE(n.ok() && n.value() == out.size()) << item.path;
    return out;
}

/// Finds each format by its header, with its exact length, its extension and its confidence.
TEST(LostFiles, FindsFilesByTheirHeaders) {
    const auto [bytes, placed] = layout({{"jpg", jpeg()},
                                         {"png", png()},
                                         {"gif", gif()},
                                         {"wav", wav()},
                                         {"mp4", mp4()},
                                         {"mp3", mp3()},
                                         {"opus", ogg()},
                                         {"docx", docx()},
                                         {"pdf", pdf()},
                                         {"7z", sevenzip()}});
    MemorySource source(bytes, 512);
    auto found = find_lost_files(source, {{0, bytes.size()}});
    ASSERT_TRUE(found.ok()) << found.error().message;
    std::map<std::string, RecoveredFile> by_extension;
    for (const auto& item : found.value()) {
        EXPECT_EQ(item.kind, RecoveredKind::lost);
        const auto dot = item.entry.name.rfind('.');
        by_extension[item.entry.name.substr(dot + 1)] = item;
    }
    ASSERT_EQ(by_extension.size(), placed.size());
    for (const auto& [extension, where] : placed) {
        ASSERT_TRUE(by_extension.count(extension)) << extension;
        const auto& item = by_extension[extension];
        EXPECT_EQ(item.entry.extents.front().block, where.first) << extension;
        EXPECT_EQ(read_item(source, item), where.second) << extension;
        EXPECT_EQ(item.confidence, extension == "pdf" ? Confidence::medium : Confidence::high) << extension;
    }
    char name[32];
    std::snprintf(name, sizeof(name), "lost_%08zx.jpg", placed.at("jpg").first);
    EXPECT_EQ(by_extension["jpg"].entry.name, name);
    EXPECT_EQ(by_extension["jpg"].path, std::string("/") + name);
}

/// The ranges are one stream: a file goes on across a used part that the ranges leave out.
TEST(LostFiles, JoinsRangesAroundUsedClusters) {
    const Bytes file = jpeg();
    Bytes bytes(1024, 0);
    bytes.insert(bytes.end(), file.begin(), file.begin() + 2048);
    filler(bytes, 4096, 17);  // A used part.
    bytes.insert(bytes.end(), file.begin() + 2048, file.end());
    bytes.resize((bytes.size() + 511) / 512 * 512 + 1024, 0);
    MemorySource source(bytes, 512);
    const std::vector<Extent> free{{0, 1024 + 2048}, {1024 + 2048 + 4096, bytes.size() - (1024 + 2048 + 4096)}};
    auto found = find_lost_files(source, free);
    ASSERT_TRUE(found.ok()) << found.error().message;
    ASSERT_EQ(found.value().size(), 1U);
    const auto& item = found.value()[0];
    ASSERT_EQ(item.entry.extents.size(), 2U);
    EXPECT_EQ(item.entry.extents[0].block, 1024U);
    EXPECT_EQ(item.entry.extents[1].block, 1024U + 2048U + 4096U);
    EXPECT_EQ(read_item(source, item), file);
}

/// A FLAC file ends at the next header or a sector of zeros, with a low confidence; truncated files, false headers
/// and an alignment that is not a power of two give nothing or an error.
TEST(LostFiles, GuessesOpenEndsAndRefusesBadHeaders) {
    Bytes flac;
    put(flac, "fLaC");
    be32(flac, 0x80000022);  // The last metadata block: STREAMINFO of 34 bytes.
    filler(flac, 34, 18);
    for (int i = 0; i < 6; ++i) {
        be16(flac, 0xFFF8);
        filler(flac, 700, static_cast<u32>(i));
    }
    Bytes truncated_png = png();
    truncated_png.resize(3000);
    Bytes bad_jpeg{0xFF, 0xD8, 0xFF, 0x12, 0x34};
    const auto [bytes, placed] = layout({{"flac", flac}, {"png", truncated_png}, {"jpg", bad_jpeg}});
    Bytes padded = bytes;
    MemorySource source(padded, 512);
    auto found = find_lost_files(source, {{0, padded.size()}});
    ASSERT_TRUE(found.ok()) << found.error().message;
    ASSERT_GE(found.value().size(), 1U);
    const auto& item = found.value()[0];
    EXPECT_EQ(item.entry.name.substr(item.entry.name.size() - 5), ".flac");
    EXPECT_EQ(item.confidence, Confidence::low);
    const Bytes got = read_item(source, item);
    ASSERT_GE(got.size(), flac.size());
    EXPECT_TRUE(std::equal(flac.begin(), flac.end(), got.begin()));
    for (const auto& other : found.value()) {
        EXPECT_EQ(other.entry.name.find(".jpg"), std::string::npos);
    }
    EXPECT_FALSE(find_lost_files(source, {{0, padded.size()}}, LostFileOptions{300}).ok());
}

/// Random bytes with headers at random sectors, and files with random damage, do not crash the search or make it
/// loop, and each item stays inside the source.
TEST(LostFiles, SurvivesRandomData) {
    std::vector<Bytes> files{jpeg(), png(), gif(), wav(), mp4(), mp3(), ogg(), docx(), pdf(), sevenzip()};
    u32 x = 2026;
    for (int round = 0; round < 40; ++round) {
        Bytes bytes;
        filler(bytes, 256 * 1024, static_cast<u32>(round));
        for (int k = 0; k < 30; ++k) {
            x = x * 1664525U + 1013904223U;
            const auto& f = files[(x >> 8U) % files.size()];
            const usize at = ((x >> 12U) % (bytes.size() / 512 - 32)) * 512;
            const usize n = std::min<usize>(f.size(), (x >> 4U) % (f.size() + 1));
            std::copy_n(f.begin(), n, bytes.begin() + static_cast<std::ptrdiff_t>(at));
            for (int d = 0; d < 4; ++d) {
                x = x * 1664525U + 1013904223U;
                bytes[at + (x >> 8U) % std::max<usize>(n, 1)] = static_cast<u8>(x >> 24U);
            }
        }
        MemorySource source(bytes, 512);
        auto found = find_lost_files(source, {{0, bytes.size()}});
        ASSERT_TRUE(found.ok());
        for (const auto& item : found.value()) {
            for (const auto& e : item.entry.extents) {
                EXPECT_LE(e.block + e.length, bytes.size());
            }
        }
    }
}

}  // namespace
}  // namespace dc::fs
