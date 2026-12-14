// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/crypto.hpp>
#include <deckcast/base/hash.hpp>
#include <deckcast/cd/crc.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/disc_image.hpp>
#include <deckcast/fs/ewf.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstring>
#include <fstream>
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
    /// Gives the path of the folder.
    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

private:
    std::filesystem::path path_;
};

/// Writes bytes to a file.
void write_file(const std::filesystem::path& file, const std::vector<u8>& bytes) {
    std::filesystem::create_directories(file.parent_path());
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

/// Reads all bytes of a file.
std::vector<u8> read_file(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

/// Gives media data that compresses in parts: random bytes, zeros and a pattern.
std::vector<u8> media(usize bytes, u32 seed = 7) {
    std::vector<u8> out(bytes);
    u32 x = seed;
    for (usize i = 0; i < bytes; ++i) {
        const usize part = (i / 40000) % 3;
        x = x * 1103515245U + 12345U;
        out[i] = part == 0 ? static_cast<u8>(x >> 24U) : (part == 1 ? u8{0} : static_cast<u8>(i % 13));
    }
    return out;
}

/// Gives the MD5 of bytes.
std::array<u8, 16> md5_of(const std::vector<u8>& bytes) {
    cd::Md5 m;
    m.update(bytes);
    return m.finish();
}

/// Reads all media data of an image.
std::vector<u8> media_of(EwfImage& image) {
    std::vector<u8> out(static_cast<usize>(image.info().media_bytes));
    EXPECT_TRUE(image.read_media(0, out).ok());
    return out;
}

/// The test cases of the round trip: the version, the compression and the chunk size.
struct RoundTrip {
    int version;
    EwfCompression compression;
    u32 chunk;
};

class EwfRoundTrip : public ::testing::TestWithParam<RoundTrip> {};

/// Writes an image of each version and compression, and reads the sectors, the facts and the digests back.
TEST_P(EwfRoundTrip, WritesAndReadsTheSameSectors) {
    const auto p = GetParam();
    Folder dir("dc_ewf_round_" + std::to_string(p.version) + "_" + std::to_string(static_cast<int>(p.compression)) +
               "_" + std::to_string(p.chunk));
    // 1000 sectors and 3 more: the last chunk is not full.
    const auto data = media(512 * 1003);
    MemorySource source(data, 512);
    EwfWriteOptions options;
    options.version = p.version;
    options.compression = p.compression;
    options.chunk_bytes = p.chunk;
    options.info.case_number = "2026-0042";
    options.info.examiner = "Jürgen Ålund";
    options.info.notes = "Seized drive";
    options.info.evidence_number = "EV-1";
    options.info.description = "USB stick";
    options.errors.push_back({100, 4});
    auto written = write_ewf(dir / "disk.img", source, options);
    ASSERT_TRUE(written.ok()) << written.error().message;
    ASSERT_EQ(written.value().files.size(), 1U);
    EXPECT_EQ(written.value().files[0].filename(), p.version == 1 ? "disk.E01" : "disk.Ex01");
    EXPECT_EQ(written.value().md5, md5_of(data));

    auto image = EwfImage::open(written.value().files[0]);
    ASSERT_TRUE(image.ok()) << image.error().message;
    const auto& info = image.value()->info();
    EXPECT_EQ(info.version, p.version);
    EXPECT_FALSE(info.logical);
    EXPECT_EQ(info.media, EwfMedia::fixed);
    EXPECT_EQ(info.bytes_per_sector, 512U);
    EXPECT_EQ(info.sectors, 1003U);
    EXPECT_EQ(info.sectors_per_chunk, p.chunk / 512);
    EXPECT_EQ(info.chunks, (data.size() + p.chunk - 1) / p.chunk);
    EXPECT_EQ(info.info.case_number, "2026-0042");
    EXPECT_EQ(info.info.examiner, "Jürgen Ålund");
    EXPECT_EQ(info.info.notes, "Seized drive");
    EXPECT_EQ(info.info.evidence_number, "EV-1");
    EXPECT_EQ(info.info.description, "USB stick");
    ASSERT_EQ(info.errors.size(), 1U);
    EXPECT_EQ(info.errors[0].first, 100U);
    EXPECT_EQ(info.errors[0].count, 4U);
    ASSERT_TRUE(info.md5.has_value());
    ASSERT_TRUE(info.sha1.has_value());
    EXPECT_EQ(*info.md5, md5_of(data));
    EXPECT_EQ(media_of(*image.value()), data);

    // Sector reads across a chunk boundary.
    std::vector<u8> two(1024);
    const u64 boundary = p.chunk / 512 - 1;
    ASSERT_TRUE(image.value()->read(boundary, 2, two).ok());
    EXPECT_TRUE(std::equal(two.begin(), two.end(), data.begin() + static_cast<std::ptrdiff_t>(boundary * 512)));
    EXPECT_FALSE(image.value()->read(1002, 2, two).ok());

    auto check = verify_ewf(*image.value());
    ASSERT_TRUE(check.ok());
    EXPECT_TRUE(check.value().ok());
    EXPECT_TRUE(check.value().md5_match.value_or(false));
    EXPECT_TRUE(check.value().sha1_match.value_or(false));
}

INSTANTIATE_TEST_SUITE_P(
    Formats, EwfRoundTrip,
    ::testing::Values(RoundTrip{1, EwfCompression::none, 32768}, RoundTrip{1, EwfCompression::fast, 32768},
                      RoundTrip{1, EwfCompression::best, 65536}, RoundTrip{2, EwfCompression::none, 32768},
                      RoundTrip{2, EwfCompression::fast, 32768}, RoundTrip{2, EwfCompression::best, 131072}));

/// Splits an image into segment files of 1 MiB, reads it back, and refuses it when a segment file is missing.
TEST(Ewf, SplitsIntoSegmentFiles) {
    for (const int version : {1, 2}) {
        Folder dir("dc_ewf_segments_" + std::to_string(version));
        // Random data does not compress: about 3.5 MiB in segments of 1 MiB.
        std::vector<u8> data(3600 * 1024);
        u32 x = 99;
        for (auto& b : data) {
            x = x * 1664525U + 1013904223U;
            b = static_cast<u8>(x >> 24U);
        }
        MemorySource source(data, 512);
        EwfWriteOptions options;
        options.version = version;
        options.segment_bytes = 1U << 20U;
        auto written = write_ewf(dir / "set.E01", source, options);
        ASSERT_TRUE(written.ok()) << written.error().message;
        ASSERT_GE(written.value().files.size(), 4U);
        EXPECT_EQ(written.value().files[1].filename(), version == 1 ? "set.E02" : "set.Ex02");
        for (const auto& f : written.value().files) {
            EXPECT_LE(std::filesystem::file_size(f), u64{1} << 20U);
        }
        auto image = EwfImage::open(written.value().files[0]);
        ASSERT_TRUE(image.ok()) << image.error().message;
        EXPECT_EQ(image.value()->info().segments, written.value().files.size());
        EXPECT_EQ(media_of(*image.value()), data);

        // A missing segment file makes the image incomplete. Close the image first: Windows cannot remove an open
        // file.
        image.value().reset();
        std::filesystem::remove(written.value().files[2]);
        auto broken = EwfImage::open(written.value().files[0]);
        ASSERT_FALSE(broken.ok());
        EXPECT_EQ(broken.error().code, ErrorCode::not_found);
    }
}

/// Changes one byte of a stored chunk: the read and the check must find the damaged chunk.
TEST(Ewf, FindsDamagedChunks) {
    Folder dir("dc_ewf_damage");
    const auto data = media(64 * 1024 * 4);
    MemorySource source(data, 512);
    EwfWriteOptions options;
    options.compression = EwfCompression::none;
    auto written = write_ewf(dir / "d.E01", source, options);
    ASSERT_TRUE(written.ok());
    // Change one byte of the data of the second chunk (stored as it is, so its place is known).
    auto bytes = read_file(written.value().files[0]);
    const auto pos = std::search(bytes.begin(), bytes.end(), data.begin() + 33000, data.begin() + 33064);
    ASSERT_NE(pos, bytes.end());
    *pos ^= 0x55U;
    write_file(written.value().files[0], bytes);
    auto image = EwfImage::open(written.value().files[0]);
    ASSERT_TRUE(image.ok()) << image.error().message;
    std::vector<u8> sector(512);
    auto bad = image.value()->read(33000 / 512, 1, sector);
    ASSERT_FALSE(bad.ok());
    EXPECT_EQ(bad.error().code, ErrorCode::parse);
    auto check = verify_ewf(*image.value());
    ASSERT_TRUE(check.ok());
    EXPECT_FALSE(check.value().ok());
    ASSERT_EQ(check.value().bad_chunks.size(), 1U);
    EXPECT_EQ(check.value().bad_chunks[0], 1U);
    EXPECT_FALSE(check.value().md5_match.value_or(true));
}

/// Refuses a file that is not EWF, a missing file and a cut file.
TEST(Ewf, RefusesOtherFiles) {
    Folder dir("dc_ewf_refuse");
    write_file(dir / "x.E01", std::vector<u8>(4096, 0x41));
    auto r = EwfImage::open(dir / "x.E01");
    ASSERT_FALSE(r.ok());
    EXPECT_EQ(r.error().code, ErrorCode::parse);
    EXPECT_FALSE(is_ewf_file(dir / "x.E01"));
    EXPECT_FALSE(EwfImage::open(dir / "missing.E01").ok());
    // A cut file: the first 3000 bytes of a good image.
    const auto data = media(65536);
    MemorySource source(data, 512);
    auto written = write_ewf(dir / "cut.E01", source);
    ASSERT_TRUE(written.ok());
    EXPECT_TRUE(is_ewf_file(written.value().files[0]));
    auto bytes = read_file(written.value().files[0]);
    bytes.resize(3000);
    write_file(written.value().files[0], bytes);
    EXPECT_FALSE(EwfImage::open(written.value().files[0]).ok());
}

/// Opens an image of 2048-byte sectors as a disc image, and writes the data track of the disc as an Ex01 image.
TEST(Ewf, OpensAnOpticalImageAsADisc) {
    Folder dir("dc_ewf_disc");
    const auto data = media(2048 * 300);
    MemorySource source(data, 2048);
    EwfWriteOptions options;
    options.media = EwfMedia::optical;
    auto written = write_ewf(dir / "cd.E01", source, options);
    ASSERT_TRUE(written.ok());
    auto disc = open_ewf(written.value().files[0]);
    ASSERT_TRUE(disc.ok()) << disc.error().message;
    ASSERT_EQ(disc.value()->layout().tracks.size(), 1U);
    EXPECT_EQ(disc.value()->layout().tracks[0].end, 300);
    auto track = disc.value()->track_source(0);
    ASSERT_TRUE(track.ok());
    std::vector<u8> back(data.size());
    ASSERT_TRUE(track.value()->read(0, 300, back).ok());
    EXPECT_EQ(back, data);
    EXPECT_EQ(detect_image_format(written.value().files[0]), ImageFormat::ewf);
    auto any = open_disc_image(written.value().files[0]);
    ASSERT_TRUE(any.ok());

    // And back: the data track of the disc as an Ex01 image.
    EwfWriteOptions v2;
    v2.version = 2;
    auto again = write_ewf(dir / "again.Ex01", *disc.value(), v2);
    ASSERT_TRUE(again.ok()) << again.error().message;
    auto image = EwfImage::open(again.value().files[0]);
    ASSERT_TRUE(image.ok());
    EXPECT_EQ(image.value()->info().media, EwfMedia::optical);
    EXPECT_EQ(image.value()->info().bytes_per_sector, 2048U);
    EXPECT_EQ(media_of(*image.value()), data);
}

/// Gives the extensions of the segment files of each kind of image.
TEST(Ewf, NamesSegmentFiles) {
    EXPECT_EQ(ewf_segment_extension(1, 1, false), ".E01");
    EXPECT_EQ(ewf_segment_extension(99, 1, false), ".E99");
    EXPECT_EQ(ewf_segment_extension(100, 1, false), ".EAA");
    EXPECT_EQ(ewf_segment_extension(101, 1, false), ".EAB");
    EXPECT_EQ(ewf_segment_extension(126, 1, false), ".EBA");
    EXPECT_EQ(ewf_segment_extension(100 + 26 * 26, 1, false), ".FAA");
    EXPECT_EQ(ewf_segment_extension(100 + 22 * 26 * 26 - 1, 1, false), ".ZZZ");
    EXPECT_EQ(ewf_segment_extension(100 + 22 * 26 * 26, 1, false), "");
    EXPECT_EQ(ewf_segment_extension(2, 1, true), ".L02");
    EXPECT_EQ(ewf_segment_extension(100, 1, true), ".LAA");
    EXPECT_EQ(ewf_segment_extension(3, 1, false, true), ".s03");
    EXPECT_EQ(ewf_segment_extension(100, 1, false, true), ".saa");
    EXPECT_EQ(ewf_segment_extension(1, 2, false), ".Ex01");
    EXPECT_EQ(ewf_segment_extension(100, 2, false), ".ExAA");
    EXPECT_EQ(ewf_segment_extension(100 + 26 * 26, 2, false), ".EyAA");
    EXPECT_EQ(ewf_segment_extension(12, 2, true), ".Lx12");
    EXPECT_EQ(ewf_segment_extension(0, 1, false), "");
}

/// Builds a version 1 segment file section by section, as an old acquisition program would.
class SectionBuilder {
public:
    /// Starts the file with the header of version 1.
    explicit SectionBuilder(bool logical) {
        const char* sig = logical ? "LVF\x09\x0d\x0a\xff" : "EVF\x09\x0d\x0a\xff";
        bytes_.assign(sig, sig + 7);
        bytes_.push_back(0);
        bytes_.push_back(1);
        bytes_.push_back(1);
        bytes_.push_back(0);
        bytes_.push_back(0);
        bytes_.push_back(0);
    }
    /// Gives the offset where the next section starts.
    [[nodiscard]] u64 offset() const noexcept { return bytes_.size(); }
    /// Adds a section: the descriptor, then the data. last makes it point to itself (done).
    void add(const std::string& type, const std::vector<u8>& data, bool last = false) {
        std::vector<u8> d(76);
        std::memcpy(d.data(), type.data(), type.size());
        const u64 at = bytes_.size();
        put64(d.data() + 16, last ? at : at + 76 + data.size());
        put64(d.data() + 24, last ? 0 : 76 + data.size());
        Adler32 a;
        a.update(std::span<const u8>(d).first(72));
        put32(d.data() + 72, a.value());
        bytes_.insert(bytes_.end(), d.begin(), d.end());
        bytes_.insert(bytes_.end(), data.begin(), data.end());
    }
    /// Gives the file.
    [[nodiscard]] const std::vector<u8>& bytes() const noexcept { return bytes_; }

    /// Writes a little-endian 32-bit value.
    static void put32(u8* p, u32 v) {
        for (int i = 0; i < 4; ++i) {
            p[i] = static_cast<u8>(v >> (8 * i));
        }
    }
    /// Writes a little-endian 64-bit value.
    static void put64(u8* p, u64 v) {
        put32(p, static_cast<u32>(v));
        put32(p + 4, static_cast<u32>(v >> 32U));
    }
    /// Gives the Adler-32 of bytes.
    static u32 adler(std::span<const u8> b) {
        Adler32 a;
        a.update(b);
        return a.value();
    }

private:
    std::vector<u8> bytes_;
};

/// Reads a hand-made image of the original SMART layout, with the chunks in the table section.
TEST(Ewf, ReadsTheOldLayoutWithChunksInTheTable) {
    // The original EWF and SMART layout: a 94-byte volume, and the chunks in the table section after the entries.
    Folder dir("dc_ewf_smart");
    const auto data = media(3 * 4096 + 1024);
    SectionBuilder b(false);
    std::vector<u8> volume(94);
    SectionBuilder::put32(volume.data(), 1);
    SectionBuilder::put32(volume.data() + 4, 4);
    SectionBuilder::put32(volume.data() + 8, 8);
    SectionBuilder::put32(volume.data() + 12, 512);
    SectionBuilder::put32(volume.data() + 16, static_cast<u32>(data.size() / 512));
    std::memcpy(volume.data() + 85, "SMART", 5);
    SectionBuilder::put32(volume.data() + 90, SectionBuilder::adler(std::span<const u8>(volume).first(90)));
    b.add("volume", volume);
    // The table: 24-byte header, 4 entries, footer, then the stored chunks with their checksums.
    const u64 table_at = b.offset();
    std::vector<u8> table(24 + 16 + 4);
    SectionBuilder::put32(table.data(), 4);
    SectionBuilder::put32(table.data() + 20, SectionBuilder::adler(std::span<const u8>(table).first(20)));
    u64 at = table_at + 76 + table.size();
    std::vector<u8> chunks;
    for (u32 c = 0; c < 4; ++c) {
        SectionBuilder::put32(table.data() + 24 + c * 4, static_cast<u32>(at));
        const usize len = std::min<usize>(4096, data.size() - c * 4096);
        const auto part = std::span<const u8>(data).subspan(c * 4096, len);
        chunks.insert(chunks.end(), part.begin(), part.end());
        std::array<u8, 4> sum{};
        SectionBuilder::put32(sum.data(), SectionBuilder::adler(part));
        chunks.insert(chunks.end(), sum.begin(), sum.end());
        at += len + 4;
    }
    SectionBuilder::put32(table.data() + 40, SectionBuilder::adler(std::span<const u8>(table).subspan(24, 16)));
    table.insert(table.end(), chunks.begin(), chunks.end());
    b.add("table", table);
    std::vector<u8> hash(36);
    const auto digest = md5_of(data);
    std::copy(digest.begin(), digest.end(), hash.begin());
    SectionBuilder::put32(hash.data() + 32, SectionBuilder::adler(std::span<const u8>(hash).first(32)));
    b.add("hash", hash);
    b.add("done", {}, true);
    write_file(dir / "old.s01", b.bytes());

    auto image = EwfImage::open(dir / "old.s01");
    ASSERT_TRUE(image.ok()) << image.error().message;
    EXPECT_TRUE(image.value()->info().smart);
    EXPECT_EQ(image.value()->info().chunks, 4U);
    EXPECT_EQ(media_of(*image.value()), data);
    auto check = verify_ewf(*image.value());
    ASSERT_TRUE(check.ok());
    EXPECT_TRUE(check.value().ok());
    EXPECT_TRUE(check.value().md5_match.value_or(false));
}

/// Writes a folder tree as an L01 image, and reads the tree, the data and the digests back.
TEST(Ewf, WritesAndReadsLogicalEvidence) {
    Folder dir("dc_ewf_logical");
    const auto big = media(100000, 3);
    write_file(dir / "src/Case/a.txt", {'h', 'i', '\n'});
    write_file(dir / "src/Case/Sub/big.bin", big);
    write_file(dir / "src/Case/Sub/empty.txt", {});
    std::filesystem::create_directories(dir / "src/Case/Nothing");
    auto sources = logical_sources(dir / "src/Case");
    ASSERT_TRUE(sources.ok()) << sources.error().message;
    ASSERT_EQ(sources.value().size(), 6U);
    EXPECT_EQ(sources.value()[0].path, "Case");
    LogicalWriteOptions options;
    options.info.case_number = "L-7";
    auto written = write_logical(dir / "ev.L01", sources.value(), options);
    ASSERT_TRUE(written.ok()) << written.error().message;
    EXPECT_EQ(written.value().files[0].filename(), "ev.L01");
    EXPECT_EQ(written.value().media_bytes, big.size() + 3);

    // An image of sectors is not logical evidence, and the reverse.
    EXPECT_FALSE(open_ewf(written.value().files[0]).ok());

    auto opened = LogicalEvidence::open(written.value().files[0]);
    ASSERT_TRUE(opened.ok()) << opened.error().message;
    auto& ev = *opened.value();
    EXPECT_EQ(ev.image().info().info.case_number, "L-7");
    EXPECT_TRUE(ev.image().info().logical);
    EXPECT_EQ(ev.size(), 6U);
    auto top = ev.list(ev.root());
    ASSERT_TRUE(top.ok());
    ASSERT_EQ(top.value().size(), 1U);
    EXPECT_EQ(top.value()[0].name, "Case");
    EXPECT_TRUE(top.value()[0].folder);
    auto file = ev.find("/Case/Sub/big.bin");
    ASSERT_TRUE(file.ok());
    EXPECT_EQ(file.value().size, big.size());
    std::vector<u8> back(big.size() + 10);
    auto n = ev.read(file.value(), 0, back);
    ASSERT_TRUE(n.ok());
    ASSERT_EQ(n.value(), big.size());
    back.resize(big.size());
    EXPECT_EQ(back, big);
    // A read from inside the file, across chunks.
    std::vector<u8> mid(40000);
    ASSERT_TRUE(ev.read(file.value(), 30000, mid).ok());
    EXPECT_TRUE(std::equal(mid.begin(), mid.end(), big.begin() + 30000));
    auto info = ev.file_info(file.value());
    ASSERT_TRUE(info.ok());
    EXPECT_EQ(info.value().path, "/Case/Sub/big.bin");
    EXPECT_EQ(info.value().md5, to_hex(md5_of(big)));
    auto small = ev.find("/Case/a.txt");
    ASSERT_TRUE(small.ok());
    std::vector<u8> three(3);
    ASSERT_TRUE(ev.read(small.value(), 0, three).ok());
    EXPECT_EQ(three, (std::vector<u8>{'h', 'i', '\n'}));
    auto empty = ev.find("/Case/Sub/empty.txt");
    ASSERT_TRUE(empty.ok());
    EXPECT_EQ(empty.value().size, 0U);
    EXPECT_TRUE(ev.find("/Case/Nothing").value().folder);
    EXPECT_FALSE(ev.find("/Case/missing").ok());

    auto check = verify_logical(ev);
    ASSERT_TRUE(check.ok());
    EXPECT_TRUE(check.value().ok());
    EXPECT_EQ(check.value().files, 3U);
    EXPECT_EQ(check.value().checked, 3U);  // The empty file has the MD5 of no data.
}

/// Reads a hand-made L01 entry list in the EnCase 7 order, with extents, a sparse file and a duplicate file.
TEST(Ewf, ReadsAnEnCase7EntryListWithSparseAndDuplicateFiles) {
    // A hand-made L01 with the EnCase 7 order of tags, a file in two extents, a sparse file and a duplicate.
    Folder dir("dc_ewf_l01_v7");
    const std::string payload = "ABCDEFGHIJ0123456789Z";  // 21 bytes of media data.
    std::vector<u8> chunk(payload.begin(), payload.end());
    SectionBuilder b(true);
    std::vector<u8> volume(1052);
    volume[0] = 0x0E;
    SectionBuilder::put32(volume.data() + 8, 64);
    SectionBuilder::put32(volume.data() + 12, 512);
    SectionBuilder::put32(volume.data() + 1048, SectionBuilder::adler(std::span<const u8>(volume).first(1048)));
    b.add("volume", volume);
    const u64 sectors_at = b.offset();
    std::vector<u8> stored = chunk;
    std::array<u8, 4> sum{};
    SectionBuilder::put32(sum.data(), SectionBuilder::adler(chunk));
    stored.insert(stored.end(), sum.begin(), sum.end());
    b.add("sectors", stored);
    std::vector<u8> table(24 + 4 + 4);
    SectionBuilder::put32(table.data(), 1);
    SectionBuilder::put64(table.data() + 8, sectors_at);
    SectionBuilder::put32(table.data() + 20, SectionBuilder::adler(std::span<const u8>(table).first(20)));
    SectionBuilder::put32(table.data() + 24, 76);
    SectionBuilder::put32(table.data() + 28, SectionBuilder::adler(std::span<const u8>(table).subspan(24, 4)));
    b.add("table", table);
    b.add("table2", table);
    const std::string text =
        "5\nrec\ntb\tcl\n21\t1\n\n"
        "entry\n5\t1\n"
        "mid\tls\tbe\tid\tcr\tac\twr\tmo\tdl\tsig\tha\tsha\tent\tsnh\tp\tn\tdu\tlo\tpo\tpm\toes\topr\n"
        "26\t1\n\t\t\t\t\t\t\t\t\t\t\t\t\t\t1\tLogicalEntries\t\t\t\t\t\t33554432\n"
        "0\t4\n\t\t\t1\t\t\t1700000000\t\t\t\t\t\t\t\t1\tC:\t\t\t\t\t\t33554432\n"
        "0\t0\n\t10\t2 0 4 a 6\t2\t\t\t1700000100\t\t\t\t\t\t\t\t\ttwo.txt\t\t\t\t\t\t0\n"
        "0\t0\n\t5000\t1 14 1\t3\t\t\t\t\t\t\t\t\t\t\t\tfill.bin\t\t\t\t\t\t67108864\n"
        "0\t0\n\t4\t\t4\t\t\t\t\t\t\t\t\t\t\t\tdup.txt\t4\t\t\t\t\t0\n"
        "0\t0\n\t3\t2 S 0 1 10 2\t5\t\t\t\t\t\t\t\t\t\t\t\tsparse-type.txt\t\t\t\t\t\t0\n"
        "\n";
    std::vector<u8> ltree(48);
    for (const char c : text) {
        ltree.push_back(static_cast<u8>(c));
        ltree.push_back(0);
    }
    SectionBuilder::put64(ltree.data() + 16, ltree.size() - 48);
    b.add("ltree", ltree);
    b.add("done", {}, true);
    write_file(dir / "v7.L01", b.bytes());

    auto opened = LogicalEvidence::open(dir / "v7.L01");
    ASSERT_TRUE(opened.ok()) << opened.error().message;
    auto& ev = *opened.value();
    EXPECT_EQ(ev.size(), 5U);
    const auto read_all = [&ev](const std::string& path) {
        auto e = ev.find(path);
        EXPECT_TRUE(e.ok()) << path;
        std::string out(static_cast<usize>(e.value().size), '\0');
        auto n = ev.read(e.value(), 0, std::span<u8>(reinterpret_cast<u8*>(out.data()), out.size()));
        EXPECT_TRUE(n.ok()) << path;
        return out;
    };
    EXPECT_EQ(read_all("/C:/two.txt"), "ABCD012345");
    EXPECT_EQ(read_all("/C:/fill.bin"), std::string(5000, 'Z'));
    EXPECT_EQ(read_all("/C:/dup.txt"), "EFGH");
    EXPECT_EQ(read_all("/C:/sparse-type.txt"), "A67");
    auto two = ev.find("/C:/two.txt");
    EXPECT_EQ(two.value().modified.year, 2023);
    EXPECT_EQ(ev.file_info(two.value()).value().written, 1700000100);
}

}  // namespace
}  // namespace dc::fs
