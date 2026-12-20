// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/iso_builder.hpp>

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace dc::fs {
namespace {

/// Gives a date with an offset from UTC.
DateTime date(s32 y, s32 mo, s32 d, s32 h, s32 mi, s32 s, s32 offset) {
    return DateTime{y, mo, d, h, mi, s, offset};
}

/// Gives n bytes that count up from a start value.
std::vector<u8> counting(usize n, u8 start = 0) {
    std::vector<u8> v(n);
    for (usize i = 0; i < n; ++i) {
        v[i] = static_cast<u8>(start + i);
    }
    return v;
}

/// Adds a file of counting bytes.
void add_bytes(IsoBuilder& b, std::string_view path, usize n, const DateTime& d, bool hidden = false) {
    ASSERT_TRUE(b.add_file(path, n, d, bytes_reader(counting(n, static_cast<u8>(n))), hidden).ok());
}

/// Builds the volume into memory and gives the bytes.
std::vector<u8> build(IsoBuilder& b, const IsoBuildOptions& options) {
    MemorySink sink(2048);
    auto r = b.build(sink, options);
    EXPECT_TRUE(r.ok()) << (r.ok() ? "" : r.error().message);
    return sink.take();
}

/// Reads all bytes of a file of a volume.
std::vector<u8> read_all(IsoVolume& v, const Entry& e) {
    std::vector<u8> out(static_cast<usize>(e.size));
    auto n = v.read(e, 0, out);
    EXPECT_TRUE(n.ok());
    return out;
}

/// Gives the header of the tests.
VolumeHeader sample_header() {
    VolumeHeader h = default_header("DeckCast Dub 0.2.0", "Photos 2026", date(2026, 12, 12, 3, 20, 0, -480));
    h.system = "WIN32";
    h.volume_set = "Photos 2026";
    h.publisher = "Sydney";
    h.copyright_file = "COPYING.TXT";
    h.created = date(2026, 3, 2, 18, 4, 11, -480);
    h.expires = date(2036, 1, 1, 0, 0, 0, 0);
    return h;
}

/// Checks that the reader gives back each header field, in the Joliet tree and in the ISO 9660 tree.
TEST(IsoBuild, WritesEachHeaderField) {
    IsoBuilder b;
    add_bytes(b, "/COPYING.TXT", 10, date(2026, 1, 1, 0, 0, 0, 0));
    IsoBuildOptions o;
    o.header = sample_header();
    MemorySource source(build(b, o), 2048);
    auto joliet = open_iso9660(source);
    ASSERT_TRUE(joliet.ok()) << joliet.error().message;
    EXPECT_EQ(header_of(joliet.value().info()), o.header);
    EXPECT_TRUE(joliet.value().info().joliet);
    EXPECT_EQ(joliet.value().info().joliet_level, 3);

    IsoOptions plain;
    plain.prefer_joliet = false;
    auto iso = open_iso9660(source, plain);
    ASSERT_TRUE(iso.ok());
    const VolumeInfo& info = iso.value().info();
    EXPECT_EQ(info.label, "PHOTOS_2026");
    EXPECT_EQ(info.preparer, "DECKCAST DUB 0.2.0");
    EXPECT_EQ(info.application, "DECKCAST DUB 0.2.0");
    EXPECT_EQ(info.publisher, "SYDNEY");
    EXPECT_EQ(info.created, o.header.created);
    EXPECT_EQ(info.modified, o.header.modified);
    EXPECT_EQ(info.expires, o.header.expires);
    EXPECT_EQ(info.effective, o.header.effective);
    EXPECT_EQ(info.block_count, source.block_count());
}

/// Checks the defaults of a new volume and of a change to an existing volume.
TEST(IsoBuild, HeaderDefaults) {
    const DateTime now = date(2026, 12, 12, 3, 20, 0, 60);
    const VolumeHeader h = default_header("DeckCast Dub 0.2.0", "BACKUP", now);
    EXPECT_EQ(h.label, "BACKUP");
    EXPECT_EQ(h.preparer, "DeckCast Dub 0.2.0");
    EXPECT_EQ(h.application, "DeckCast Dub 0.2.0");
    EXPECT_EQ(h.created, now);
    EXPECT_EQ(h.modified, now);
    EXPECT_EQ(h.effective, now);
    EXPECT_FALSE(h.expires.valid());

    const DateTime later = date(2027, 1, 2, 3, 4, 5, 0);
    const VolumeHeader u = updated_header(sample_header(), later);
    VolumeHeader expected = sample_header();
    expected.modified = later;
    EXPECT_EQ(u, expected);

    const DateTime clock = now_local();
    EXPECT_TRUE(clock.valid());
    EXPECT_GE(clock.utc_offset_min, -720);
    EXPECT_LE(clock.utc_offset_min, 840);
}

/// Checks the folders, the names, the dates, the hidden flag and the bytes of each file.
TEST(IsoBuild, KeepsNamesDatesAndData) {
    IsoBuilder b;
    const DateTime d1 = date(2026, 2, 11, 9, 30, 15, -480);
    const DateTime d2 = date(1999, 12, 31, 23, 59, 59, 330);
    ASSERT_TRUE(b.add_folder("/Docs", d2).ok());
    add_bytes(b, "/Docs/thesis final version.docx", 5000, d1);
    add_bytes(b, "/Photos/2026/IMG_0412.JPG", 4096, d2);
    add_bytes(b, "/Photos/Ünïcödé 写真.jpg", 1, d1);
    add_bytes(b, "/secret.txt", 0, d1, true);
    IsoBuildOptions o;
    o.header = sample_header();
    MemorySource source(build(b, o), 2048);
    auto v = open_iso9660(source);
    ASSERT_TRUE(v.ok());
    IsoVolume& vol = v.value();

    auto thesis = vol.find("/Docs/thesis final version.docx");
    ASSERT_TRUE(thesis.ok()) << thesis.error().message;
    EXPECT_EQ(thesis.value().modified, d1);
    EXPECT_EQ(read_all(vol, thesis.value()), counting(5000, static_cast<u8>(5000)));
    auto docs = vol.find("/Docs");
    ASSERT_TRUE(docs.ok());
    EXPECT_EQ(docs.value().modified, d2);
    auto photo = vol.find("/Photos/2026/IMG_0412.JPG");
    ASSERT_TRUE(photo.ok());
    EXPECT_EQ(read_all(vol, photo.value()), counting(4096, 0));
    auto uni = vol.find("/Photos/Ünïcödé 写真.jpg");
    ASSERT_TRUE(uni.ok());
    EXPECT_EQ(uni.value().size, 1U);
    auto secret = vol.find("/secret.txt");
    ASSERT_TRUE(secret.ok());
    EXPECT_TRUE(secret.value().hidden);
    EXPECT_EQ(secret.value().size, 0U);

    IsoOptions plain;
    plain.prefer_joliet = false;
    auto iso = open_iso9660(source, plain);
    ASSERT_TRUE(iso.ok());
    auto short_name = iso.value().find("/DOCS/THESIS_FINAL_VERSION.DOCX");
    ASSERT_TRUE(short_name.ok()) << short_name.error().message;
    EXPECT_EQ(read_all(iso.value(), short_name.value()), counting(5000, static_cast<u8>(5000)));

    usize count = 0;
    ASSERT_TRUE(vol.walk([&](const std::string&, const Entry&) {
                       ++count;
                       return true;
                   })
                    .ok());
    EXPECT_EQ(count, 7U);  // Docs, Photos, secret.txt, the thesis, 2026, the Unicode photo and IMG_0412.
}

/// Checks the ISO 9660 names of each level, and the fix for names that are the same.
TEST(IsoBuild, IsoNames) {
    EXPECT_EQ(IsoBuilder::iso_name("My Long Photo.jpeg", false, 1), "MY_LONG_.JPE");
    EXPECT_EQ(IsoBuilder::iso_name("My Long Photo.jpeg", false, 2), "MY_LONG_PHOTO.JPEG");
    EXPECT_EQ(IsoBuilder::iso_name("README", false, 3), "README.");
    EXPECT_EQ(IsoBuilder::iso_name("Folder.with.dots", true, 3), "FOLDER_WITH_DOTS");
    EXPECT_EQ(IsoBuilder::iso_name(".hidden", false, 2), "_.HIDDEN");

    IsoBuilder b;
    add_bytes(b, "/photo one.jpg", 3, date(2026, 1, 1, 0, 0, 0, 0));
    add_bytes(b, "/photo_one.jpg", 4, date(2026, 1, 1, 0, 0, 0, 0));
    IsoBuildOptions o;
    o.level = 1;
    MemorySource source(build(b, o), 2048);
    IsoOptions plain;
    plain.prefer_joliet = false;
    auto v = open_iso9660(source, plain);
    ASSERT_TRUE(v.ok());
    auto root = v.value().list(v.value().root());
    ASSERT_TRUE(root.ok());
    ASSERT_EQ(root.value().size(), 2U);
    EXPECT_NE(root.value()[0].name, root.value()[1].name);
    auto joliet = open_iso9660(source);
    ASSERT_TRUE(joliet.ok());
    EXPECT_TRUE(joliet.value().find("/photo one.jpg").ok());
    EXPECT_TRUE(joliet.value().find("/photo_one.jpg").ok());
}

/// Checks that a file larger than the largest extent gets more than one extent at level 3, and is refused at
/// level 2.
TEST(IsoBuild, MultiExtentFiles) {
    IsoBuilder b;
    add_bytes(b, "/big.bin", 10000, date(2026, 1, 1, 0, 0, 0, 0));
    IsoBuildOptions o;
    o.max_extent_bytes = 4096;
    MemorySource source(build(b, o), 2048);
    auto v = open_iso9660(source);
    ASSERT_TRUE(v.ok());
    auto big = v.value().find("/big.bin");
    ASSERT_TRUE(big.ok());
    EXPECT_EQ(big.value().extents.size(), 3U);
    EXPECT_EQ(big.value().size, 10000U);
    EXPECT_EQ(read_all(v.value(), big.value()), counting(10000, static_cast<u8>(10000)));

    o.level = 2;
    MemorySink sink(2048);
    auto refused = b.build(sink, o);
    ASSERT_FALSE(refused.ok());
    EXPECT_EQ(refused.error().code, ErrorCode::unsupported);
}

/// Checks a session that starts after an earlier session: the extents are absolute.
TEST(IsoBuild, SessionStart) {
    IsoBuilder b;
    add_bytes(b, "/new.txt", 3000, date(2026, 1, 1, 0, 0, 0, 0));
    IsoBuildOptions o;
    o.session_start = 300;
    std::vector<u8> disc(300 * 2048, 0);
    const std::vector<u8> session = build(b, o);
    disc.insert(disc.end(), session.begin(), session.end());
    MemorySource source(std::move(disc), 2048);
    IsoOptions io;
    io.session_start = 300;
    auto v = open_iso9660(source, io);
    ASSERT_TRUE(v.ok()) << v.error().message;
    auto f = v.value().find("/new.txt");
    ASSERT_TRUE(f.ok());
    EXPECT_GE(f.value().extents.front().block, 300U);
    EXPECT_EQ(read_all(v.value(), f.value()), counting(3000, static_cast<u8>(3000)));
    EXPECT_EQ(v.value().info().block_count, source.block_count());
}

/// Puts the first file data on a multiple of the alignment, then the padding blocks, with the files after it in
/// order, as a DVD-Video image needs.
TEST(IsoBuild, AlignsTheFileData) {
    IsoBuilder b;
    add_bytes(b, "/VIDEO_TS/VIDEO_TS.IFO", 4096, date(2026, 1, 1, 0, 0, 0, 0));
    add_bytes(b, "/VIDEO_TS/VIDEO_TS.BUP", 4096, date(2026, 1, 1, 0, 0, 0, 0));
    IsoBuildOptions o;
    o.joliet = false;
    o.udf = UdfRevision::r1_02;
    o.data_align = 16;
    o.data_padding = 3;
    auto plan = b.plan(o);
    ASSERT_TRUE(plan.ok()) << plan.error().message;
    ASSERT_EQ(plan.value().file_blocks.size(), 2U);
    EXPECT_EQ(plan.value().file_blocks[0].block % 16, 3U);
    EXPECT_EQ(plan.value().file_blocks[1].block, plan.value().file_blocks[0].block + 2);
    MemorySource source(build(b, o), 2048);
    auto v = open_iso9660(source, {});
    ASSERT_TRUE(v.ok()) << v.error().message;
    auto f = v.value().find("/VIDEO_TS/VIDEO_TS.BUP");
    ASSERT_TRUE(f.ok());
    EXPECT_EQ(read_all(v.value(), f.value()), counting(4096, static_cast<u8>(4096)));

    o.data_align = 0;
    EXPECT_EQ(b.plan(o).error().code, ErrorCode::invalid_argument);
}

/// Checks a volume without Joliet, the errors of bad paths, and a reader that fails.
TEST(IsoBuild, OptionsAndErrors) {
    IsoBuilder b;
    add_bytes(b, "/A/B.TXT", 5, date(2026, 1, 1, 0, 0, 0, 0));
    EXPECT_EQ(b.add_file("/A/B.TXT", 1, {}, bytes_reader({1})).error().code, ErrorCode::conflict);
    EXPECT_EQ(b.add_file("/A/B.TXT/C", 1, {}, bytes_reader({1})).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(b.add_file("/../C", 1, {}, bytes_reader({1})).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(b.add_file("/", 1, {}, bytes_reader({1})).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(b.add_folder("/A/B.TXT", {}).error().code, ErrorCode::conflict);

    IsoBuildOptions o;
    o.joliet = false;
    MemorySource source(build(b, o), 2048);
    auto v = open_iso9660(source);
    ASSERT_TRUE(v.ok());
    EXPECT_FALSE(v.value().info().joliet);
    EXPECT_TRUE(v.value().find("/A/B.TXT").ok());

    IsoBuilder bad;
    ASSERT_TRUE(
        bad.add_file("/X", 10, {}, [](u64, std::span<u8>) -> Result<void> { return Error{ErrorCode::io, "gone"}; })
            .ok());
    MemorySink sink(2048);
    auto r = bad.build(sink, o);
    ASSERT_FALSE(r.ok());
    EXPECT_EQ(r.error().code, ErrorCode::io);
    o.level = 4;
    EXPECT_EQ(b.build(sink, o).error().code, ErrorCode::invalid_argument);
}

/// Checks that a build into an image file gives the same bytes as a build into memory, and that file_reader reads a
/// file on disk.
TEST(IsoBuild, FileSinkAndFileReader) {
    const auto dir = std::filesystem::temp_directory_path() / "dc_fs_iso_build_test";
    std::filesystem::create_directories(dir);
    const auto input = dir / "input.bin";
    const std::vector<u8> data = counting(7000, 3);
    {
        std::ofstream out(input, std::ios::binary);
        out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    }
    const auto image = dir / "out.iso";
    std::vector<u8> memory;
    {
        // The builder keeps the file reader, which keeps the input open. Close both before the folder is removed:
        // Windows cannot remove an open file.
        IsoBuilder b;
        ASSERT_TRUE(b.add_file("/input.bin", data.size(), date(2026, 5, 5, 5, 5, 5, 0), file_reader(input)).ok());
        IsoBuildOptions o;
        o.header = sample_header();
        memory = build(b, o);
        auto sink = FileSink::create(image, 2048);
        ASSERT_TRUE(sink.ok());
        ASSERT_TRUE(b.build(*sink.value(), o).ok());
    }
    std::ifstream in(image, std::ios::binary);
    const std::vector<u8> file((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT_EQ(file, memory);
    MemorySource source(memory, 2048);
    auto v = open_iso9660(source);
    ASSERT_TRUE(v.ok());
    auto f = v.value().find("/input.bin");
    ASSERT_TRUE(f.ok());
    EXPECT_EQ(read_all(v.value(), f.value()), data);
    in.close();
    std::filesystem::remove_all(dir);
}

}  // namespace
}  // namespace dc::fs
