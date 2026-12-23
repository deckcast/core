// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/crypto.hpp>
#include <deckcast/base/hash.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/disc_image.hpp>
#include <deckcast/fs/dmg.hpp>
#include <deckcast/fs_jobs/image_convert.hpp>

#include <gtest/gtest.h>

#include "test_dir.hpp"

#include <atomic>
#include <filesystem>
#include <iterator>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs_jobs {
namespace {

using test::read_file;
using test::TestDir;
using test::write_file;
using test::write_text;

/// Runs one conversion.
Result<ImageConvertReport> convert(const ImageConvertSettings& settings, const JobControl& control = {}) {
    return ImageConvertJob(settings).run(control);
}

/// Gives a Mode 1 sector of an LBA whose user data is a pattern of the LBA.
std::vector<u8> data_sector(s32 lba) {
    std::array<u8, fs::kUserSectorBytes> user{};
    for (usize i = 0; i < user.size(); ++i) {
        user[i] = static_cast<u8>(i * 7 + static_cast<usize>(lba));
    }
    std::vector<u8> raw(fs::kRawSectorBytes);
    fs::encode_mode1_sector(static_cast<u32>(lba), user,
                            std::span<u8, fs::kRawSectorBytes>(raw.data(), fs::kRawSectorBytes));
    return raw;
}

/// Gives an audio sector of an LBA with a pattern.
std::vector<u8> audio_sector(s32 lba, u8 seed) {
    std::vector<u8> raw(fs::kRawSectorBytes);
    for (usize i = 0; i < raw.size(); ++i) {
        raw[i] = static_cast<u8>(i * 13 + static_cast<usize>(lba) * 3 + seed);
    }
    return raw;
}

/// Writes a mixed-mode disc as BIN and CUE: a Mode 1 track of 300 sectors, an audio track with a pregap of 150
/// sectors, an index 2, an ISRC and flags, and the catalogue number. Gives the CUE path.
std::filesystem::path make_disc(const std::filesystem::path& folder) {
    std::vector<u8> bin;
    for (s32 lba = 0; lba < 300; ++lba) {
        const auto s = data_sector(lba);
        bin.insert(bin.end(), s.begin(), s.end());
    }
    for (s32 lba = 300; lba < 300 + 150 + 400; ++lba) {
        const auto s = audio_sector(lba, 1);
        bin.insert(bin.end(), s.begin(), s.end());
    }
    write_file(folder / "disc.bin", bin);
    write_text(folder / "disc.cue",
               "CATALOG 0123456789012\r\nFILE \"disc.bin\" BINARY\r\n  TRACK 01 MODE1/2352\r\n    INDEX 01 00:00:00\r\n"
               "  TRACK 02 AUDIO\r\n    FLAGS DCP\r\n    ISRC USABC2600001\r\n    INDEX 00 00:04:00\r\n"
               "    INDEX 01 00:06:00\r\n    INDEX 02 00:08:00\r\n");
    return folder / "disc.cue";
}

/// Reads all sectors of an image and compares them with the sectors of make_disc().
void expect_disc_sectors(fs::DiscImage& image) {
    std::vector<u8> raw(fs::kRawSectorBytes);
    for (s32 lba = 0; lba < 850; ++lba) {
        ASSERT_TRUE(image.read_raw(lba, 1, raw).ok()) << lba;
        ASSERT_EQ(raw, lba < 300 ? data_sector(lba) : audio_sector(lba, 1)) << lba;
    }
}

/// Converts the disc to each container that keeps all tracks, and opens the output again.
TEST(ImageConvert, KeepsTheTracksInEachContainer) {
    const TestDir dir;
    const auto cue = make_disc(dir.path());
    for (const auto format : {ImageOutput::bin_cue, ImageOutput::clonecd, ImageOutput::alcohol, ImageOutput::nero,
                              ImageOutput::discjuggler, ImageOutput::isobuster}) {
        SCOPED_TRACE(image_output_key(format));
        ImageConvertSettings settings;
        settings.input = cue;
        settings.output =
            dir.path() / (std::string("out-") + image_output_key(format) + image_output_extension(format));
        settings.format = format;
        std::vector<f64> steps;
        auto report = convert(settings, JobControl([&steps](std::string_view, f64 f) { steps.push_back(f); }));
        ASSERT_TRUE(report.ok()) << report.error().message;
        ASSERT_FALSE(steps.empty());
        EXPECT_DOUBLE_EQ(steps.back(), 1.0);
        for (const auto& f : report.value().files) {
            EXPECT_TRUE(std::filesystem::exists(f)) << f;
        }
        auto image = fs::open_disc_image(settings.output);
        ASSERT_TRUE(image.ok()) << image.error().message;
        const auto& l = image.value()->layout();
        ASSERT_EQ(l.tracks.size(), 2U);
        EXPECT_EQ(l.tracks[0].mode, fs::TrackMode::mode1);
        EXPECT_EQ(l.tracks[1].mode, fs::TrackMode::audio);
        EXPECT_EQ(l.tracks[1].pregap, 300);
        EXPECT_EQ(l.tracks[1].start, 450);
        EXPECT_EQ(l.tracks[1].end, 850);
        if (format == ImageOutput::discjuggler) {
            // A CDI file keeps no control bits, ISRC codes, catalogue number or index 2.
            expect_disc_sectors(*image.value());
            continue;
        }
        EXPECT_EQ(l.tracks[1].control & fs::kControlCopy, fs::kControlCopy);
        if (format == ImageOutput::isobuster) {
            // The IBQ file is next to the IBP file; the IBP file keeps no ISRC codes, catalogue number or index 2.
            EXPECT_EQ(report.value().files.size(), 2U);
            EXPECT_EQ(report.value().files[1].extension(), ".ibq");
        } else if (format != ImageOutput::alcohol) {
            EXPECT_EQ(l.catalog, "0123456789012");
            EXPECT_EQ(l.tracks[1].isrc, "USABC2600001");
            EXPECT_EQ(l.tracks[1].indexes, std::vector<s32>{600});
        }
        expect_disc_sectors(*image.value());
    }
}

/// Writes the first data track as an ISO file and as a DMG file, and tells that the audio track is not kept.
TEST(ImageConvert, WritesTheDataTrack) {
    const TestDir dir;
    const auto cue = make_disc(dir.path());
    auto plan = plan_image_convert(cue, ImageOutput::iso);
    ASSERT_TRUE(plan.ok()) << plan.error().message;
    ASSERT_EQ(plan.value().losses.size(), 1U);
    EXPECT_NE(plan.value().losses[0].find("track 1"), std::string::npos);
    EXPECT_EQ(plan.value().data_track, std::optional<usize>{0});
    EXPECT_EQ(plan.value().input_format, fs::ImageFormat::cue);

    ImageConvertSettings settings;
    settings.input = cue;
    settings.output = dir.path() / "out.iso";
    settings.format = ImageOutput::iso;
    ASSERT_TRUE(convert(settings).ok());
    const auto iso = read_file(settings.output);
    ASSERT_EQ(iso.size(), usize{300} * fs::kUserSectorBytes);
    const auto s7 = data_sector(7);
    EXPECT_TRUE(std::equal(s7.begin() + 16, s7.begin() + 16 + 2048, iso.begin() + 7 * 2048));

    settings.output = dir.path() / "out.dmg";
    settings.format = ImageOutput::dmg;
    ASSERT_TRUE(convert(settings).ok());
    auto dmg = fs::open_disc_image(settings.output);
    ASSERT_TRUE(dmg.ok()) << dmg.error().message;
    std::vector<u8> raw(fs::kRawSectorBytes);
    ASSERT_TRUE(dmg.value()->read_raw(7, 1, raw).ok());
    EXPECT_EQ(raw, s7);

    // The other chunk compressions, when the build has their libraries.
    for (const auto format : {ImageOutput::dmg_bzip2, ImageOutput::dmg_lzfse, ImageOutput::dmg_lzma}) {
        SCOPED_TRACE(image_output_key(format));
        settings.output = dir.path() / (std::string("out-") + image_output_key(format) + ".dmg");
        settings.format = format;
        auto written = convert(settings);
        if (!image_output_available(format)) {
            ASSERT_FALSE(written.ok());
            EXPECT_EQ(written.error().code, ErrorCode::unsupported);
            continue;
        }
        ASSERT_TRUE(written.ok()) << written.error().message;
        auto other = fs::open_disc_image(settings.output);
        ASSERT_TRUE(other.ok()) << other.error().message;
        ASSERT_TRUE(other.value()->read_raw(7, 1, raw).ok());
        EXPECT_EQ(raw, s7);
    }
}

/// Writes an encrypted DMG, opens it only with the password, and converts it back to an ISO file with the password.
TEST(ImageConvert, EncryptsAndOpensDmg) {
    if (!fs::dmg_encryption_available()) {
        GTEST_SKIP() << "This build has no AES";
    }
    const TestDir dir;
    const auto cue = make_disc(dir.path());
    ImageConvertSettings settings;
    settings.input = cue;
    settings.output = dir.path() / "secret.dmg";
    settings.format = ImageOutput::dmg;
    settings.output_password = "open sesame";
    settings.output_key_bits = 128;
    auto written = convert(settings);
    ASSERT_TRUE(written.ok()) << written.error().message;
    EXPECT_TRUE(fs::image_needs_password(settings.output));

    auto refused = plan_image_convert(settings.output, ImageOutput::iso);
    ASSERT_FALSE(refused.ok());
    EXPECT_EQ(refused.error().code, ErrorCode::invalid_argument);
    EXPECT_FALSE(plan_image_convert(settings.output, ImageOutput::iso, "wrong").ok());

    ImageConvertSettings back;
    back.input = settings.output;
    back.output = dir.path() / "back.iso";
    back.format = ImageOutput::iso;
    back.password = "open sesame";
    auto iso = convert(back);
    ASSERT_TRUE(iso.ok()) << iso.error().message;
    const auto bytes = read_file(back.output);
    const auto s7 = data_sector(7);
    ASSERT_GE(bytes.size(), usize{8} * 2048);
    EXPECT_TRUE(std::equal(s7.begin() + 16, s7.begin() + 16 + 2048, bytes.begin() + 7 * 2048));

    // Only a DMG output can be encrypted, with a key of 128 or 256 bits.
    back.output = dir.path() / "back2.iso";
    back.output_password = "pw";
    EXPECT_EQ(convert(back).error().code, ErrorCode::invalid_argument);
    settings.output = dir.path() / "secret2.dmg";
    settings.output_key_bits = 192;
    EXPECT_EQ(convert(settings).error().code, ErrorCode::invalid_argument);
}

/// Writes the data track as each compressed ISO and virtual disk, and reads each one back with the extension that
/// the table gives.
TEST(ImageConvert, WritesCompressedIsosAndVirtualDisks) {
    const TestDir dir;
    const auto cue = make_disc(dir.path());
    const auto s7 = data_sector(7);
    std::vector<u8> raw(fs::kRawSectorBytes);
    for (const auto format :
         {ImageOutput::cso, ImageOutput::zso, ImageOutput::dax, ImageOutput::gzip, ImageOutput::bzip2, ImageOutput::zip,
          ImageOutput::vhd, ImageOutput::vhdx, ImageOutput::vmdk, ImageOutput::vdi, ImageOutput::qcow2}) {
        SCOPED_TRACE(image_output_key(format));
        ImageConvertSettings settings;
        settings.input = cue;
        settings.output = dir.path() / (std::string("out") + image_output_extension(format));
        EXPECT_EQ(image_output_from_path(settings.output), std::optional<ImageOutput>{format});
        EXPECT_EQ(parse_image_output(image_output_key(format)).value(), format);
        settings.format = format;
        auto plan = plan_image_convert(cue, format);
        auto written = convert(settings);
        // A build without the compression library refuses the format before it writes.
        if (!image_output_available(format)) {
            EXPECT_FALSE(plan.ok());
            EXPECT_FALSE(written.ok());
            continue;
        }
        ASSERT_TRUE(plan.ok()) << plan.error().message;
        EXPECT_EQ(plan.value().losses.size(), 1U);  // Only the data track is kept.
        ASSERT_TRUE(written.ok()) << written.error().message;
        auto back = fs::open_disc_image(settings.output);
        ASSERT_TRUE(back.ok()) << back.error().message;
        ASSERT_TRUE(back.value()->read_raw(7, 1, raw).ok());
        EXPECT_EQ(raw, s7);
    }
}

/// Tells what each container does not keep.
TEST(ImageConvert, TellsTheLosses) {
    fs::DiscLayout l;
    l.sessions.push_back({1, 1000, 0});
    fs::ImageTrack t;
    t.number = 1;
    t.start = 0;
    t.end = 1000;
    t.isrc = "USABC2600001";
    t.indexes = {500};
    l.tracks.push_back(t);
    l.catalog = "0123456789012";
    l.cd_text.assign(18, 0);
    EXPECT_EQ(image_output_losses(l, true, ImageOutput::alcohol).size(), 4U);
    EXPECT_EQ(image_output_losses(l, true, ImageOutput::bin_cue).size(), 2U);
    EXPECT_TRUE(image_output_losses(l, true, ImageOutput::clonecd).empty());
    EXPECT_TRUE(image_output_losses(l, true, ImageOutput::nero).empty());
    EXPECT_EQ(image_output_losses(l, true, ImageOutput::discjuggler).size(), 5U);
    EXPECT_EQ(image_output_losses(l, true, ImageOutput::isobuster).size(), 4U);
    EXPECT_EQ(image_output_losses(l, false, ImageOutput::isobuster).size(), 3U);
    EXPECT_TRUE(image_output_losses(l, true, ImageOutput::iso).empty());  // One track: nothing more to lose.
}

/// Writes checksum files with the digests of each output file.
TEST(ImageConvert, WritesChecksumFiles) {
    const TestDir dir;
    ImageConvertSettings settings;
    settings.input = make_disc(dir.path());
    settings.output = dir.path() / "copy.ccd";
    settings.format = ImageOutput::clonecd;
    settings.checksums = ChecksumKinds{}.with(ChecksumKind::md5).with(ChecksumKind::sha1).with(ChecksumKind::sha256);
    auto report = convert(settings);
    ASSERT_TRUE(report.ok()) << report.error().message;
    ASSERT_EQ(report.value().digests.size(), 3U);
    ASSERT_EQ(report.value().checksum_files.size(), 3U);
    const auto img = read_file(dir.path() / "copy.img");
    const std::string_view bytes(reinterpret_cast<const char*>(img.data()), img.size());
    Md5 md5;
    md5.update(img);
    const auto& d = report.value().digests[1];
    EXPECT_EQ(d.file.filename(), "copy.img");
    EXPECT_EQ(d.of(ChecksumKind::md5), md5.finish_hex());
    EXPECT_EQ(d.of(ChecksumKind::sha1), to_hex(sha1(bytes)));
    EXPECT_EQ(d.of(ChecksumKind::sha256), to_hex(sha256(bytes)));
    EXPECT_TRUE(d.of(ChecksumKind::blake3).empty());
    const auto text = read_file(dir.path() / "copy.ccd.sha256");
    const std::string sums(text.begin(), text.end());
    EXPECT_NE(sums.find(d.of(ChecksumKind::sha256) + "  copy.img\n"), std::string::npos);
    EXPECT_NE(sums.find("  copy.ccd\n"), std::string::npos);
    EXPECT_NE(sums.find("  copy.sub\n"), std::string::npos);
}

/// Keeps two sessions through a BIN/CUE output.
TEST(ImageConvert, KeepsSessionsInBinCue) {
    const TestDir dir;
    std::vector<u8> audio;
    for (s32 lba = 0; lba < 400; ++lba) {
        const auto s = audio_sector(lba, 3);
        audio.insert(audio.end(), s.begin(), s.end());
    }
    write_file(dir.path() / "audio.bin", audio);
    const s32 data_start = 400 + 11250 + 150;
    std::vector<u8> data;
    for (s32 lba = data_start; lba < data_start + 100; ++lba) {
        const auto s = data_sector(lba);
        data.insert(data.end(), s.begin(), s.end());
    }
    write_file(dir.path() / "data.bin", data);
    write_text(dir.path() / "plus.cue",
               "REM SESSION 01\nFILE \"audio.bin\" BINARY\n  TRACK 01 AUDIO\n    INDEX 01 00:00:00\n"
               "REM SESSION 02\nFILE \"data.bin\" BINARY\n  TRACK 02 MODE1/2352\n    INDEX 01 00:00:00\n");
    ImageConvertSettings settings;
    settings.input = dir.path() / "plus.cue";
    settings.output = dir.path() / "one.cue";
    ASSERT_TRUE(convert(settings).ok());
    EXPECT_EQ(std::filesystem::file_size(dir.path() / "one.bin"), u64{500} * fs::kRawSectorBytes);
    auto image = fs::open_disc_image(settings.output);
    ASSERT_TRUE(image.ok()) << image.error().message;
    const auto& l = image.value()->layout();
    ASSERT_EQ(l.sessions.size(), 2U);
    ASSERT_EQ(l.tracks.size(), 2U);
    EXPECT_EQ(l.tracks[1].session, 2);
    EXPECT_EQ(l.tracks[1].pregap, 400 + 11250);
    EXPECT_EQ(l.tracks[1].start, data_start);
    std::vector<u8> raw(fs::kRawSectorBytes);
    ASSERT_TRUE(image.value()->read_raw(data_start + 9, 1, raw).ok());
    EXPECT_EQ(raw, data_sector(data_start + 9));
}

/// Refuses an output file that exists, an output that is the input, and an ISO file of an audio disc.
TEST(ImageConvert, Refusals) {
    const TestDir dir;
    ImageConvertSettings settings;
    settings.input = make_disc(dir.path());
    settings.output = dir.path() / "taken.nrg";
    settings.format = ImageOutput::nero;
    write_text(settings.output, "x");
    EXPECT_EQ(convert(settings).error().code, ErrorCode::conflict);
    settings.overwrite = true;
    EXPECT_TRUE(convert(settings).ok());
    settings.output = dir.path() / "disc.cue";
    settings.format = ImageOutput::bin_cue;
    EXPECT_EQ(convert(settings).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(read_file(dir.path() / "disc.bin").size(), usize{850} * fs::kRawSectorBytes);

    std::vector<u8> audio(usize{100} * fs::kRawSectorBytes, 1);
    write_file(dir.path() / "a.bin", audio);
    write_text(dir.path() / "a.cue", "FILE \"a.bin\" BINARY\n  TRACK 01 AUDIO\n    INDEX 01 00:00:00\n");
    EXPECT_EQ(plan_image_convert(dir.path() / "a.cue", ImageOutput::iso).error().code, ErrorCode::unsupported);
    const auto unknown = parse_image_output("vcd").error();
    EXPECT_EQ(unknown.code, ErrorCode::invalid_argument);
    EXPECT_NE(unknown.message.find("ibp"), std::string::npos);  // The message names each key.
    EXPECT_EQ(parse_image_output("mds").value(), ImageOutput::alcohol);
    EXPECT_EQ(image_output_from_path("X.NRG"), std::optional<ImageOutput>{ImageOutput::nero});
    EXPECT_EQ(parse_image_output("cdi").value(), ImageOutput::discjuggler);
    EXPECT_EQ(parse_image_output("dmg-lzma").value(), ImageOutput::dmg_lzma);
    EXPECT_EQ(image_output_from_path("x.cdi"), std::optional<ImageOutput>{ImageOutput::discjuggler});
    EXPECT_EQ(image_output_from_path("X.IBP"), std::optional<ImageOutput>{ImageOutput::isobuster});
    EXPECT_EQ(parse_image_output("ibp").value(), ImageOutput::isobuster);
    EXPECT_EQ(image_output_from_path("x.dmg"), std::optional<ImageOutput>{ImageOutput::dmg});
    EXPECT_FALSE(image_output_from_path("x.txt").has_value());
}

/// A cancel before the image is complete leaves no file. A cancel in the checksums keeps the image only.
TEST(ImageConvert, CancelKeepsOnlyACompleteImage) {
    const TestDir dir;
    ImageConvertSettings settings;
    settings.input = make_disc(dir.path());
    settings.output = dir.path() / "out" / "copy.cue";
    settings.checksums = ChecksumKinds{}.with(ChecksumKind::md5);
    std::filesystem::create_directories(settings.output.parent_path());
    /// Runs the conversion, sets the cancel flag at the first report of a step, and gives the number of output files.
    const auto cancel_in = [&](std::string_view stop) {
        std::atomic<bool> cancel{false};
        const JobControl control([&](std::string_view step, f64) { cancel = cancel || step == stop; }, &cancel);
        const auto report = convert(settings, control);
        EXPECT_FALSE(report.ok());
        EXPECT_EQ(report.error().code, ErrorCode::conflict);
        const std::filesystem::directory_iterator files(settings.output.parent_path());
        return std::distance(begin(files), end(files));
    };
    EXPECT_EQ(cancel_in("Writing"), 0);
    settings.overwrite = true;
    EXPECT_EQ(cancel_in("Checksums"), 2);  // BIN and CUE.
}

/// The output table gives each container a unique key, and the DMG and user-data flags match the containers.
TEST(ImageConvert, OutputTableIsConsistent) {
    std::set<std::string> keys;
    for (const ImageOutput output : kImageOutputs) {
        EXPECT_TRUE(keys.insert(image_output_key(output)).second) << image_output_key(output);
        EXPECT_EQ(image_output_is_dmg(output), std::string_view(image_output_extension(output)) == ".dmg")
            << image_output_key(output);
        if (image_output_is_dmg(output)) {
            EXPECT_TRUE(image_output_user_data_only(output)) << image_output_key(output);
        }
    }
    EXPECT_FALSE(image_output_user_data_only(ImageOutput::bin_cue));
    EXPECT_FALSE(image_output_user_data_only(ImageOutput::isobuster));
    EXPECT_TRUE(image_output_user_data_only(ImageOutput::qcow2));
    EXPECT_TRUE(image_output_user_data_only(ImageOutput::iso));
}

}  // namespace
}  // namespace dc::fs_jobs
