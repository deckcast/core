// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/cd/crc.hpp>
#include <deckcast/cd/ddp.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace dc::cd {
namespace {

constexpr std::size_t sector = 2352;

/// A directory for one test. It is removed at the end of the test.
class TempDirectory {
public:
    /// Makes an empty directory with a name for the test.
    explicit TempDirectory(const std::string& name)
        : path_(std::filesystem::temp_directory_path() / ("dc_cd_ddp_test_" + name)) {
        std::filesystem::remove_all(path_);
        std::filesystem::create_directories(path_);
    }

    /// Removes the directory.
    ~TempDirectory() {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }

    TempDirectory(const TempDirectory&) = delete;
    TempDirectory& operator=(const TempDirectory&) = delete;

    /// Gives the path of the directory.
    [[nodiscard]] const std::filesystem::path& path() const { return path_; }

private:
    std::filesystem::path path_;
};

/// Gives a layout with two tracks: an index 2, ISRCs, flags, a UPC/EAN and CD-TEXT.
DiscLayout two_tracks() {
    DiscLayout layout;
    BurnTrack first;
    first.sectors = 400;
    first.isrc = "USABC2600001";
    first.copy_permitted = true;
    BurnTrack second;
    second.sectors = 500;
    second.pregap = 150;
    second.indexes = {300};
    second.isrc = "USABC2600002";
    second.pre_emphasis = true;
    layout.tracks = {first, second};
    layout.mcn = "0123456789012";
    CdTextBlock block;
    block.language = 0x09;
    block.album.title = "Album";
    block.album.performer = "Artist";
    CdTextEntry one;
    one.title = "One";
    CdTextEntry two;
    two.title = "Two";
    block.tracks = {one, two};
    layout.cd_text = CdText{{block}, 0};
    return layout;
}

/// Gives the byte of the audio stream at a position.
std::uint8_t pattern(std::size_t pos) {
    return static_cast<std::uint8_t>((pos * 31U + pos / 2352U) & 0xFFU);
}

/// Gives a source of the pattern audio.
BurnSource pattern_source() {
    auto pos = std::make_shared<std::size_t>(0);
    return [pos](std::span<std::uint8_t> part) -> Result<void> {
        for (auto& b : part) {
            b = pattern((*pos)++);
        }
        return {};
    };
}

/// Gives a packet of a file as text.
std::string packet(const std::vector<std::uint8_t>& data, std::size_t index, std::size_t size) {
    return {data.begin() + static_cast<std::ptrdiff_t>(index * size),
            data.begin() + static_cast<std::ptrdiff_t>((index + 1) * size)};
}

/// Gives the bytes of a file.
std::vector<std::uint8_t> read_all(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

/// Writes text to a file.
void write_text(const std::filesystem::path& file, const std::string& text) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << text;
}

/// Makes a PQ packet from its fields.
std::string pq(const std::string& track, const std::string& index, const std::string& msf, const std::string& c1,
               const std::string& isrc = "") {
    std::string p = "VVVS" + track + index + "  " + msf + c1 + "  " + isrc;
    p.resize(64, ' ');
    return p;
}

/// Gives the bytes of a text.
std::vector<std::uint8_t> bytes(const std::string& text) {
    return {text.begin(), text.end()};
}

/// The DDPID record has the level, the UPC/EAN, the master identifier and the type at their positions.
TEST(Ddp, IdRecord) {
    const auto id = make_ddp_id(two_tracks(), "MASTER 1");
    ASSERT_TRUE(id.ok());
    const std::string text(id.value().begin(), id.value().end());
    ASSERT_EQ(text.size(), 128U);
    EXPECT_EQ(text.substr(0, 8), "DDP 2.00");
    EXPECT_EQ(text.substr(8, 13), "0123456789012");
    EXPECT_EQ(text.substr(38, 8), "MASTER 1");
    EXPECT_EQ(text.substr(87, 2), "CD");
    EXPECT_EQ(text.substr(89), std::string(39, ' '));
    EXPECT_FALSE(make_ddp_id(two_tracks(), std::string(49, 'A')).ok());
    EXPECT_FALSE(make_ddp_id(two_tracks(), "caf\xC3\xA9").ok());
}

/// The PQ file has the lead-in, each index and the lead-out, with the ISRC on the first packet of a track.
TEST(Ddp, PqPackets) {
    const auto data = make_ddp_pq(two_tracks());
    ASSERT_EQ(data.size(), 7U * 64U);
    EXPECT_EQ(packet(data, 0, 64), pq("00", "00", "000000", "21", "            0123456789012"));
    EXPECT_EQ(packet(data, 1, 64), pq("01", "00", "000000", "21", "USABC2600001"));
    EXPECT_EQ(packet(data, 2, 64), pq("01", "01", "000200", "21"));
    EXPECT_EQ(packet(data, 3, 64), pq("02", "00", "000725", "11", "USABC2600002"));  // 550
    EXPECT_EQ(packet(data, 4, 64), pq("02", "01", "000925", "11"));                  // 700
    EXPECT_EQ(packet(data, 5, 64), pq("02", "02", "001325", "11"));                  // 1000
    EXPECT_EQ(packet(data, 6, 64), pq("AA", "01", "001600", "21"));                  // 1200
}

/// A PQ file reads back into the same layout.
TEST(Ddp, PqRoundTrip) {
    const DiscLayout layout = two_tracks();
    const auto parsed = parse_ddp_pq(make_ddp_pq(layout));
    ASSERT_TRUE(parsed.ok()) << parsed.error().message;
    const DdpPq& out = parsed.value();
    EXPECT_EQ(out.first_pregap, 150);
    EXPECT_EQ(out.lead_out, 1200);
    EXPECT_TRUE(out.warnings.empty());
    EXPECT_EQ(out.layout.mcn, layout.mcn);
    ASSERT_EQ(out.layout.tracks.size(), 2U);
    for (std::size_t t = 0; t < 2; ++t) {
        EXPECT_EQ(out.layout.tracks[t].sectors, layout.tracks[t].sectors);
        EXPECT_EQ(out.layout.tracks[t].pregap, layout.tracks[t].pregap);
        EXPECT_EQ(out.layout.tracks[t].indexes, layout.tracks[t].indexes);
        EXPECT_EQ(out.layout.tracks[t].isrc, layout.tracks[t].isrc);
        EXPECT_EQ(out.layout.tracks[t].pre_emphasis, layout.tracks[t].pre_emphasis);
        EXPECT_EQ(out.layout.tracks[t].copy_permitted, layout.tracks[t].copy_permitted);
    }
}

/// The reader accepts the variants of other writers: a lead-out written two times or as A2, TOC points,
/// an ISRC on all packets of a track, index 0 and 1 at the same time, and SCMS.
TEST(Ddp, PqVariants) {
    const std::string text = pq("00", "00", "000000", "01") + pq("A0", "01", "000000", "01") +
                             pq("01", "00", "000000", "01", "USABC2600001") +
                             pq("01", "01", "000200", "01", "USABC2600001") + pq("02", "00", "010000", "0S") +
                             pq("02", "01", "010000", "0S") + pq("A2", "01", "020000", "01") +
                             pq("AA", "01", "020000", "01");
    const auto parsed = parse_ddp_pq(bytes(text));
    ASSERT_TRUE(parsed.ok()) << parsed.error().message;
    const auto& tracks = parsed.value().layout.tracks;
    ASSERT_EQ(tracks.size(), 2U);
    EXPECT_EQ(tracks[0].isrc, "USABC2600001");
    EXPECT_EQ(tracks[0].sectors, 4500 - 150);
    EXPECT_EQ(tracks[1].pregap, 0);
    EXPECT_FALSE(tracks[1].copy_permitted);
    EXPECT_EQ(parsed.value().lead_out, 9000);
    EXPECT_EQ(parsed.value().warnings.size(), 1U);  // SCMS
}

/// The reader refuses PQ files that break a rule.
TEST(Ddp, PqErrors) {
    const std::string lead_in = pq("00", "00", "000000", "01");
    const std::string one = pq("01", "00", "000000", "01") + pq("01", "01", "000200", "01");
    const std::string lead_out = pq("AA", "01", "010000", "01");
    EXPECT_EQ(parse_ddp_pq(bytes(lead_in + one)).error().code, ErrorCode::parse);  // no lead-out
    EXPECT_EQ(parse_ddp_pq(bytes(lead_in + one + pq("03", "01", "000500", "01") + lead_out)).error().code,
              ErrorCode::parse);  // track 2 is missing
    EXPECT_EQ(parse_ddp_pq(bytes(lead_in + pq("01", "00", "000000", "01") + lead_out)).error().code,
              ErrorCode::parse);  // no index 1
    EXPECT_EQ(parse_ddp_pq(bytes(lead_in + one + pq("02", "01", "000100", "01") + lead_out)).error().code,
              ErrorCode::parse);  // the time goes back
    EXPECT_EQ(parse_ddp_pq(bytes(lead_in + pq("01", "00", "000000", "41") + pq("01", "01", "000200", "41") + lead_out))
                  .error()
                  .code,
              ErrorCode::unsupported);  // a data track
    EXPECT_EQ(parse_ddp_pq(bytes(lead_in + pq("01", "00", "000000", "01", "USABC2600001") +
                                 pq("01", "01", "000200", "01", "USABC2600009") + lead_out))
                  .error()
                  .code,
              ErrorCode::parse);  // two ISRCs
}

/// A written fileset reads back with the same layout, the same audio and correct checksums.
TEST(Ddp, WriteAndRead) {
    TempDirectory dir("write_read");
    const DiscLayout layout = two_tracks();
    double last_progress = 0;
    DdpWriteOptions options;
    options.master_id = "TEST MASTER";
    auto written = write_ddp(dir.path(), layout, pattern_source(), options, [&](double p) {
        last_progress = p;
        return true;
    });
    ASSERT_TRUE(written.ok()) << written.error().message;
    EXPECT_DOUBLE_EQ(last_progress, 1.0);

    // The map stream.
    const auto map = read_all(dir.path() / "DDPMS");
    ASSERT_EQ(map.size(), 3U * 128U);
    const std::string main_packet = packet(map, 0, 128);
    EXPECT_EQ(main_packet.substr(0, 6), "VVVMD0");
    EXPECT_EQ(main_packet.substr(14, 8), "    1200");
    EXPECT_EQ(main_packet.substr(30, 8), "        ");
    EXPECT_EQ(main_packet.substr(38, 4), "DA71");
    EXPECT_EQ(main_packet.substr(46, 4), " 150");
    EXPECT_EQ(main_packet.substr(74, 17), "IMAGE.DAT        ");
    EXPECT_EQ(packet(map, 1, 128).substr(30, 8), "PQ DESCR");
    EXPECT_EQ(packet(map, 2, 128).substr(30, 8), "CDTEXT  ");
    EXPECT_EQ(packet(map, 2, 128).substr(55, 2), "00");
    EXPECT_EQ(std::filesystem::file_size(dir.path() / "IMAGE.DAT"), 1200U * sector);

    // Read it back.
    auto image = read_ddp(dir.path());
    ASSERT_TRUE(image.ok()) << image.error().message;
    EXPECT_TRUE(image.value().warnings.empty()) << image.value().warnings.front();
    EXPECT_EQ(image.value().level, "DDP 2.00");
    EXPECT_EQ(image.value().master_id, "TEST MASTER");
    EXPECT_EQ(image.value().first_pregap, 150);
    EXPECT_EQ(image.value().layout.mcn, layout.mcn);
    ASSERT_EQ(image.value().layout.tracks.size(), 2U);
    EXPECT_EQ(image.value().layout.tracks[1].indexes, layout.tracks[1].indexes);
    ASSERT_TRUE(image.value().layout.cd_text.has_value());
    EXPECT_EQ(image.value().layout.cd_text->blocks.at(0).album.title, "Album");
    EXPECT_EQ(image.value().layout.cd_text->blocks.at(0).tracks.at(1).title, "Two");

    // The audio stream from LBA 0, and the silent pregap before it.
    auto source = ddp_audio_source(image.value());
    ASSERT_TRUE(source.ok());
    std::vector<std::uint8_t> audio(static_cast<std::size_t>(layout_sectors(layout)) * sector);
    ASSERT_TRUE(source.value()(audio).ok());
    bool same = true;
    for (std::size_t i = 0; i < audio.size() && same; ++i) {
        same = audio[i] == pattern(i);
    }
    EXPECT_TRUE(same);
    const auto data = read_all(dir.path() / "IMAGE.DAT");
    EXPECT_TRUE(std::all_of(data.begin(), data.begin() + 150 * static_cast<std::ptrdiff_t>(sector),
                            [](std::uint8_t b) { return b == 0; }));

    // The checksum files.
    const auto md5_lines = read_all(dir.path() / "CHECKSUM.MD5");
    EXPECT_EQ(std::string(md5_lines.begin() + 32, md5_lines.begin() + 41), "  DDPID\r\n");
    const auto crc_text = read_all(dir.path() / "CHECKSUM.TXT");
    EXPECT_EQ(std::string(crc_text.begin(), crc_text.begin() + 18), "[CRC32 Checksum]\r\n");
    auto checks = verify_ddp_checksums(dir.path());
    ASSERT_TRUE(checks.ok()) << checks.error().message;
    EXPECT_EQ(checks.value().size(), 10U);
    for (const auto& check : checks.value()) {
        EXPECT_TRUE(check.ok) << check.checksum_file << " " << check.file;
    }
}

/// A damaged file fails the check of both checksum files.
TEST(Ddp, ChecksumMismatch) {
    TempDirectory dir("mismatch");
    ASSERT_TRUE(write_ddp(dir.path(), two_tracks(), pattern_source()).ok());
    {
        std::fstream file(dir.path() / "IMAGE.DAT", std::ios::binary | std::ios::in | std::ios::out);
        file.seekp(1000);
        file.put('\x55');
    }
    auto checks = verify_ddp_checksums(dir.path());
    ASSERT_TRUE(checks.ok());
    int bad = 0;
    for (const auto& check : checks.value()) {
        if (!check.ok) {
            EXPECT_EQ(check.file, "IMAGE.DAT");
            ++bad;
        }
    }
    EXPECT_EQ(bad, 2);
}

/// The checker reads the MD5 variants of other programs, and reports missing files.
TEST(Ddp, ChecksumVariants) {
    TempDirectory dir("variants");
    DdpWriteOptions options;
    options.checksums = false;
    ASSERT_TRUE(write_ddp(dir.path(), two_tracks(), pattern_source(), options).ok());
    EXPECT_EQ(verify_ddp_checksums(dir.path()).error().code, ErrorCode::not_found);

    Md5 md5;
    md5.update(read_all(dir.path() / "IMAGE.DAT"));
    const std::string image_md5 = md5.finish_hex();
    write_text(dir.path() / "wave_editor.md5", image_md5 + "\n");
    write_text(dir.path() / "list.MD5", "# comment\n" + image_md5 + " *IMAGE.DAT\n" + image_md5 + "  MISSING.BIN\n");
    auto checks = verify_ddp_checksums(dir.path());
    ASSERT_TRUE(checks.ok());
    ASSERT_EQ(checks.value().size(), 3U);
    EXPECT_TRUE(checks.value()[0].ok);
    EXPECT_FALSE(checks.value()[1].ok);
    EXPECT_TRUE(checks.value()[1].actual.empty());
    EXPECT_TRUE(checks.value()[2].ok);
    EXPECT_EQ(checks.value()[2].checksum_file, "wave_editor.md5");
}

/// The reader finds files with names in lower case, and refuses a fileset without its files.
TEST(Ddp, ReaderFileNames) {
    TempDirectory dir("names");
    ASSERT_TRUE(write_ddp(dir.path(), two_tracks(), pattern_source()).ok());
    for (const char* name : {"DDPID", "DDPMS", "PQDESCR", "IMAGE.DAT"}) {
        std::string lower = name;
        for (char& c : lower) {
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        std::filesystem::rename(dir.path() / name, dir.path() / lower);
    }
    auto image = read_ddp(dir.path());
    ASSERT_TRUE(image.ok()) << image.error().message;
    std::filesystem::remove(dir.path() / "pqdescr");
    EXPECT_EQ(read_ddp(dir.path()).error().code, ErrorCode::not_found);
}

/// The reader gives a warning when the UPC/EAN is only in DDPID, and fails when the main data does not
/// end at the lead-out.
TEST(Ddp, ReaderChecks) {
    TempDirectory dir("checks");
    DdpWriteOptions options;
    options.checksums = false;
    DiscLayout layout = two_tracks();
    ASSERT_TRUE(write_ddp(dir.path(), layout, pattern_source(), options).ok());
    layout.mcn.clear();
    const auto pq_data = make_ddp_pq(layout);
    std::ofstream(dir.path() / "PQDESCR", std::ios::binary | std::ios::trunc)
        .write(reinterpret_cast<const char*>(pq_data.data()), static_cast<std::streamsize>(pq_data.size()));
    auto image = read_ddp(dir.path());
    ASSERT_TRUE(image.ok()) << image.error().message;
    EXPECT_EQ(image.value().layout.mcn, "0123456789012");
    EXPECT_EQ(image.value().warnings.size(), 1U);

    layout.tracks[1].sectors += 75;
    const auto longer = make_ddp_pq(layout);
    std::ofstream(dir.path() / "PQDESCR", std::ios::binary | std::ios::trunc)
        .write(reinterpret_cast<const char*>(longer.data()), static_cast<std::streamsize>(longer.size()));
    EXPECT_EQ(read_ddp(dir.path()).error().code, ErrorCode::parse);
}

/// A cancelled write fails with conflict, and a bad layout fails before any file is written.
TEST(Ddp, WriteFailures) {
    TempDirectory dir("failures");
    auto cancelled = write_ddp(dir.path(), two_tracks(), pattern_source(), {}, [](double) { return false; });
    EXPECT_EQ(cancelled.error().code, ErrorCode::conflict);
    TempDirectory empty("failures_empty");
    DiscLayout bad = two_tracks();
    bad.tracks[0].sectors = 10;
    EXPECT_EQ(write_ddp(empty.path(), bad, pattern_source()).error().code, ErrorCode::invalid_argument);
    EXPECT_TRUE(std::filesystem::is_empty(empty.path()));
}

}  // namespace
}  // namespace dc::cd
