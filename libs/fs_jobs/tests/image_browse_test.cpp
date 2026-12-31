// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/byte_order.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/formats/cmi_voice.hpp>
#include <deckcast/formats/sp12.hpp>
#include <deckcast/formats/wav.hpp>
#include <deckcast/fs/adfs.hpp>
#include <deckcast/fs/amiga.hpp>
#include <deckcast/fs/amiga_track.hpp>
#include <deckcast/fs/apple2.hpp>
#include <deckcast/fs/archive.hpp>
#include <deckcast/fs/block_sink.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/disc_image.hpp>
#include <deckcast/fs/dmg.hpp>
#include <deckcast/fs/ewf.hpp>
#include <deckcast/fs/fat32.hpp>
#include <deckcast/fs/iso_builder.hpp>
#include <deckcast/fs/isobuster.hpp>
#include <deckcast/fs/ntfs.hpp>
#include <deckcast/fs/packed_image.hpp>
#include <deckcast/fs/qdos.hpp>
#include <deckcast/fs/removable_drive.hpp>
#include <deckcast/fs/scp.hpp>
#include <deckcast/fs/virtual_disk.hpp>
#include <deckcast/fs_jobs/image_browse.hpp>
#include <deckcast/fs_jobs/image_convert.hpp>
#include <deckcast/fs_jobs/sample_bank_volume.hpp>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <utility>

#include <vector>
#include "akai_disk_writer.hpp"
#include "akai_sample_writer.hpp"
#include "ensoniq_instrument_writer.hpp"
#include "sp12_writer.hpp"

#include "arj_writer.hpp"
#include "chm_writer.hpp"
#include "emu_e4_image.hpp"
#include "encrypted_disc_images.hpp"
#include "exfat_image.hpp"
#include "game_disc_images.hpp"
#include "hfe_writer.hpp"
#include "hfs_image.hpp"
#include "hfsplus_image.hpp"
#include "imd_writer.hpp"
#include "iso_builder.hpp"
#include "squashfs_writer.hpp"
#include "stuffit_writer.hpp"
#include "test_dir.hpp"

namespace dc::fs_jobs {
namespace {

using test::read_file;
using test::TestDir;

/// Gives size bytes of a pattern that depends on seed.
std::vector<u8> pattern(usize size, u8 seed) {
    std::vector<u8> out(size);
    for (usize i = 0; i < size; ++i) {
        out[i] = static_cast<u8>(i * 7 + seed + (i >> 11));
    }
    return out;
}

/// The files of the test volume: a long name in a folder, a file in a subfolder, and a file in the root.
struct TestFiles {
    std::vector<u8> report = pattern(70000, 1);
    std::vector<u8> photo = pattern(5000, 2);
    std::vector<u8> readme = pattern(10, 3);
};

/// Builds a volume of the test files into a sink.
fs::IsoBuildResult build_volume(fs::BlockSink& sink, const TestFiles& files, fs::IsoBuildOptions options) {
    fs::IsoBuilder builder;
    fs::DateTime date;
    date.year = 2026;
    date.month = 12;
    date.day = 14;
    EXPECT_TRUE(
        builder
            .add_file("/Documents/Quarterly report 2026.pdf", files.report.size(), date, fs::bytes_reader(files.report))
            .ok());
    EXPECT_TRUE(
        builder.add_file("/Documents/Photos/beach.jpg", files.photo.size(), date, fs::bytes_reader(files.photo)).ok());
    EXPECT_TRUE(builder.add_file("/README.TXT", files.readme.size(), date, fs::bytes_reader(files.readme)).ok());
    options.header.label = "BROWSE_TEST";
    auto built = builder.build(sink, options);
    EXPECT_TRUE(built.ok()) << built.error().message;
    return built.ok() ? built.value() : fs::IsoBuildResult{};
}

/// Writes the test volume as an ISO file.
void write_iso(const std::filesystem::path& file, const TestFiles& files, fs::IsoBuildOptions options = {}) {
    auto sink = fs::FileSink::create(file, 2048);
    ASSERT_TRUE(sink.ok());
    build_volume(*sink.value(), files, options);
}

/// Lists a Joliet ISO file, reads a file, and gives the volume facts.
TEST(ImageBrowser, ListsAJolietIsoFile) {
    TestDir dir;
    TestFiles files;
    write_iso(dir.path() / "in.iso", files);
    auto browser = open_image_browser(dir.path() / "in.iso");
    ASSERT_TRUE(browser.ok()) << browser.error().message;
    auto& b = *browser.value();
    EXPECT_EQ(b.info().file_system, BrowseFileSystem::joliet);
    EXPECT_EQ(b.info().format, fs::ImageFormat::iso);
    EXPECT_EQ(b.info().label, "BROWSE_TEST");
    EXPECT_EQ(b.info().session, 1);

    auto root = b.list("/");
    ASSERT_TRUE(root.ok()) << root.error().message;
    ASSERT_EQ(root.value().size(), 2U);
    EXPECT_EQ(root.value()[0].name, "Documents");  // Folders first.
    EXPECT_TRUE(root.value()[0].folder);
    EXPECT_EQ(root.value()[1].name, "README.TXT");
    EXPECT_EQ(root.value()[1].size, 10U);

    auto docs = b.list("/Documents");
    ASSERT_TRUE(docs.ok());
    ASSERT_EQ(docs.value().size(), 2U);
    EXPECT_EQ(docs.value()[0].name, "Photos");
    EXPECT_EQ(docs.value()[1].name, "Quarterly report 2026.pdf");
    EXPECT_EQ(docs.value()[1].modified.year, 2026);

    std::vector<u8> head(100);
    auto n = b.read("/Documents/Quarterly report 2026.pdf", 1000, head);
    ASSERT_TRUE(n.ok());
    EXPECT_EQ(n.value(), 100U);
    EXPECT_TRUE(std::equal(head.begin(), head.end(), files.report.begin() + 1000));

    EXPECT_EQ(b.list("/Nothing").error().code, ErrorCode::not_found);
    EXPECT_EQ(b.list("/README.TXT").error().code, ErrorCode::invalid_argument);
    EXPECT_TRUE(b.stat("/Documents/Photos/beach.jpg").ok());
}

/// Opens the files of a volume in compressed ISO files, virtual disks and IsoBuster images, and converts each one back
/// to an ISO file.
TEST(ImageBrowser, OpensCompressedIsosAndVirtualDisks) {
    TestDir dir;
    TestFiles files;
    write_iso(dir.path() / "in.iso", files);
    const auto iso = read_file(dir.path() / "in.iso");
    auto disc = fs::open_disc_image(dir.path() / "in.iso");
    ASSERT_TRUE(disc.ok()) << disc.error().message;

    struct Case {
        const char* name;
        fs::ImageFormat format;
    };
    const std::vector<Case> cases{{"a.cso", fs::ImageFormat::cso},
                                  {"b.zso", fs::ImageFormat::zso},
                                  {"c.gz", fs::ImageFormat::gzip},
                                  {"d.zip", fs::ImageFormat::zip},
                                  {"e.vhd", fs::ImageFormat::vhd},
                                  {"f.vhdx", fs::ImageFormat::vhdx},
                                  {"g.vmdk", fs::ImageFormat::vmdk},
                                  {"h.vdi", fs::ImageFormat::vdi},
                                  {"i.qcow2", fs::ImageFormat::qcow},
                                  {"j.ibp", fs::ImageFormat::isobuster},
                                  {"k.ibdat", fs::ImageFormat::isobuster_dump}};
    const auto packed = [](fs::PackedFormat f) {
        fs::PackOptions o;
        o.format = f;
        return o;
    };
    const auto disk = [](fs::VirtualDiskFormat f) {
        fs::VirtualDiskOptions o;
        o.format = f;
        return o;
    };
    ASSERT_TRUE(fs::write_packed_image(dir.path() / "a.cso", *disc.value(), packed(fs::PackedFormat::cso)).ok());
    ASSERT_TRUE(fs::write_packed_image(dir.path() / "b.zso", *disc.value(), packed(fs::PackedFormat::zso)).ok());
    ASSERT_TRUE(fs::write_packed_image(dir.path() / "c.gz", *disc.value(), packed(fs::PackedFormat::gzip)).ok());
    ASSERT_TRUE(fs::write_packed_image(dir.path() / "d.zip", *disc.value(), packed(fs::PackedFormat::zip)).ok());
    ASSERT_TRUE(fs::write_virtual_disk(dir.path() / "e.vhd", *disc.value(), disk(fs::VirtualDiskFormat::vhd)).ok());
    ASSERT_TRUE(fs::write_virtual_disk(dir.path() / "f.vhdx", *disc.value(), disk(fs::VirtualDiskFormat::vhdx)).ok());
    ASSERT_TRUE(fs::write_virtual_disk(dir.path() / "g.vmdk", *disc.value(), disk(fs::VirtualDiskFormat::vmdk)).ok());
    ASSERT_TRUE(fs::write_virtual_disk(dir.path() / "h.vdi", *disc.value(), disk(fs::VirtualDiskFormat::vdi)).ok());
    ASSERT_TRUE(fs::write_virtual_disk(dir.path() / "i.qcow2", *disc.value(), disk(fs::VirtualDiskFormat::qcow2)).ok());
    ASSERT_TRUE(fs::write_ibp(dir.path() / "j.ibp", *disc.value()).ok());
    ASSERT_TRUE(fs::write_ib_dump(dir.path() / "k.ibdat", *disc.value()).ok());

    for (const auto& c : cases) {
        const auto file = dir.path() / c.name;
        auto browser = open_image_browser(file);
        ASSERT_TRUE(browser.ok()) << c.name << ": " << browser.error().message;
        auto& b = *browser.value();
        EXPECT_EQ(b.info().format, c.format) << c.name;
        EXPECT_EQ(b.info().label, "BROWSE_TEST") << c.name;
        std::vector<u8> head(100);
        auto n = b.read("/Documents/Quarterly report 2026.pdf", 1000, head);
        ASSERT_TRUE(n.ok()) << c.name;
        EXPECT_TRUE(std::equal(head.begin(), head.end(), files.report.begin() + 1000)) << c.name;

        ImageConvertSettings settings;
        settings.input = file;
        settings.output = dir.path() / (std::string(c.name) + ".iso");
        settings.format = ImageOutput::iso;
        auto converted = ImageConvertJob(settings).run();
        ASSERT_TRUE(converted.ok()) << c.name << ": " << converted.error().message;
        auto back = read_file(settings.output);
        // A virtual disk rounds the size up to whole sectors of 512 bytes or blocks; the start is the ISO file.
        ASSERT_GE(back.size(), iso.size()) << c.name;
        back.resize(iso.size());
        EXPECT_EQ(back, iso) << c.name;
    }
}

/// Extracts the root folder and one folder; the files are the same as the source.
TEST(ImageBrowser, ExtractsFilesAndFolders) {
    TestDir dir;
    TestFiles files;
    write_iso(dir.path() / "in.iso", files);
    auto browser = open_image_browser(dir.path() / "in.iso");
    ASSERT_TRUE(browser.ok());

    u64 last_done = 0;
    u64 last_total = 0;
    auto all = browser.value()->extract("/", dir.path() / "all", [&](u64 done, u64 total, const std::string&) {
        EXPECT_GE(done, last_done);
        last_done = done;
        last_total = total;
    });
    ASSERT_TRUE(all.ok()) << all.error().message;
    EXPECT_EQ(all.value().files, 3U);
    EXPECT_EQ(all.value().bytes, 75010U);
    EXPECT_TRUE(all.value().failed.empty());
    EXPECT_EQ(last_done, 75010U);
    EXPECT_EQ(last_total, 75010U);
    EXPECT_EQ(read_file(dir.path() / "all" / "Documents" / "Quarterly report 2026.pdf"), files.report);
    EXPECT_EQ(read_file(dir.path() / "all" / "Documents" / "Photos" / "beach.jpg"), files.photo);
    EXPECT_EQ(read_file(dir.path() / "all" / "README.TXT"), files.readme);

    auto one = browser.value()->extract("/Documents/Photos", dir.path() / "one");
    ASSERT_TRUE(one.ok());
    EXPECT_EQ(one.value().files, 1U);
    EXPECT_EQ(read_file(dir.path() / "one" / "Photos" / "beach.jpg"), files.photo);

    auto file = browser.value()->extract("/README.TXT", dir.path() / "file");
    ASSERT_TRUE(file.ok());
    EXPECT_EQ(read_file(dir.path() / "file" / "README.TXT"), files.readme);

    std::atomic<bool> cancel{true};
    EXPECT_EQ(browser.value()->extract("/", dir.path() / "cancelled", {}, &cancel).error().code, ErrorCode::conflict);
}

/// A bridge volume opens as UDF, or as ISO 9660 when the options ask for it.
TEST(ImageBrowser, OpensUdfOrIsoOfABridgeVolume) {
    TestDir dir;
    TestFiles files;
    fs::IsoBuildOptions options;
    options.udf = fs::UdfRevision::r2_01;
    write_iso(dir.path() / "bridge.iso", files, options);

    auto udf = open_image_browser(dir.path() / "bridge.iso");
    ASSERT_TRUE(udf.ok()) << udf.error().message;
    EXPECT_EQ(udf.value()->info().file_system, BrowseFileSystem::udf);
    EXPECT_TRUE(udf.value()->info().has_iso);
    EXPECT_TRUE(udf.value()->info().has_udf);
    auto docs = udf.value()->list("/Documents");
    ASSERT_TRUE(docs.ok()) << docs.error().message;
    ASSERT_EQ(docs.value().size(), 2U);
    EXPECT_EQ(docs.value()[1].name, "Quarterly report 2026.pdf");
    ASSERT_TRUE(udf.value()->extract("/Documents/Quarterly report 2026.pdf", dir.path() / "u").ok());
    EXPECT_EQ(read_file(dir.path() / "u" / "Quarterly report 2026.pdf"), files.report);

    BrowseOptions prefer_iso;
    prefer_iso.prefer_iso = true;
    auto iso = open_image_browser(dir.path() / "bridge.iso", prefer_iso);
    ASSERT_TRUE(iso.ok());
    EXPECT_EQ(iso.value()->info().file_system, BrowseFileSystem::joliet);

    // The list has all three, and the numbers do not depend on the one that is open.
    for (const auto* browser : {udf.value().get(), iso.value().get()}) {
        const auto& volumes = browser->info().volumes;
        ASSERT_EQ(volumes.size(), 3U);
        EXPECT_EQ(volumes[0].file_system, BrowseFileSystem::iso9660);
        EXPECT_EQ(volumes[1].file_system, BrowseFileSystem::joliet);
        EXPECT_EQ(volumes[2].file_system, BrowseFileSystem::udf);
        EXPECT_EQ(describe_volume(volumes[2]), "UDF");
    }
    EXPECT_EQ(udf.value()->info().volume, 3);
    EXPECT_EQ(iso.value()->info().volume, 2);
}

/// A BIN/CUE image with ISO 9660, two Joliet descriptors and ISO 9660:1999 lists all four file systems and opens each
/// one, although they point to the same sectors.
TEST(ImageBrowser, ListsEachFileSystemOfADisc) {
    TestDir dir;
    test::write_file(dir.path() / "in.iso", fs::test::build_iso_with_four_trees());
    ImageConvertSettings settings;
    settings.input = dir.path() / "in.iso";
    settings.output = dir.path() / "disc.cue";
    settings.format = ImageOutput::bin_cue;
    ASSERT_TRUE(ImageConvertJob(settings).run().ok());

    auto first = open_image_browser(settings.output);
    ASSERT_TRUE(first.ok()) << first.error().message;
    EXPECT_EQ(first.value()->info().volume, 2);
    const auto volumes = first.value()->info().volumes;
    const std::vector<std::pair<std::string, std::string>> expected{
        {"ISO 9660, descriptor in sector 16", "README.TXT"},
        {"Joliet, level 3, descriptor in sector 17", "A long name of the file.txt"},
        {"Joliet, level 1, descriptor in sector 18", "Readme.txt"},
        {"ISO 9660:1999, descriptor in sector 19", "README.TXT"}};
    ASSERT_EQ(volumes.size(), expected.size());
    for (usize i = 0; i < expected.size(); ++i) {
        SCOPED_TRACE(expected[i].first);
        EXPECT_EQ(volumes[i].number, static_cast<int>(i) + 1);
        EXPECT_EQ(describe_volume(volumes[i]), expected[i].first);
        BrowseOptions options;
        options.volume = volumes[i].number;
        auto browser = open_image_browser(settings.output, options);
        ASSERT_TRUE(browser.ok()) << browser.error().message;
        EXPECT_EQ(browser.value()->info().volume, volumes[i].number);
        EXPECT_EQ(browser.value()->info().file_system, volumes[i].file_system);
        auto root = browser.value()->list("/");
        ASSERT_TRUE(root.ok()) << root.error().message;
        ASSERT_EQ(root.value().size(), 1U);
        EXPECT_EQ(root.value()[0].name, expected[i].second);
        std::vector<u8> data(5);
        ASSERT_TRUE(browser.value()->read("/" + expected[i].second, 0, data).ok());
        EXPECT_EQ(std::string(data.begin(), data.end()), "hello");
    }
    BrowseOptions missing;
    missing.volume = 5;
    EXPECT_EQ(open_image_browser(settings.output, missing).error().code, ErrorCode::not_found);
}

/// Gives the files of the HFS test volume: a folder with a text file, and a file in the root.
std::vector<fs::test::HfsTestEntry> hfs_entries() {
    return {{2, 16, "Read Me", false, pattern(3000, 4)},
            {2, 17, "Mac Stuff", true, {}},
            {17, 18, "Notes/2026", false, pattern(700, 5)}};
}

using test::write_file;

/// An image with only an HFS volume opens as HFS. A "/" in a Mac name shows as ":", which extract() writes as "_".
TEST(ImageBrowser, OpensAnHfsVolume) {
    TestDir dir;
    auto image = fs::test::build_hfs("Mac Disc", hfs_entries());
    image.resize((image.size() + 2047) / 2048 * 2048, 0);
    write_file(dir.path() / "mac.iso", image);

    auto browser = open_image_browser(dir.path() / "mac.iso");
    ASSERT_TRUE(browser.ok()) << browser.error().message;
    auto& b = *browser.value();
    EXPECT_EQ(b.info().file_system, BrowseFileSystem::hfs);
    EXPECT_STREQ(to_string(b.info().file_system), "HFS");
    EXPECT_EQ(b.info().label, "Mac Disc");
    EXPECT_TRUE(b.info().has_hfs);
    EXPECT_FALSE(b.info().has_iso);
    auto root = b.list("/");
    ASSERT_TRUE(root.ok()) << root.error().message;
    ASSERT_EQ(root.value().size(), 2U);
    EXPECT_EQ(root.value()[0].name, "Mac Stuff");
    EXPECT_TRUE(root.value()[0].folder);
    EXPECT_EQ(root.value()[1].name, "Read Me");
    auto stuff = b.list("/Mac Stuff");
    ASSERT_TRUE(stuff.ok()) << stuff.error().message;
    ASSERT_EQ(stuff.value().size(), 1U);
    EXPECT_EQ(stuff.value()[0].name, "Notes:2026");
    ASSERT_TRUE(b.extract("/Mac Stuff", dir.path() / "out").ok());
    EXPECT_EQ(read_file(dir.path() / "out" / "Mac Stuff" / "Notes_2026"), pattern(700, 5));
}

/// A hybrid disc (ISO 9660 and HFS in an Apple partition map) opens as ISO 9660, or as HFS when the options ask.
TEST(ImageBrowser, OpensTheHfsSideOfAHybridDisc) {
    TestDir dir;
    TestFiles files;
    write_iso(dir.path() / "hybrid.iso", files);
    auto image = read_file(dir.path() / "hybrid.iso");
    const auto hfs = fs::test::build_hfs("Mac Side", hfs_entries());
    const usize at = image.size();
    image.resize((at + hfs.size() + 2047) / 2048 * 2048, 0);
    std::copy(hfs.begin(), hfs.end(), image.begin() + static_cast<std::ptrdiff_t>(at));
    // The Apple partition map in the system area: the driver descriptor and one partition entry.
    fs::test::hfs_put16(image, 0, 0x4552);
    fs::test::hfs_put16(image, 2, 512);
    fs::test::hfs_put16(image, 512, 0x504D);
    fs::test::hfs_put32(image, 512 + 4, 1);
    fs::test::hfs_put32(image, 512 + 8, static_cast<u32>(at / 512));
    fs::test::hfs_put32(image, 512 + 12, static_cast<u32>(hfs.size() / 512));
    const std::string type = "Apple_HFS";
    std::copy(type.begin(), type.end(), image.begin() + 512 + 48);
    write_file(dir.path() / "hybrid.iso", image);

    auto iso = open_image_browser(dir.path() / "hybrid.iso");
    ASSERT_TRUE(iso.ok()) << iso.error().message;
    EXPECT_EQ(iso.value()->info().file_system, BrowseFileSystem::joliet);
    EXPECT_TRUE(iso.value()->info().has_hfs);

    BrowseOptions prefer_hfs;
    prefer_hfs.prefer_hfs = true;
    auto mac = open_image_browser(dir.path() / "hybrid.iso", prefer_hfs);
    ASSERT_TRUE(mac.ok()) << mac.error().message;
    EXPECT_EQ(mac.value()->info().file_system, BrowseFileSystem::hfs);
    EXPECT_EQ(mac.value()->info().label, "Mac Side");
    EXPECT_TRUE(mac.value()->info().has_iso);
    EXPECT_EQ(mac.value()->info().volumes.size(), 3U);  // ISO 9660, Joliet and HFS.
    EXPECT_EQ(mac.value()->info().volume, 3);
    ASSERT_TRUE(mac.value()->extract("/Read Me", dir.path() / "m").ok());
    EXPECT_EQ(read_file(dir.path() / "m" / "Read Me"), pattern(3000, 4));
}

/// A BIN/CUE copy of the volume (raw 2352-byte sectors) gives the same files.
TEST(ImageBrowser, ReadsRawSectorImages) {
    TestDir dir;
    TestFiles files;
    write_iso(dir.path() / "in.iso", files);
    ImageConvertSettings settings;
    settings.input = dir.path() / "in.iso";
    settings.output = dir.path() / "copy.cue";
    settings.format = ImageOutput::bin_cue;
    ASSERT_TRUE(ImageConvertJob(settings).run().ok());
    auto browser = open_image_browser(dir.path() / "copy.cue");
    ASSERT_TRUE(browser.ok()) << browser.error().message;
    EXPECT_EQ(browser.value()->info().format, fs::ImageFormat::cue);
    ASSERT_TRUE(browser.value()->extract("/", dir.path() / "out").ok());
    EXPECT_EQ(read_file(dir.path() / "out" / "Documents" / "Quarterly report 2026.pdf"), files.report);
}

/// An enhanced CD (audio in session 1, data in session 2) opens the volume of session 2, whose extents are absolute.
TEST(ImageBrowser, OpensTheDataSessionOfAnEnhancedCd) {
    TestDir dir;
    TestFiles files;
    // 400 sectors of audio, then the data session at 400 + 11400 (the lead-out, lead-in and pregap).
    constexpr u32 kAudio = 400;
    constexpr u32 kDataStart = kAudio + 11400;
    {
        std::ofstream audio(dir.path() / "audio.bin", std::ios::binary);
        const auto samples = pattern(usize{kAudio} * fs::kRawSectorBytes, 9);
        audio.write(reinterpret_cast<const char*>(samples.data()), static_cast<std::streamsize>(samples.size()));
    }
    fs::MemorySink sink(2048);
    fs::IsoBuildOptions options;
    options.session_start = kDataStart;
    build_volume(sink, files, options);
    const auto& user = sink.bytes();
    {
        std::ofstream data(dir.path() / "second.bin", std::ios::binary);
        std::array<u8, fs::kRawSectorBytes> raw{};
        for (usize i = 0; i * 2048 < user.size(); ++i) {
            fs::encode_mode1_sector(static_cast<u32>(kDataStart + i),
                                    std::span<const u8, fs::kUserSectorBytes>(user.data() + i * 2048, 2048), raw);
            data.write(reinterpret_cast<const char*>(raw.data()), static_cast<std::streamsize>(raw.size()));
        }
    }
    {
        std::ofstream cue(dir.path() / "enhanced.cue");
        cue << "REM SESSION 01\nFILE \"audio.bin\" BINARY\n  TRACK 01 AUDIO\n    INDEX 01 00:00:00\n"
               "REM SESSION 02\nFILE \"second.bin\" BINARY\n  TRACK 02 MODE1/2352\n    INDEX 01 00:00:00\n";
    }
    auto browser = open_image_browser(dir.path() / "enhanced.cue");
    ASSERT_TRUE(browser.ok()) << browser.error().message;
    EXPECT_EQ(browser.value()->info().session, 2);
    EXPECT_EQ(browser.value()->info().sessions, 2);
    EXPECT_EQ(browser.value()->info().track, 2);
    ASSERT_TRUE(browser.value()->extract("/Documents/Photos/beach.jpg", dir.path() / "out").ok());
    EXPECT_EQ(read_file(dir.path() / "out" / "beach.jpg"), files.photo);

    BrowseOptions first;
    first.session = 1;
    EXPECT_EQ(open_image_browser(dir.path() / "enhanced.cue", first).error().code, ErrorCode::not_found);
}

/// Names that could leave the destination folder become safe names.
TEST(ImageBrowser, MakesSafeFileNames) {
    EXPECT_EQ(safe_file_name(".."), "_");
    EXPECT_EQ(safe_file_name("."), "_");
    EXPECT_EQ(safe_file_name(""), "_");
    EXPECT_EQ(safe_file_name("../etc/passwd"), ".._etc_passwd");
    EXPECT_EQ(safe_file_name("C:\\a"), "C__a");
    EXPECT_EQ(safe_file_name("photo 1.jpg"), "photo 1.jpg");
    EXPECT_EQ(safe_file_name("caf\xC3\xA9"), "caf\xC3\xA9");
}

/// An image without a data track and a file that is not an image fail.
TEST(ImageBrowser, RefusesImagesWithoutAFileSystem) {
    TestDir dir;
    {
        std::ofstream audio(dir.path() / "audio.bin", std::ios::binary);
        const std::vector<char> zeros(fs::kRawSectorBytes * 300, 0);
        audio.write(zeros.data(), static_cast<std::streamsize>(zeros.size()));
        std::ofstream cue(dir.path() / "audio.cue");
        cue << "FILE \"audio.bin\" BINARY\n  TRACK 01 AUDIO\n    INDEX 01 00:00:00\n";
    }
    EXPECT_EQ(open_image_browser(dir.path() / "audio.cue").error().code, ErrorCode::not_found);
    {
        std::ofstream blank(dir.path() / "blank.iso", std::ios::binary);
        const std::vector<char> zeros(2048 * 40, 0);
        blank.write(zeros.data(), static_cast<std::streamsize>(zeros.size()));
    }
    EXPECT_EQ(open_image_browser(dir.path() / "blank.iso").error().code, ErrorCode::unsupported);
}

using test::write_text;

/// Opens a volume on a source of sectors, and refuses a track outside the source.
TEST(ImageBrowser, OpensASource) {
    TestDir dir;
    TestFiles files;
    write_iso(dir.path() / "in.iso", files);
    auto source = fs::FileSource::open(dir.path() / "in.iso", fs::kUserSectorBytes);
    ASSERT_TRUE(source.ok());
    const u64 blocks = source.value()->block_count();
    BrowseTrack track;
    track.end = blocks + 1;
    EXPECT_EQ(open_source_browser(std::move(source.value()), track).error().code, ErrorCode::invalid_argument);
    source = fs::FileSource::open(dir.path() / "in.iso", fs::kUserSectorBytes);
    ASSERT_TRUE(source.ok());
    track.end = blocks;
    auto browser = open_source_browser(std::move(source.value()), track);
    ASSERT_TRUE(browser.ok()) << browser.error().message;
    EXPECT_FALSE(browser.value()->info().disc);
    EXPECT_EQ(browser.value()->info().label, "BROWSE_TEST");
}

/// The first sector of the FAT32 partition of the test disk.
constexpr u32 kFatStart = 2048 + 16384;

/// Makes a hard disk of 64 MiB: partition 1 (8 MiB, type 07h) has an NTFS boot sector, partition 2 (the rest, type
/// 0Ch) has a FAT32 volume with the test files. Without an MBR, the disk is one FAT32 volume ("superfloppy").
fs::MemoryDrive make_disk(const TestFiles& files, bool mbr) {
    fs::MemoryDrive drive(u64{64} << 20U);
    const auto reader = [](const std::vector<u8>& data) {
        /// Copies bytes of the file.
        return [&data](u64 offset, std::span<u8> out) -> Result<void> {
            std::copy_n(data.begin() + static_cast<std::ptrdiff_t>(offset), out.size(), out.begin());
            return {};
        };
    };
    std::vector<fs::FatNode> nodes{
        {"Documents/Quarterly report 2026.pdf", false, files.report.size(), {}, reader(files.report)},
        {"Documents/Photos/beach.jpg", false, files.photo.size(), {}, reader(files.photo)},
        {"README.TXT", false, files.readme.size(), {}, reader(files.readme)},
    };
    fs::Fat32Options options;
    options.label = "DISK TEST";
    const u64 start = mbr ? u64{kFatStart} * 512 : 0;
    options.hidden_sectors = mbr ? kFatStart : 0;
    EXPECT_TRUE(fs::write_fat32(drive, start, drive.size() - start, nodes, options).ok());
    if (mbr) {
        const std::array<fs::MbrPartition, 2> parts{{
            {0x07, false, 2048, 16384},
            {0x0C, false, kFatStart, static_cast<u32>(drive.size() / 512) - kFatStart},
        }};
        auto sector = fs::make_mbr(parts, fs::no_bios_boot_code(), 0x12345678);
        EXPECT_TRUE(sector.ok());
        std::copy(sector.value().begin(), sector.value().end(), drive.bytes().begin());
        const std::string ntfs = "\xEB\x52\x90NTFS    ";
        std::copy(ntfs.begin(), ntfs.end(), drive.bytes().begin() + 2048 * 512);
    }
    return drive;
}

/// Opens the FAT32 partition of a VHD and an E01 of a hard disk, and lists the partitions.
TEST(ImageBrowser, OpensTheFatPartitionOfAHardDisk) {
    TestDir dir;
    const TestFiles files;
    auto drive = make_disk(files, true);
    fs::MemorySource disk(drive.bytes(), 512);
    fs::VirtualDiskOptions vhd;
    vhd.format = fs::VirtualDiskFormat::vhd;
    ASSERT_TRUE(fs::write_virtual_disk(dir.path() / "disk.vhd", disk, vhd).ok());
    ASSERT_TRUE(fs::write_ewf(dir.path() / "disk.E01", disk).ok());

    for (const char* name : {"disk.vhd", "disk.E01"}) {
        auto browser = open_image_browser(dir.path() / name);
        ASSERT_TRUE(browser.ok()) << name << ": " << browser.error().message;
        auto& b = *browser.value();
        const auto& info = b.info();
        EXPECT_EQ(info.partition_scheme, "MBR") << name;
        EXPECT_EQ(info.partition, 2) << name;
        EXPECT_EQ(info.file_system, BrowseFileSystem::fat32) << name;
        EXPECT_EQ(info.label, "DISK TEST") << name;
        ASSERT_EQ(info.partitions.size(), 2U) << name;
        EXPECT_EQ(info.partitions[0].file_system, "NTFS");
        EXPECT_FALSE(info.partitions[0].readable);
        EXPECT_EQ(info.partitions[0].offset, u64{2048} * 512);
        EXPECT_EQ(info.partitions[1].file_system, "FAT32");
        EXPECT_TRUE(info.partitions[1].readable);
        EXPECT_EQ(info.partitions[1].offset, u64{kFatStart} * 512);

        auto root = b.list("/");
        ASSERT_TRUE(root.ok()) << root.error().message;
        ASSERT_EQ(root.value().size(), 2U);
        EXPECT_EQ(root.value()[0].name, "Documents");
        EXPECT_EQ(root.value()[1].name, "README.TXT");
        std::vector<u8> report(files.report.size());
        auto n = b.read("/Documents/Quarterly report 2026.pdf", 0, report);
        ASSERT_TRUE(n.ok()) << n.error().message;
        EXPECT_EQ(n.value(), files.report.size());
        EXPECT_EQ(report, files.report);

        auto out = b.extract("/Documents", dir.path() / (std::string(name) + "-out"));
        ASSERT_TRUE(out.ok()) << out.error().message;
        EXPECT_EQ(out.value().files, 2U);
        EXPECT_EQ(read_file(dir.path() / (std::string(name) + "-out") / "Documents" / "Photos" / "beach.jpg"),
                  files.photo);
    }
}

/// Gives the HFS+ test volume: a folder with a file, and a file with both forks in the root.
std::vector<u8> hfsplus_volume() {
    std::vector<fs::test::HfsPlusTestEntry> entries(3);
    entries[0].id = 16;
    entries[0].name = u"Projects";
    entries[0].folder = true;
    entries[1].parent = 16;
    entries[1].id = 17;
    entries[1].name = u"Mix notes";
    entries[1].data = pattern(5000, 6);
    entries[2].id = 18;
    entries[2].name = u"Songé";
    entries[2].data = pattern(1200, 7);
    entries[2].resource = pattern(300, 8);
    fs::test::HfsPlusTestOptions options;
    options.label = u"Studio HD";
    return fs::test::build_hfsplus(entries, options);
}

/// An image with only an HFS+ volume opens as HFS+, and a disk with HFS+ in an MBR partition opens that partition.
TEST(ImageBrowser, OpensAnHfsPlusVolume) {
    TestDir dir;
    auto volume = hfsplus_volume();
    auto image = volume;
    image.resize((image.size() + 2047) / 2048 * 2048, 0);
    write_file(dir.path() / "mac.iso", image);

    auto browser = open_image_browser(dir.path() / "mac.iso");
    ASSERT_TRUE(browser.ok()) << browser.error().message;
    auto& b = *browser.value();
    EXPECT_EQ(b.info().file_system, BrowseFileSystem::hfsplus);
    EXPECT_STREQ(to_string(b.info().file_system), "HFS+");
    EXPECT_EQ(b.info().label, "Studio HD");
    EXPECT_TRUE(b.info().has_hfs);
    auto root = b.list("/");
    ASSERT_TRUE(root.ok()) << root.error().message;
    ASSERT_EQ(root.value().size(), 2U);
    EXPECT_EQ(root.value()[0].name, "Projects");
    EXPECT_EQ(root.value()[1].name, "Song\xC3\xA9");
    std::vector<u8> notes(5000);
    auto n = b.read("/Projects/Mix notes", 0, notes);
    ASSERT_TRUE(n.ok()) << n.error().message;
    EXPECT_EQ(n.value(), notes.size());
    EXPECT_EQ(notes, pattern(5000, 6));

    // A disk with one partition of type AFh (Apple HFS+) at sector 2048, as a VHD.
    std::vector<u8> disk(2048 * 512, 0);
    const std::array<fs::MbrPartition, 1> parts{{{0xAF, false, 2048, static_cast<u32>(volume.size() / 512)}}};
    auto sector = fs::make_mbr(parts, fs::no_bios_boot_code(), 0x2468ACE0);
    ASSERT_TRUE(sector.ok());
    std::copy(sector.value().begin(), sector.value().end(), disk.begin());
    disk.insert(disk.end(), volume.begin(), volume.end());
    disk.resize((disk.size() + 0xFFFFF) / 0x100000 * 0x100000, 0);
    fs::MemorySource source(disk, 512);
    fs::VirtualDiskOptions vhd;
    vhd.format = fs::VirtualDiskFormat::vhd;
    ASSERT_TRUE(fs::write_virtual_disk(dir.path() / "mac.vhd", source, vhd).ok());
    auto on_disk = open_image_browser(dir.path() / "mac.vhd");
    ASSERT_TRUE(on_disk.ok()) << on_disk.error().message;
    const auto& info = on_disk.value()->info();
    EXPECT_EQ(info.partition_scheme, "MBR");
    EXPECT_EQ(info.partition, 1);
    EXPECT_EQ(info.file_system, BrowseFileSystem::hfsplus);
    ASSERT_EQ(info.partitions.size(), 1U);
    EXPECT_EQ(info.partitions[0].file_system, "HFS+");
    EXPECT_TRUE(info.partitions[0].readable);
    std::vector<u8> song(1200);
    auto m = on_disk.value()->read("/Song\xC3\xA9", 0, song);
    ASSERT_TRUE(m.ok()) << m.error().message;
    EXPECT_EQ(song, pattern(1200, 7));
}

/// Names the file system of a partition that the browser does not read, and a partition that is not there.
TEST(ImageBrowser, TellsWhichPartitionsItCannotOpen) {
    TestDir dir;
    const TestFiles files;
    auto drive = make_disk(files, true);
    fs::MemorySource disk(drive.bytes(), 512);
    fs::VirtualDiskOptions vhd;
    vhd.format = fs::VirtualDiskFormat::vhd;
    ASSERT_TRUE(fs::write_virtual_disk(dir.path() / "disk.vhd", disk, vhd).ok());

    BrowseOptions options;
    options.partition = 1;
    auto ntfs = open_image_browser(dir.path() / "disk.vhd", options);
    ASSERT_FALSE(ntfs.ok());
    EXPECT_EQ(ntfs.error().code, ErrorCode::unsupported);
    EXPECT_NE(ntfs.error().message.find("NTFS"), std::string::npos) << ntfs.error().message;

    options.partition = 9;
    auto missing = open_image_browser(dir.path() / "disk.vhd", options);
    ASSERT_FALSE(missing.ok());
    EXPECT_EQ(missing.error().code, ErrorCode::not_found);

    options.partition = 2;
    auto fat = open_image_browser(dir.path() / "disk.vhd", options);
    ASSERT_TRUE(fat.ok()) << fat.error().message;
    EXPECT_EQ(fat.value()->info().partition, 2);
}

/// Opens a disk with one FAT32 volume and no partition table.
TEST(ImageBrowser, OpensAFatVolumeWithoutPartitions) {
    TestDir dir;
    const TestFiles files;
    auto drive = make_disk(files, false);
    fs::MemorySource disk(drive.bytes(), 512);
    fs::VirtualDiskOptions vhd;
    vhd.format = fs::VirtualDiskFormat::vhd;
    ASSERT_TRUE(fs::write_virtual_disk(dir.path() / "volume.vhd", disk, vhd).ok());
    auto browser = open_image_browser(dir.path() / "volume.vhd");
    ASSERT_TRUE(browser.ok()) << browser.error().message;
    const auto& info = browser.value()->info();
    EXPECT_TRUE(info.partition_scheme.empty());
    EXPECT_EQ(info.partition, 0);
    EXPECT_TRUE(info.partitions.empty());
    EXPECT_EQ(info.file_system, BrowseFileSystem::fat32);
    auto readme = browser.value()->stat("/README.TXT");
    ASSERT_TRUE(readme.ok()) << readme.error().message;
    EXPECT_EQ(readme.value().size, files.readme.size());
}

/// The first sector of the NTFS partition and of the exFAT partition of the second test disk, and their sectors.
constexpr u32 kNtfsStart = 2048;
constexpr u32 kNtfsSectors = 32768;
constexpr u32 kExfatStart = kNtfsStart + kNtfsSectors;
constexpr u32 kExfatSectors = 16384;

/// Writes the test files to an NTFS volume with the label "NTFS TEST" at a byte offset of the drive.
void write_ntfs_files(fs::RawDrive& drive, u64 offset, u64 bytes, const TestFiles& files, u32 hidden_sectors) {
    /// Gives the reader of a file.
    const auto reader = [](const std::vector<u8>& data) {
        /// Copies bytes of the file.
        return [&data](u64 at, std::span<u8> out) -> Result<void> {
            std::copy_n(data.begin() + static_cast<std::ptrdiff_t>(at), out.size(), out.begin());
            return {};
        };
    };
    std::vector<fs::FatNode> nodes{
        {"Documents/Quarterly report 2026.pdf", false, files.report.size(), {}, reader(files.report)},
        {"Documents/Photos/beach.jpg", false, files.photo.size(), {}, reader(files.photo)},
        {"README.TXT", false, files.readme.size(), {}, reader(files.readme)},
    };
    fs::NtfsOptions options;
    options.label = "NTFS TEST";
    options.hidden_sectors = hidden_sectors;
    auto written = fs::write_ntfs(drive, offset, bytes, nodes, options);
    EXPECT_TRUE(written.ok()) << written.error().message;
}

/// Makes an exFAT volume of 8 MiB with the label "EXFAT TEST", the folder Documents with the report, and README.TXT.
std::vector<u8> make_exfat(const TestFiles& files) {
    fs::test::ExfatImage img(kExfatSectors);
    std::vector<u8> root(32, 0);
    root[0] = 0x83;
    const std::u16string label = u"EXFAT TEST";
    root[1] = static_cast<u8>(label.size());
    for (usize i = 0; i < label.size(); ++i) {
        root[2 + 2 * i] = static_cast<u8>(label[i]);
    }
    constexpr u32 kCluster = fs::test::ExfatImage::kCluster;
    const auto report_clusters = static_cast<u32>((files.report.size() + kCluster - 1) / kCluster);
    const u32 report_at = img.allocate(report_clusters, false);
    img.write_data(report_at, files.report, false);
    const auto report = fs::test::ExfatImage::entry_set(u"Quarterly report 2026.pdf", 0x20, report_at,
                                                        files.report.size(), files.report.size(), true);
    const u32 documents_at = img.allocate(1, false);
    img.write_data(documents_at, report, false);
    const auto documents = fs::test::ExfatImage::entry_set(u"Documents", 0x10, documents_at, kCluster, kCluster, true);
    root.insert(root.end(), documents.begin(), documents.end());
    const u32 readme_at = img.allocate(1, false);
    img.write_data(readme_at, files.readme, false);
    const auto readme =
        fs::test::ExfatImage::entry_set(u"README.TXT", 0x20, readme_at, files.readme.size(), files.readme.size(), true);
    root.insert(root.end(), readme.begin(), readme.end());
    std::copy(root.begin(), root.end(), img.bytes.begin() + static_cast<std::ptrdiff_t>(img.cluster_at(4)));
    return img.bytes;
}

/// Makes a hard disk with an MBR: partition 1 (16 MiB, type 07h) has NTFS, partition 2 (8 MiB, type 07h) has exFAT.
fs::MemoryDrive make_ntfs_exfat_disk(const TestFiles& files) {
    fs::MemoryDrive drive(u64{kExfatStart + kExfatSectors + 2048} * 512);
    write_ntfs_files(drive, u64{kNtfsStart} * 512, u64{kNtfsSectors} * 512, files, kNtfsStart);
    const auto exfat = make_exfat(files);
    std::copy(exfat.begin(), exfat.end(), drive.bytes().begin() + std::ptrdiff_t{kExfatStart} * 512);
    const std::array<fs::MbrPartition, 2> parts{{
        {0x07, false, kNtfsStart, kNtfsSectors},
        {0x07, false, kExfatStart, kExfatSectors},
    }};
    auto sector = fs::make_mbr(parts, fs::no_bios_boot_code(), 0x2026);
    EXPECT_TRUE(sector.ok());
    std::copy(sector.value().begin(), sector.value().end(), drive.bytes().begin());
    return drive;
}

/// Checks the files of an open browser: Documents with the report, and README.TXT (and the label).
void expect_test_files(ImageBrowser& b, const TestFiles& files, const std::string& label, const std::string& name) {
    EXPECT_EQ(b.info().label, label) << name;
    auto root = b.list("/");
    ASSERT_TRUE(root.ok()) << name << ": " << root.error().message;
    ASSERT_EQ(root.value().size(), 2U) << name;
    EXPECT_EQ(root.value()[0].name, "Documents") << name;
    EXPECT_TRUE(root.value()[0].folder) << name;
    EXPECT_EQ(root.value()[1].name, "README.TXT") << name;
    EXPECT_EQ(root.value()[1].size, files.readme.size()) << name;
    std::vector<u8> report(files.report.size());
    auto n = b.read("/Documents/Quarterly report 2026.pdf", 0, report);
    ASSERT_TRUE(n.ok()) << name << ": " << n.error().message;
    EXPECT_EQ(n.value(), files.report.size()) << name;
    EXPECT_EQ(report, files.report) << name;
}

/// Opens the NTFS and the exFAT partition of a VHD and an E01 of a hard disk, and extracts their files.
TEST(ImageBrowser, OpensTheNtfsAndExfatPartitionsOfAHardDisk) {
    TestDir dir;
    const TestFiles files;
    auto drive = make_ntfs_exfat_disk(files);
    fs::MemorySource disk(drive.bytes(), 512);
    fs::VirtualDiskOptions vhd;
    vhd.format = fs::VirtualDiskFormat::vhd;
    ASSERT_TRUE(fs::write_virtual_disk(dir.path() / "disk.vhd", disk, vhd).ok());
    ASSERT_TRUE(fs::write_ewf(dir.path() / "disk.E01", disk).ok());

    for (const char* name : {"disk.vhd", "disk.E01"}) {
        auto first = open_image_browser(dir.path() / name);
        ASSERT_TRUE(first.ok()) << name << ": " << first.error().message;
        const auto& info = first.value()->info();
        EXPECT_EQ(info.partition, 1) << name;
        EXPECT_EQ(info.file_system, BrowseFileSystem::ntfs) << name;
        ASSERT_EQ(info.partitions.size(), 2U) << name;
        EXPECT_EQ(info.partitions[0].file_system, "NTFS") << name;
        EXPECT_TRUE(info.partitions[0].readable) << name;
        EXPECT_EQ(info.partitions[1].file_system, "exFAT") << name;
        EXPECT_TRUE(info.partitions[1].readable) << name;
        expect_test_files(*first.value(), files, "NTFS TEST", name);

        BrowseOptions options;
        options.partition = 2;
        auto second = open_image_browser(dir.path() / name, options);
        ASSERT_TRUE(second.ok()) << name << ": " << second.error().message;
        EXPECT_EQ(second.value()->info().partition, 2) << name;
        EXPECT_EQ(second.value()->info().file_system, BrowseFileSystem::exfat) << name;
        EXPECT_STREQ(to_string(second.value()->info().file_system), "exFAT");
        expect_test_files(*second.value(), files, "EXFAT TEST", name);

        const auto out = dir.path() / (std::string(name) + "-out");
        auto extracted = first.value()->extract("/", out);
        ASSERT_TRUE(extracted.ok()) << extracted.error().message;
        EXPECT_EQ(extracted.value().files, 3U) << name;
        EXPECT_EQ(read_file(out / "Documents" / "Photos" / "beach.jpg"), files.photo) << name;
    }
}

/// Opens an NTFS volume and an exFAT volume without a partition table, and names a damaged NTFS partition.
TEST(ImageBrowser, OpensNtfsAndExfatVolumesWithoutPartitions) {
    TestDir dir;
    const TestFiles files;
    fs::MemoryDrive ntfs(u64{kNtfsSectors} * 512);
    write_ntfs_files(ntfs, 0, ntfs.size(), files, 0);
    const auto exfat = make_exfat(files);
    fs::MemorySource ntfs_source(ntfs.bytes(), 512);
    fs::MemorySource exfat_source(exfat, 512);
    fs::VirtualDiskOptions vhd;
    vhd.format = fs::VirtualDiskFormat::vhd;
    ASSERT_TRUE(fs::write_virtual_disk(dir.path() / "ntfs.vhd", ntfs_source, vhd).ok());
    ASSERT_TRUE(fs::write_virtual_disk(dir.path() / "exfat.vhd", exfat_source, vhd).ok());

    auto a = open_image_browser(dir.path() / "ntfs.vhd");
    ASSERT_TRUE(a.ok()) << a.error().message;
    EXPECT_TRUE(a.value()->info().partitions.empty());
    EXPECT_EQ(a.value()->info().file_system, BrowseFileSystem::ntfs);
    expect_test_files(*a.value(), files, "NTFS TEST", "ntfs.vhd");
    auto b = open_image_browser(dir.path() / "exfat.vhd");
    ASSERT_TRUE(b.ok()) << b.error().message;
    EXPECT_TRUE(b.value()->info().partitions.empty());
    EXPECT_EQ(b.value()->info().file_system, BrowseFileSystem::exfat);
    expect_test_files(*b.value(), files, "EXFAT TEST", "exfat.vhd");

    // A disk whose NTFS boot sector has no cluster size: the list names NTFS, and the exFAT partition opens first.
    auto disk = make_ntfs_exfat_disk(files);
    disk.bytes()[usize{kNtfsStart} * 512 + 13] = 0;
    fs::MemorySource damaged(disk.bytes(), 512);
    ASSERT_TRUE(fs::write_virtual_disk(dir.path() / "damaged.vhd", damaged, vhd).ok());
    auto c = open_image_browser(dir.path() / "damaged.vhd");
    ASSERT_TRUE(c.ok()) << c.error().message;
    EXPECT_EQ(c.value()->info().partition, 2);
    EXPECT_EQ(c.value()->info().partitions[0].file_system, "NTFS");
    EXPECT_FALSE(c.value()->info().partitions[0].readable);
    BrowseOptions options;
    options.partition = 1;
    auto d = open_image_browser(dir.path() / "damaged.vhd", options);
    ASSERT_FALSE(d.ok());
    EXPECT_EQ(d.error().code, ErrorCode::unsupported);
    EXPECT_NE(d.error().message.find("NTFS"), std::string::npos) << d.error().message;
}

/// Appends a little-endian value of n bytes.
void push_le(std::vector<u8>& out, u64 value, usize n) {
    for (usize i = 0; i < n; ++i) {
        out.push_back(static_cast<u8>(value >> (8 * i)));
    }
}

/// One file of a test archive.
struct ArchiveFile {
    std::string path;      ///< The path in the archive.
    std::vector<u8> data;  ///< The contents.
};

/// Writes a ZIP file whose files are stored (not compressed).
void write_stored_zip(const std::filesystem::path& file, const std::vector<ArchiveFile>& files) {
    std::vector<u8> out;
    std::vector<u8> central;
    for (const auto& f : files) {
        const u32 crc = fs::crc32_of(f.data);
        const auto offset = out.size();
        push_le(out, 0x04034B50, 4);
        push_le(out, 20, 2);
        push_le(out, 0, 2);       // flags
        push_le(out, 0, 2);       // stored
        push_le(out, 0, 2);       // time
        push_le(out, 0x5D8E, 2);  // date: 2026-12-14
        push_le(out, crc, 4);
        push_le(out, f.data.size(), 4);
        push_le(out, f.data.size(), 4);
        push_le(out, f.path.size(), 2);
        push_le(out, 0, 2);
        out.insert(out.end(), f.path.begin(), f.path.end());
        out.insert(out.end(), f.data.begin(), f.data.end());
        push_le(central, 0x02014B50, 4);
        push_le(central, 20, 2);
        push_le(central, 20, 2);
        push_le(central, 0, 2);
        push_le(central, 0, 2);
        push_le(central, 0, 2);
        push_le(central, 0x5D8E, 2);
        push_le(central, crc, 4);
        push_le(central, f.data.size(), 4);
        push_le(central, f.data.size(), 4);
        push_le(central, f.path.size(), 2);
        push_le(central, 0, 2);
        push_le(central, 0, 2);
        push_le(central, 0, 2);
        push_le(central, 0, 2);
        push_le(central, 0, 4);
        push_le(central, offset, 4);
        central.insert(central.end(), f.path.begin(), f.path.end());
    }
    const auto central_at = out.size();
    out.insert(out.end(), central.begin(), central.end());
    push_le(out, 0x06054B50, 4);
    push_le(out, 0, 4);
    push_le(out, files.size(), 2);
    push_le(out, files.size(), 2);
    push_le(out, central.size(), 4);
    push_le(out, central_at, 4);
    push_le(out, 0, 2);
    std::ofstream(file, std::ios::binary)
        .write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()));
}

/// Writes a MacBinary II file with a data fork and a resource fork.
void write_macbinary(const std::filesystem::path& file, const std::string& name, const std::vector<u8>& data,
                     const std::vector<u8>& resource) {
    std::vector<u8> h(128, 0);
    h[1] = static_cast<u8>(name.size());
    std::copy(name.begin(), name.end(), h.begin() + 2);
    std::copy_n("APPLMACS", 8, h.begin() + 65);
    /// Writes a big-endian 32-bit value.
    const auto put32 = [&h](usize at, u64 v) {
        for (usize i = 0; i < 4; ++i) {
            h[at + i] = static_cast<u8>(v >> (24 - 8 * i));
        }
    };
    put32(83, data.size());
    put32(87, resource.size());
    h[122] = 129;
    h[123] = 129;
    u16 crc = 0;
    for (usize i = 0; i < 124; ++i) {
        crc = static_cast<u16>(crc ^ (u16{h[i]} << 8));
        for (int k = 0; k < 8; ++k) {
            crc = static_cast<u16>((crc & 0x8000) != 0 ? (crc << 1) ^ 0x1021 : crc << 1);
        }
    }
    h[124] = static_cast<u8>(crc >> 8);
    h[125] = static_cast<u8>(crc);
    std::vector<u8> out = h;
    out.insert(out.end(), data.begin(), data.end());
    out.resize((out.size() + 127) / 128 * 128);
    out.insert(out.end(), resource.begin(), resource.end());
    out.resize((out.size() + 127) / 128 * 128);
    std::ofstream(file, std::ios::binary)
        .write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()));
}

/// Opens a ZIP file of documents (which core can also read as a compressed image) as an archive: the folders, the
/// files and an extract.
TEST(ImageBrowser, OpensTheFilesOfAnArchive) {
    TestDir dir;
    TestFiles files;
    const auto zip = dir.path() / "docs.zip";
    write_stored_zip(zip, {{"Documents/Quarterly report 2026.pdf", files.report},
                           {"Documents/Photos/beach.jpg", files.photo},
                           {"README.TXT", files.readme}});
    auto browser = open_image_browser(zip);
    if (const auto archive = fs::open_archive(zip); !archive.ok()) {
        // A build without libarchive reads no ZIP files, so the browser refuses the file too.
        EXPECT_EQ(archive.error().code, ErrorCode::unsupported);
        EXPECT_FALSE(browser.ok());
        return;
    }
    ASSERT_TRUE(browser.ok()) << browser.error().message;
    auto& b = *browser.value();
    EXPECT_EQ(b.info().file_system, BrowseFileSystem::archive);
    EXPECT_EQ(b.info().archive_format, "ZIP");
    EXPECT_EQ(b.info().label, "docs.zip");
    EXPECT_FALSE(b.info().needs_password);
    auto root = b.list("/");
    ASSERT_TRUE(root.ok()) << root.error().message;
    ASSERT_EQ(root.value().size(), 2U);
    EXPECT_EQ(root.value()[0].name, "Documents");
    EXPECT_TRUE(root.value()[0].folder);
    EXPECT_EQ(root.value()[1].name, "README.TXT");
    auto docs = b.list("/Documents");
    ASSERT_TRUE(docs.ok());
    ASSERT_EQ(docs.value().size(), 2U);
    EXPECT_EQ(docs.value()[0].name, "Photos");
    EXPECT_EQ(docs.value()[1].size, files.report.size());
    std::vector<u8> head(100);
    auto n = b.read("/Documents/Quarterly report 2026.pdf", 1000, head);
    ASSERT_TRUE(n.ok());
    EXPECT_TRUE(std::equal(head.begin(), head.end(), files.report.begin() + 1000));
    auto all = b.extract("/", dir.path() / "all");
    ASSERT_TRUE(all.ok()) << all.error().message;
    EXPECT_EQ(all.value().files, 3U);
    EXPECT_TRUE(all.value().failed.empty());
    EXPECT_EQ(read_file(dir.path() / "all" / "Documents" / "Photos" / "beach.jpg"), files.photo);
    EXPECT_EQ(read_file(dir.path() / "all" / "README.TXT"), files.readme);
}

/// Opens a StuffIt archive with a folder and a file of method 13, and extracts it with the resource fork.
TEST(ImageBrowser, OpensAStuffItArchive) {
    TestDir dir;
    std::vector<fs::test::SitItem> items(3);
    items[0].name = "Game";
    items[0].kind = 1;
    items[1].name = "Sim Game";
    items[1].type = "APPL";
    items[1].creator = "MACS";
    items[1].data.method = 13;
    items[1].data.plain = pattern(20000, 6);
    items[1].data.packed = fs::test::sit_method13(items[1].data.plain);
    items[1].resource.plain = pattern(500, 7);
    items[2].kind = 2;
    const auto sit = fs::test::make_classic_sit(items);
    std::ofstream(dir.path() / "game.sit", std::ios::binary)
        .write(reinterpret_cast<const char*>(sit.data()), static_cast<std::streamsize>(sit.size()));
    auto browser = open_image_browser(dir.path() / "game.sit");
    ASSERT_TRUE(browser.ok()) << browser.error().message;
    auto& b = *browser.value();
    EXPECT_EQ(b.info().file_system, BrowseFileSystem::archive);
    EXPECT_EQ(b.info().archive_format, "StuffIt");
    auto game = b.list("/Game");
    ASSERT_TRUE(game.ok()) << game.error().message;
    ASSERT_EQ(game.value().size(), 2U);
    EXPECT_EQ(game.value()[1].name, "Sim Game");
    EXPECT_EQ(game.value()[1].size, items[1].data.plain.size());
    auto all = b.extract("/", dir.path() / "out");
    ASSERT_TRUE(all.ok()) << all.error().message;
    EXPECT_TRUE(all.value().failed.empty());
    EXPECT_EQ(read_file(dir.path() / "out" / "Game" / "Sim Game"), items[1].data.plain);
    const auto twin = read_file(dir.path() / "out" / "Game" / "._Sim Game");
    ASSERT_EQ(twin.size(), 82U + items[1].resource.plain.size());
    EXPECT_TRUE(std::equal(items[1].resource.plain.begin(), items[1].resource.plain.end(), twin.begin() + 82));
}

/// Opens a SquashFS image with a folder, a file and a symbolic link, and extracts the file.
TEST(ImageBrowser, OpensASquashFsImage) {
    TestDir dir;
    std::vector<fs::test::SquashItem> items;
    items.push_back({"etc", 1, {}});
    items.push_back({"etc/config.txt", 0, pattern(300000, 8)});
    items.push_back({"link", 2, {'e', 't', 'c'}});
    write_file(dir.path() / "root.sqfs", fs::test::make_squashfs(items));
    auto browser = open_image_browser(dir.path() / "root.sqfs");
    ASSERT_TRUE(browser.ok()) << browser.error().message;
    auto& b = *browser.value();
    EXPECT_EQ(b.info().file_system, BrowseFileSystem::archive);
    EXPECT_EQ(b.info().archive_format, "SquashFS \xC2\xB7 LZ4");
    auto etc = b.list("/etc");
    ASSERT_TRUE(etc.ok()) << etc.error().message;
    ASSERT_EQ(etc.value().size(), 1U);
    EXPECT_EQ(etc.value()[0].size, items[1].data.size());
    auto all = b.extract("/etc", dir.path() / "out");
    ASSERT_TRUE(all.ok()) << all.error().message;
    EXPECT_TRUE(all.value().failed.empty());
    EXPECT_EQ(read_file(dir.path() / "out" / "etc" / "config.txt"), items[1].data);
}

/// Opens a CHM help file with LZX-compressed pages, and extracts a page.
TEST(ImageBrowser, OpensAChmHelpFile) {
    TestDir dir;
    std::vector<fs::test::ChmItem> items;
    items.push_back({"index.html", pattern(5000, 9)});
    items.push_back({"pages", {}, true, true});
    items.push_back({"pages/topic.html", pattern(100000, 10)});
    write_file(dir.path() / "help.chm", fs::test::make_chm(items));
    auto browser = open_image_browser(dir.path() / "help.chm");
    ASSERT_TRUE(browser.ok()) << browser.error().message;
    auto& b = *browser.value();
    EXPECT_EQ(b.info().archive_format, "CHM \xC2\xB7 LZX");
    auto pages = b.list("/pages");
    ASSERT_TRUE(pages.ok()) << pages.error().message;
    ASSERT_EQ(pages.value().size(), 1U);
    EXPECT_EQ(pages.value()[0].name, "topic.html");
    auto all = b.extract("/", dir.path() / "out");
    ASSERT_TRUE(all.ok()) << all.error().message;
    EXPECT_TRUE(all.value().failed.empty());
    EXPECT_EQ(read_file(dir.path() / "out" / "pages" / "topic.html"), items[2].data);
}

/// Opens an ARJ archive with files of methods 1 and 4, and extracts them.
TEST(ImageBrowser, OpensAnArjArchive) {
    TestDir dir;
    std::vector<fs::test::ArjItem> items;
    items.push_back({"GAME.EXE", pattern(60000, 11), 1});
    items.push_back({"DATA\\LEVEL1.DAT", pattern(20000, 12), 4, 0, 0});
    write_file(dir.path() / "game.arj", fs::test::make_arj(items));
    auto browser = open_image_browser(dir.path() / "game.arj");
    ASSERT_TRUE(browser.ok()) << browser.error().message;
    auto& b = *browser.value();
    EXPECT_EQ(b.info().archive_format, "ARJ");
    auto all = b.extract("/", dir.path() / "out");
    ASSERT_TRUE(all.ok()) << all.error().message;
    EXPECT_TRUE(all.value().failed.empty());
    EXPECT_EQ(read_file(dir.path() / "out" / "GAME.EXE"), items[0].data);
    EXPECT_EQ(read_file(dir.path() / "out" / "DATA" / "LEVEL1.DAT"), items[1].data);
}

/// Opens a MacBinary file: the data fork, and the resource fork as a hidden AppleDouble file "._name".
TEST(ImageBrowser, OpensAMacintoshFileWithItsResourceFork) {
    TestDir dir;
    const auto data = pattern(3000, 4);
    const auto resource = pattern(700, 5);
    write_macbinary(dir.path() / "app.bin", "Sim Game", data, resource);
    auto browser = open_image_browser(dir.path() / "app.bin");
    ASSERT_TRUE(browser.ok()) << browser.error().message;
    auto& b = *browser.value();
    EXPECT_EQ(b.info().file_system, BrowseFileSystem::archive);
    EXPECT_EQ(b.info().archive_format, "MacBinary");
    auto root = b.list("/");
    ASSERT_TRUE(root.ok());
    ASSERT_EQ(root.value().size(), 2U);
    EXPECT_EQ(root.value()[0].name, "._Sim Game");
    EXPECT_TRUE(root.value()[0].hidden);
    EXPECT_EQ(root.value()[0].size, 82U + resource.size());
    EXPECT_EQ(root.value()[1].name, "Sim Game");
    EXPECT_EQ(root.value()[1].size, data.size());
    auto all = b.extract("/", dir.path() / "out");
    ASSERT_TRUE(all.ok()) << all.error().message;
    EXPECT_EQ(read_file(dir.path() / "out" / "Sim Game"), data);
    const auto twin = read_file(dir.path() / "out" / "._Sim Game");
    ASSERT_EQ(twin.size(), 82U + resource.size());
    // The AppleDouble magic, the Finder type and creator, then the resource fork.
    EXPECT_EQ(twin[0], 0x00);
    EXPECT_EQ(twin[1], 0x05);
    EXPECT_EQ(twin[2], 0x16);
    EXPECT_EQ(twin[3], 0x07);
    EXPECT_EQ(std::string(twin.begin() + 50, twin.begin() + 58), "APPLMACS");
    EXPECT_TRUE(std::equal(resource.begin(), resource.end(), twin.begin() + 82));
    // The AppleDouble file opens again as an archive with the same resource fork.
    auto again = open_image_browser(dir.path() / "out" / "._Sim Game");
    ASSERT_TRUE(again.ok()) << again.error().message;
    EXPECT_EQ(again.value()->info().archive_format, "AppleDouble");
}

/// Makes a double density Ensoniq disk (1600 blocks of 512 bytes) with the label "SAMPLES", an instrument "PIANO" (its
/// first block at block 20 and the other blocks from block 400) and a folder "SONGS" with a song "TUNE" of one block.
/// part is the multi-file index of the instrument (0 for an instrument on one disk).
std::vector<u8> make_ensoniq_disk(const std::vector<u8>& piano, const std::vector<u8>& tune, u8 part = 0) {
    constexpr usize kB = 512;
    std::vector<u8> img(1600 * kB, 0);
    /// Writes a big-endian value of n bytes.
    const auto put = [&img](usize at, u32 v, usize n) {
        for (usize i = 0; i < n; ++i) {
            img[at + i] = static_cast<u8>(v >> (8 * (n - 1 - i)));
        }
    };
    /// Sets the FAT entry of a block.
    const auto fat = [&put](u32 block, u32 next) { put((5 + block / 170) * kB + (block % 170) * 3, next, 3); };
    /// Writes a directory entry: the type, the name, the blocks, the contiguous blocks and the first block.
    const auto entry = [&img, &put](usize at, u8 type, const char* name, u32 blocks, u32 contiguous, u32 first) {
        img[at + 1] = type;
        std::fill_n(img.begin() + static_cast<std::ptrdiff_t>(at + 2), 12, u8{' '});
        std::copy_n(name, std::strlen(name), img.begin() + static_cast<std::ptrdiff_t>(at + 2));
        put(at + 14, blocks, 2);
        put(at + 16, contiguous, 2);
        put(at + 18, first, 4);
    };
    put(kB + 10, 512, 4);
    put(kB + 14, 1600, 4);
    img[kB + 30] = 0xFF;
    std::copy_n("SAMPLESID", 9, img.begin() + kB + 31);
    std::copy_n("OS", 2, img.begin() + 2 * kB + 28);
    const auto blocks = static_cast<u32>(piano.size() / kB);
    entry(3 * kB, 3, "PIANO", blocks, 1, 20);
    img[3 * kB + 22] = part;
    std::copy_n(piano.begin(), kB, img.begin() + 20 * kB);
    std::copy(piano.begin() + kB, piano.end(), img.begin() + 400 * kB);
    fat(20, blocks > 1 ? 400 : 1);
    for (u32 k = 1; k < blocks; ++k) {
        fat(400 + k - 1, k + 1 < blocks ? 400 + k : 1);
    }
    entry(3 * kB + 26, 2, "SONGS", 2, 2, 50);
    fat(50, 51);
    fat(51, 1);
    entry(50 * kB, 8, "PARENT", 2, 2, 3);
    entry(50 * kB + 26, 6, "TUNE", 1, 1, 60);
    std::copy_n(tune.begin(), kB, img.begin() + 60 * kB);
    fat(60, 1);
    return img;
}

/// Opens an Ensoniq floppy image, lists it and extracts its files.
TEST(ImageBrowser, OpensAnEnsoniqFloppy) {
    TestDir dir;
    const auto piano = pattern(1024, 3);
    const auto tune = pattern(512, 5);
    write_file(dir.path() / "eps.img", make_ensoniq_disk(piano, tune));
    auto browser = open_image_browser(dir.path() / "eps.img");
    ASSERT_TRUE(browser.ok()) << browser.error().message;
    auto& b = *browser.value();
    EXPECT_EQ(b.info().file_system, BrowseFileSystem::ensoniq);
    EXPECT_STREQ(to_string(b.info().file_system), "Ensoniq");
    EXPECT_EQ(b.info().label, "SAMPLES");
    auto top = b.list("/");
    ASSERT_TRUE(top.ok()) << top.error().message;
    ASSERT_EQ(top.value().size(), 2U);
    EXPECT_EQ(top.value()[0].name, "SONGS");
    EXPECT_EQ(top.value()[1].name, "PIANO");
    auto all = b.extract("/", dir.path() / "out");
    ASSERT_TRUE(all.ok()) << all.error().message;
    EXPECT_EQ(all.value().files, 2U);
    EXPECT_EQ(read_file(dir.path() / "out" / "PIANO"), piano);
    EXPECT_EQ(read_file(dir.path() / "out" / "SONGS" / "TUNE"), tune);
}

/// Gives the image of a Fairlight CMI disk with a looped voice "ORCH5" and another file, and the bytes of the voice.
std::pair<std::vector<u8>, std::vector<u8>> cmi_test_disk() {
    formats::PcmAudio audio;
    audio.sample_rate = formats::kCmiSampleRate;
    audio.channels = 1;
    for (s32 i = 0; i < 4000; ++i) {
        audio.samples.push_back(formats::int_to_float(i % 200 - 100, 8));
    }
    formats::SampleInfo info;
    info.loop = true;
    info.loop_start = 256;
    info.loop_end = 1023;
    auto voice = formats::encode_cmi_voice(audio, info);
    EXPECT_TRUE(voice.ok());
    fs::QdosDiskOptions options;
    options.label = "ORCHESTR";
    auto image = fs::make_qdos_image(
        std::vector<fs::QdosNewFile>{{"ORCH5", "VC", 0, voice.value()}, {"ORCH5", "CO", 0, pattern(700, 3)}}, options);
    EXPECT_TRUE(image.ok());
    return {image.value(), voice.value()};
}

/// A Fairlight CMI disk lists its files, and each voice has a WAV file next to it. The raw image, an ImageDisk file and
/// an HFE file with FM tracks give the same files.
TEST(ImageBrowser, ShowsFairlightVoicesAsWavFiles) {
    TestDir dir;
    const auto [image, voice] = cmi_test_disk();
    write_file(dir.path() / "cmi.img", image);
    write_file(dir.path() / "cmi.imd", fs::test::build_imd({}, image));
    fs::test::HfeLayout hfe;
    hfe.cylinders = 77;
    hfe.sectors = 26;
    hfe.size_code = 0;
    hfe.fm = true;
    hfe.wide_cells = true;
    write_file(dir.path() / "cmi.hfe", fs::test::build_hfe(hfe, image));
    for (const std::string name : {"cmi.img", "cmi.imd", "cmi.hfe"}) {
        auto browser = open_image_browser(dir.path() / name);
        ASSERT_TRUE(browser.ok()) << name << ": " << browser.error().message;
        auto& b = *browser.value();
        EXPECT_EQ(b.info().file_system, BrowseFileSystem::qdos);
        EXPECT_STREQ(to_string(b.info().file_system), "Fairlight CMI");
        EXPECT_EQ(b.info().label, "ORCHESTR");
        auto top = b.list("/");
        ASSERT_TRUE(top.ok()) << top.error().message;
        ASSERT_EQ(top.value().size(), 3U);
        EXPECT_EQ(top.value()[0].name, "ORCH5.CO");
        EXPECT_EQ(top.value()[1].name, "ORCH5.VC");
        EXPECT_EQ(top.value()[2].name, "ORCH5.VC.wav");
        const auto out = dir.path() / ("out " + name);
        auto all = b.extract("/", out);
        ASSERT_TRUE(all.ok()) << all.error().message;
        EXPECT_EQ(read_file(out / "ORCH5.VC"), voice);
        EXPECT_EQ(read_file(out / "ORCH5.VC.wav").size(), top.value()[2].size);
        auto audio = formats::read_wav(out / "ORCH5.VC.wav");
        ASSERT_TRUE(audio.ok()) << audio.error().message;
        EXPECT_EQ(audio.value().sample_rate, 14080U);
        ASSERT_EQ(audio.value().frames(), 16384U);
        EXPECT_EQ(formats::float_to_int(audio.value().samples[10], 8), -90);
    }
}

/// A voice file alone opens as a folder with one WAV file, which has the root key and the loop of the voice.
TEST(ImageBrowser, OpensAFairlightVoiceFile) {
    TestDir dir;
    const auto voice = cmi_test_disk().second;
    write_file(dir.path() / "ORCH5.VC", voice);
    auto browser = open_image_browser(dir.path() / "ORCH5.VC");
    ASSERT_TRUE(browser.ok()) << browser.error().message;
    auto& b = *browser.value();
    EXPECT_EQ(b.info().file_system, BrowseFileSystem::cmi_voice);
    auto top = b.list("/");
    ASSERT_TRUE(top.ok());
    ASSERT_EQ(top.value().size(), 1U);
    EXPECT_EQ(top.value()[0].name, "001 ORCH5.wav");
    ASSERT_TRUE(b.extract("/", dir.path() / "out").ok());
    const auto wav = read_file(dir.path() / "out" / "001 ORCH5.wav");
    const usize chunk = 44 + 16384 * 2;
    ASSERT_EQ(wav.size(), chunk + 8 + 36 + 24);
    EXPECT_EQ(std::string(wav.begin() + chunk, wav.begin() + chunk + 4), "smpl");
    EXPECT_EQ(wav[chunk + 8 + 12], 45);
    EXPECT_EQ(endian::le32(&wav[chunk + 8 + 36 + 8]), 256U);
    EXPECT_EQ(endian::le32(&wav[chunk + 8 + 36 + 12]), 1023U);
}

/// A sample without a loop keeps its root key in a "smpl" chunk without loops. Middle C needs no chunk.
TEST(SampleBankVolume, WritesTheRootKey) {
    formats::PcmAudio audio;
    audio.channels = 1;
    audio.samples.assign(10, 0.0F);
    formats::SampleInfo info;
    info.sample_rate = 44100;
    auto plain = sample_wav_bytes(audio, info);
    ASSERT_TRUE(plain.ok());
    EXPECT_EQ(plain.value().size(), 44U + 20U);
    info.root_key = 36;
    auto keyed = sample_wav_bytes(audio, info);
    ASSERT_TRUE(keyed.ok());
    ASSERT_EQ(keyed.value().size(), 44U + 20U + 44U);
    EXPECT_EQ(endian::le32(&keyed.value()[4]), keyed.value().size() - 8);
    EXPECT_EQ(keyed.value()[64 + 8 + 12], 36);
    EXPECT_EQ(keyed.value()[64 + 8 + 28], 0);
}

/// The reader of the "smpl" chunk gives back the root key and the loop, and refuses a file that is cut.
TEST(SampleBankVolume, ReadsTheSamplerChunk) {
    formats::PcmAudio audio;
    audio.channels = 1;
    audio.samples.assign(1000, 0.0F);
    formats::SampleInfo info;
    info.sample_rate = 44100;
    info.root_key = 48;
    info.loop = true;
    info.loop_start = 100;
    info.loop_end = 899;
    const auto wav = sample_wav_bytes(audio, info).value();
    formats::SampleInfo back;
    ASSERT_TRUE(read_wav_sampler_chunk(wav, back));
    EXPECT_EQ(back.root_key, 48);
    EXPECT_TRUE(back.loop);
    EXPECT_EQ(back.loop_start, 100U);
    EXPECT_EQ(back.loop_end, 899U);
    info.loop = false;
    formats::SampleInfo key_only;
    ASSERT_TRUE(read_wav_sampler_chunk(sample_wav_bytes(audio, info).value(), key_only));
    EXPECT_EQ(key_only.root_key, 48);
    EXPECT_FALSE(key_only.loop);
    info.root_key = 60;
    EXPECT_FALSE(read_wav_sampler_chunk(sample_wav_bytes(audio, info).value(), back));
    for (usize size = 0; size < wav.size(); size += 7) {
        EXPECT_FALSE(read_wav_sampler_chunk(std::span(wav).first(size), back));
    }
}

/// Gives a test instrument "PIANO" with one looped wavesample "C4" of 200 samples at 31250 Hz.
std::vector<u8> test_instrument() {
    std::vector<s16> samples(200);
    for (usize i = 0; i < samples.size(); ++i) {
        samples[i] = static_cast<s16>(i * 100);
    }
    return formats::make_ensoniq_instrument("PIANO", {{"C4", samples, 0, 199, 50, 150, 0x1400, 3}});
}

/// An instrument on an Ensoniq floppy also shows as a folder of WAV files, which extract with the rate and the loop.
TEST(ImageBrowser, ShowsEnsoniqInstrumentsAsWavFolders) {
    TestDir dir;
    const auto piano = test_instrument();
    write_file(dir.path() / "eps.img", make_ensoniq_disk(piano, pattern(512, 5)));
    auto browser = open_image_browser(dir.path() / "eps.img");
    ASSERT_TRUE(browser.ok()) << browser.error().message;
    auto& b = *browser.value();
    auto top = b.list("/");
    ASSERT_TRUE(top.ok()) << top.error().message;
    ASSERT_EQ(top.value().size(), 3U);
    // The browser puts the folders first: the WAV folder, then "SONGS", then the instrument file.
    EXPECT_EQ(top.value()[0].name, "PIANO (WAV)");
    EXPECT_TRUE(top.value()[0].folder);
    EXPECT_EQ(top.value()[2].name, "PIANO");
    auto wavs = b.list("/PIANO (WAV)");
    ASSERT_TRUE(wavs.ok()) << wavs.error().message;
    ASSERT_EQ(wavs.value().size(), 1U);
    EXPECT_EQ(wavs.value()[0].name, "001 C4.wav");
    const auto out = dir.path() / "out";
    auto all = b.extract("/", out);
    ASSERT_TRUE(all.ok()) << all.error().message;
    EXPECT_EQ(read_file(out / "PIANO"), piano);
    const auto wav = out / "PIANO (WAV)" / "001 C4.wav";
    EXPECT_EQ(read_file(wav).size(), wavs.value()[0].size);
    auto audio = formats::read_wav(wav);
    ASSERT_TRUE(audio.ok()) << audio.error().message;
    EXPECT_EQ(audio.value().sample_rate, 31250U);
    ASSERT_EQ(audio.value().frames(), 200U);
    EXPECT_EQ(formats::float_to_int(audio.value().samples[10], 16), 1000);
}

/// An Akai floppy image lists its files, and each sample file has a WAV file next to it.
TEST(ImageBrowser, ShowsAkaiSamplesAsWavFiles) {
    TestDir dir;
    std::vector<s32> values(100);
    for (usize i = 0; i < values.size(); ++i) {
        values[i] = static_cast<s32>(i * 20) - 1000;
    }
    const auto kick = formats::test::make_s900_sample("KICK 1", values, 40000, 'O', 100, 0);
    const auto program = pattern(300, 7);
    write_file(dir.path() / "s900.img",
               fs::test::make_akai_disk(false, {{"KICK 1", 'S', kick}, {"DRUMS", 'P', program}}));
    auto browser = open_image_browser(dir.path() / "s900.img");
    ASSERT_TRUE(browser.ok()) << browser.error().message;
    auto& b = *browser.value();
    EXPECT_EQ(b.info().file_system, BrowseFileSystem::akai);
    auto top = b.list("/");
    ASSERT_TRUE(top.ok()) << top.error().message;
    ASSERT_EQ(top.value().size(), 3U);
    // The browser sorts the files by name.
    EXPECT_EQ(top.value()[0].name, "DRUMS");
    EXPECT_EQ(top.value()[1].name, "KICK 1");
    EXPECT_EQ(top.value()[2].name, "KICK 1.wav");
    EXPECT_FALSE(top.value()[2].folder);
    const auto out = dir.path() / "out";
    auto all = b.extract("/", out);
    ASSERT_TRUE(all.ok()) << all.error().message;
    EXPECT_EQ(read_file(out / "KICK 1"), kick);
    EXPECT_EQ(read_file(out / "DRUMS"), program);
    auto audio = formats::read_wav(out / "KICK 1.wav");
    ASSERT_TRUE(audio.ok()) << audio.error().message;
    EXPECT_EQ(audio.value().sample_rate, 40000U);
    ASSERT_EQ(audio.value().frames(), 100U);
    EXPECT_EQ(formats::float_to_int(audio.value().samples[10], 12), -800);
}

/// An S3000 floppy image shows its samples (type F3h, a header of 192 bytes) as WAV files too.
TEST(ImageBrowser, ShowsAkaiS3000SamplesAsWavFiles) {
    TestDir dir;
    std::vector<s16> values(64);
    for (usize i = 0; i < values.size(); ++i) {
        values[i] = static_cast<s16>(static_cast<s32>(i * 900) - 28000);
    }
    const auto bass = formats::test::make_s1000_sample("BASS G1", values, 29400, 31, 0, 0, true);
    write_file(dir.path() / "s3000.img", fs::test::make_akai_disk(fs::test::AkaiTestLayout::s3000,
                                                                  {{"BASS G1", static_cast<char>(0xF3), bass}}, true));
    auto browser = open_image_browser(dir.path() / "s3000.img");
    ASSERT_TRUE(browser.ok()) << browser.error().message;
    auto& b = *browser.value();
    EXPECT_EQ(b.info().file_system, BrowseFileSystem::akai);
    auto top = b.list("/");
    ASSERT_TRUE(top.ok()) << top.error().message;
    ASSERT_EQ(top.value().size(), 2U);
    EXPECT_EQ(top.value()[1].name, "BASS G1.wav");
    const auto out = dir.path() / "out";
    ASSERT_TRUE(b.extract("/", out).ok());
    auto audio = formats::read_wav(out / "BASS G1.wav");
    ASSERT_TRUE(audio.ok()) << audio.error().message;
    EXPECT_EQ(audio.value().sample_rate, 29400U);
    ASSERT_EQ(audio.value().frames(), values.size());
    EXPECT_EQ(formats::float_to_int(audio.value().samples[5], 16), values[5]);
}

/// Gives a test instrument "PIANO" of 15 blocks with two wavesamples "C4" and "C5" of 1500 samples. The first 10 blocks
/// hold all of "C4" and a part of "C5".
std::vector<u8> split_test_instrument() {
    std::vector<s16> samples(1500);
    for (usize i = 0; i < samples.size(); ++i) {
        samples[i] = static_cast<s16>(i * 10);
    }
    return formats::make_ensoniq_instrument(
        "PIANO", {{"C4", samples, 0, 1499, 0, 0, 0x1400, 0}, {"C5", samples, 0, 1499, 0, 0, 0x1400, 0}});
}

/// An instrument that spans two disks gets its second part from the disk image next to the image of the first part.
/// Without that image, the first part gives the wavesamples that it holds. The second part alone gives no WAV folder.
TEST(ImageBrowser, JoinsAnEnsoniqInstrumentOnTwoDisks) {
    const auto piano = split_test_instrument();
    ASSERT_EQ(piano.size(), 15U * 512U);
    const std::vector<u8> first(piano.begin(), piano.begin() + 10 * 512);
    const std::vector<u8> second(piano.begin() + 10 * 512, piano.end());
    TestDir dir;
    write_file(dir.path() / "disk1.img", make_ensoniq_disk(first, pattern(512, 5), 1));
    write_file(dir.path() / "disk2.img", make_ensoniq_disk(second, pattern(512, 5), 2));
    write_file(dir.path() / "notes.img", pattern(4096, 7));
    auto browser = open_image_browser(dir.path() / "disk1.img");
    ASSERT_TRUE(browser.ok()) << browser.error().message;
    auto wavs = browser.value()->list("/PIANO (WAV)");
    ASSERT_TRUE(wavs.ok()) << wavs.error().message;
    ASSERT_EQ(wavs.value().size(), 2U);
    EXPECT_EQ(wavs.value()[0].name, "001 C4.wav");
    EXPECT_EQ(wavs.value()[1].name, "002 C5.wav");
    const auto out = dir.path() / "out";
    auto all = browser.value()->extract("/PIANO (WAV)", out);
    ASSERT_TRUE(all.ok()) << all.error().message;
    auto audio = formats::read_wav(out / "PIANO (WAV)" / "002 C5.wav");
    ASSERT_TRUE(audio.ok()) << audio.error().message;
    ASSERT_EQ(audio.value().frames(), 1500U);
    EXPECT_EQ(formats::float_to_int(audio.value().samples[1499], 16), 14990);

    // The second part alone is not an instrument.
    auto part2 = open_image_browser(dir.path() / "disk2.img");
    ASSERT_TRUE(part2.ok()) << part2.error().message;
    auto top = part2.value()->list("/");
    ASSERT_TRUE(top.ok()) << top.error().message;
    for (const auto& e : top.value()) {
        EXPECT_NE(e.name, "PIANO (WAV)");
    }

    // The first part alone (in a folder of its own) gives the wavesample that it holds.
    const auto alone = dir.path() / "alone";
    std::filesystem::create_directories(alone);
    write_file(alone / "disk1.img", make_ensoniq_disk(first, pattern(512, 5), 1));
    auto only = open_image_browser(alone / "disk1.img");
    ASSERT_TRUE(only.ok()) << only.error().message;
    auto some = only.value()->list("/PIANO (WAV)");
    ASSERT_TRUE(some.ok()) << some.error().message;
    ASSERT_EQ(some.value().size(), 1U);
    EXPECT_EQ(some.value()[0].name, "001 C4.wav");
}

/// An EFE file of an instrument opens as a folder of WAV files; a GKH image opens as an Ensoniq disk.
TEST(ImageBrowser, OpensEfeFilesAndGkhImages) {
    TestDir dir;
    write_file(dir.path() / "piano.efe", formats::make_efe(3, "PIANO", test_instrument()));
    auto efe = open_image_browser(dir.path() / "piano.efe");
    ASSERT_TRUE(efe.ok()) << efe.error().message;
    EXPECT_EQ(efe.value()->info().file_system, BrowseFileSystem::ensoniq);
    EXPECT_EQ(efe.value()->info().label, "PIANO");
    auto files = efe.value()->list("/");
    ASSERT_TRUE(files.ok()) << files.error().message;
    ASSERT_EQ(files.value().size(), 1U);
    EXPECT_EQ(files.value()[0].name, "001 C4.wav");

    write_file(dir.path() / "bank.efe", formats::make_efe(4, "BANK", pattern(512, 1)));
    auto bank = open_image_browser(dir.path() / "bank.efe");
    ASSERT_FALSE(bank.ok());
    EXPECT_EQ(bank.error().code, ErrorCode::unsupported);

    std::vector<u8> gkh(58, 0);
    std::copy_n("TDDFI", 5, gkh.begin());
    gkh[5] = 1;
    gkh[6] = 5;
    gkh[28] = 0x0B;
    gkh[34] = 58;
    const auto disk = make_ensoniq_disk(test_instrument(), pattern(512, 5));
    gkh.insert(gkh.end(), disk.begin(), disk.end());
    write_file(dir.path() / "eps.gkh", gkh);
    auto image = open_image_browser(dir.path() / "eps.gkh");
    ASSERT_TRUE(image.ok()) << image.error().message;
    EXPECT_EQ(image.value()->info().file_system, BrowseFileSystem::ensoniq);
    auto wavs = image.value()->list("/PIANO (WAV)");
    ASSERT_TRUE(wavs.ok()) << wavs.error().message;
    EXPECT_EQ(wavs.value().size(), 1U);
}

/// Opens an HFE file of an Ensoniq floppy (sectors from 0) through its decoded sectors.
TEST(ImageBrowser, OpensAnHfeFloppy) {
    TestDir dir;
    const auto piano = pattern(1024, 3);
    const auto tune = pattern(512, 5);
    fs::test::HfeLayout layout;
    layout.sectors = 10;
    layout.first_sector = 0;
    write_file(dir.path() / "eps.hfe", fs::test::build_hfe(layout, make_ensoniq_disk(piano, tune)));
    auto browser = open_image_browser(dir.path() / "eps.hfe");
    ASSERT_TRUE(browser.ok()) << browser.error().message;
    auto& b = *browser.value();
    EXPECT_EQ(b.info().file_system, BrowseFileSystem::ensoniq);
    EXPECT_EQ(b.info().label, "SAMPLES");
    auto all = b.extract("/", dir.path() / "out");
    ASSERT_TRUE(all.ok()) << all.error().message;
    EXPECT_EQ(read_file(dir.path() / "out" / "PIANO"), piano);
    EXPECT_EQ(read_file(dir.path() / "out" / "SONGS" / "TUNE"), tune);
}

/// Makes a 35-track D64 image with the disk name "SP12" and one PRG file "BANK" of two sectors (17/0, then 17/1).
std::vector<u8> make_d64(const std::vector<u8>& data) {
    std::vector<u8> img(174848, 0);
    /// Gives the offset of a track and sector.
    const auto at = [](u32 track, u32 sector) {
        u32 before = 0;
        for (u32 t = 1; t < track; ++t) {
            before += t <= 17 ? 21 : t <= 24 ? 19 : t <= 30 ? 18 : 17;
        }
        return usize{before + sector} * 256;
    };
    const usize bam = at(18, 0);
    img[bam] = 18;
    img[bam + 1] = 1;
    img[bam + 2] = 0x41;
    for (usize i = 0; i < 16; ++i) {
        img[bam + 0x90 + i] = 0xA0;
    }
    std::copy_n("SP12", 4, img.begin() + static_cast<std::ptrdiff_t>(bam + 0x90));
    img[bam + 0xA2] = '0';
    img[bam + 0xA3] = '1';
    img[bam + 0xA5] = '2';
    img[bam + 0xA6] = 'A';
    const usize dir = at(18, 1);
    img[dir + 1] = 0xFF;
    img[dir + 2] = 0x82;
    img[dir + 3] = 17;
    img[dir + 4] = 0;
    for (usize i = 0; i < 16; ++i) {
        img[dir + 5 + i] = 0xA0;
    }
    std::copy_n("BANK", 4, img.begin() + static_cast<std::ptrdiff_t>(dir + 5));
    img[dir + 30] = 2;
    const usize first = at(17, 0);
    const usize second = at(17, 1);
    img[first] = 17;
    img[first + 1] = 1;
    std::copy_n(data.begin(), 254, img.begin() + static_cast<std::ptrdiff_t>(first + 2));
    img[second] = 0;
    img[second + 1] = static_cast<u8>(1 + data.size() - 254);
    std::copy(data.begin() + 254, data.end(), img.begin() + static_cast<std::ptrdiff_t>(second + 2));
    return img;
}

/// Opens a Commodore 1541 disk image (D64) and extracts its file.
TEST(ImageBrowser, OpensAD64Disk) {
    TestDir dir;
    const auto bank = pattern(300, 9);
    write_file(dir.path() / "sp12.D64", make_d64(bank));
    auto browser = open_image_browser(dir.path() / "sp12.D64");
    ASSERT_TRUE(browser.ok()) << browser.error().message;
    auto& b = *browser.value();
    EXPECT_EQ(b.info().file_system, BrowseFileSystem::d64);
    EXPECT_STREQ(to_string(b.info().file_system), "Commodore 1541");
    EXPECT_EQ(b.info().label, "SP12");
    auto top = b.list("/");
    ASSERT_TRUE(top.ok()) << top.error().message;
    ASSERT_EQ(top.value().size(), 1U);
    EXPECT_EQ(top.value()[0].name, "BANK.prg");
    auto all = b.extract("/", dir.path() / "out");
    ASSERT_TRUE(all.ok()) << all.error().message;
    EXPECT_EQ(read_file(dir.path() / "out" / "BANK.prg"), bank);
}

/// Opens an E-mu E4 volume in an ISO file (as on an E-mu library CD-ROM) and extracts a bank from a folder.
TEST(ImageBrowser, OpensAnEmuE4Volume) {
    TestDir dir;
    const auto bank = pattern(5000, 3);
    auto img = fs::test::build_emu_e4({{"Strings", {{"Violins", "E4B0", bank, {}}}}});
    img.resize((img.size() + 2047) / 2048 * 2048, 0);
    write_file(dir.path() / "library.iso", img);
    auto browser = open_image_browser(dir.path() / "library.iso");
    ASSERT_TRUE(browser.ok()) << browser.error().message;
    auto& b = *browser.value();
    EXPECT_EQ(b.info().file_system, BrowseFileSystem::emu_e4);
    EXPECT_STREQ(to_string(b.info().file_system), "E-mu E4");
    auto top = b.list("/");
    ASSERT_TRUE(top.ok()) << top.error().message;
    ASSERT_EQ(top.value().size(), 1U);
    EXPECT_EQ(top.value()[0].name, "Strings");
    auto all = b.extract("/", dir.path() / "out");
    ASSERT_TRUE(all.ok()) << all.error().message;
    EXPECT_EQ(read_file(dir.path() / "out" / "Strings" / "Violins.E4B"), bank);
}

/// Opens a CP/M disk of the Amstrad CPC data format (a plain image file) with a file of user 0 and a file of user 4.
TEST(ImageBrowser, OpensACpmDisk) {
    TestDir dir;
    std::vector<u8> img(40 * 9 * 512, 0xE5);
    const auto text = pattern(256, 4);
    const auto game = pattern(128, 6);
    /// Writes a directory entry of one block.
    const auto entry = [&img](usize index, u8 user, const char* name, u8 records, u8 block) {
        u8* e = img.data() + index * 32;
        std::fill(e, e + 32, u8{0});
        e[0] = user;
        std::copy_n(name, 11, e + 1);
        e[15] = records;
        e[16] = block;
    };
    entry(0, 0, "HELLO   TXT", 2, 2);
    entry(1, 4, "GAME    BAS", 1, 3);
    std::copy(text.begin(), text.end(), img.begin() + 2 * 1024);
    std::copy(game.begin(), game.end(), img.begin() + 3 * 1024);
    write_file(dir.path() / "cpc.img", img);
    auto browser = open_image_browser(dir.path() / "cpc.img");
    ASSERT_TRUE(browser.ok()) << browser.error().message;
    auto& b = *browser.value();
    EXPECT_EQ(b.info().file_system, BrowseFileSystem::cpm);
    EXPECT_STREQ(to_string(b.info().file_system), "CP/M");
    auto top = b.list("/");
    ASSERT_TRUE(top.ok()) << top.error().message;
    ASSERT_EQ(top.value().size(), 2U);
    EXPECT_EQ(top.value()[0].name, "USER 4");
    EXPECT_EQ(top.value()[1].name, "HELLO.TXT");
    auto all = b.extract("/", dir.path() / "out");
    ASSERT_TRUE(all.ok()) << all.error().message;
    EXPECT_EQ(read_file(dir.path() / "out" / "HELLO.TXT"), text);
    EXPECT_EQ(read_file(dir.path() / "out" / "USER 4" / "GAME.BAS"), game);
}

/// Opens an Amiga disk as an ADF file, as an ADF-sized file with another name, and as an SCP flux image.
TEST(ImageBrowser, OpensAnAmigaDisk) {
    TestDir dir;
    const auto kick = pattern(9000, 3);
    const std::vector<fs::AmigaNewFile> files{{"Samples", true, {}, ""}, {"Samples/Kick.raw", false, kick, ""}};
    fs::AdfOptions o;
    o.label = "Drums";
    const auto adf = fs::make_adf_image(o, files).value();
    write_file(dir.path() / "drums.adf", adf);
    write_file(dir.path() / "drums.img", adf);
    std::vector<fs::FluxTrack> tracks;
    for (u32 t = 0; t < 160; ++t) {
        std::vector<std::vector<u8>> sectors;
        for (u32 s = 0; s < 11; ++s) {
            const auto at = adf.begin() + static_cast<std::ptrdiff_t>((usize{t} * 11 + s) * 512);
            sectors.emplace_back(at, at + 512);
        }
        fs::FluxTrack f;
        f.sample_freq = fs::kScpBaseClock;
        f.flux = fs::cells_to_flux(fs::encode_amiga_mfm_track(t, sectors).value(), 2.0, fs::kScpBaseClock);
        f.index = {0};
        tracks.push_back(std::move(f));
    }
    write_file(dir.path() / "drums.scp", fs::encode_scp(tracks, 2, 0x04).value());
    for (const char* name : {"drums.adf", "drums.img", "drums.scp"}) {
        auto browser = open_image_browser(dir.path() / name);
        ASSERT_TRUE(browser.ok()) << name << ": " << browser.error().message;
        auto& b = *browser.value();
        EXPECT_EQ(b.info().file_system, BrowseFileSystem::amiga) << name;
        EXPECT_STREQ(to_string(b.info().file_system), "Amiga");
        EXPECT_EQ(b.info().label, "Drums");
        auto top = b.list("/");
        ASSERT_TRUE(top.ok()) << top.error().message;
        ASSERT_EQ(top.value().size(), 1U);
        EXPECT_EQ(top.value()[0].name, "Samples");
        const auto out = dir.path() / (std::string("out-") + name);
        auto all = b.extract("/", out);
        ASSERT_TRUE(all.ok()) << all.error().message;
        EXPECT_EQ(read_file(out / "Samples" / "Kick.raw"), kick);
    }
}

/// Opens a ProDOS disk as a PO file and as a DSK file, and refuses a DO file without a volume.
TEST(ImageBrowser, OpensAnAppleIIDisk) {
    TestDir dir;
    const auto hello = pattern(700, 8);
    std::vector<u8> img(fs::kApple2DiskBytes, 0);
    u8* h = img.data() + 2 * 512 + 4;
    h[0] = 0xF5;
    std::copy_n("GAMES", 5, h + 1);
    h[0x1F] = 0x27;
    h[0x20] = 0x0D;
    h[0x23] = 6;
    h[0x25] = static_cast<u8>(280 & 0xFF);
    h[0x26] = static_cast<u8>(280 >> 8);
    u8* e = h + 39;
    e[0] = 0x25;  // A sapling file of 5 characters.
    std::copy_n("HELLO", 5, e + 1);
    e[0x10] = 0x06;
    e[0x11] = 8;
    e[0x15] = static_cast<u8>(hello.size() & 0xFF);
    e[0x16] = static_cast<u8>(hello.size() >> 8);
    img[8 * 512] = 9;
    img[8 * 512 + 1] = 10;
    std::copy_n(hello.begin(), 512, img.begin() + 9 * 512);
    std::copy(hello.begin() + 512, hello.end(), img.begin() + 10 * 512);
    write_file(dir.path() / "games.po", img);
    write_file(dir.path() / "games.dsk", img);
    write_file(dir.path() / "blank.do", std::vector<u8>(fs::kApple2DiskBytes, 0));
    for (const char* name : {"games.po", "games.dsk"}) {
        auto browser = open_image_browser(dir.path() / name);
        ASSERT_TRUE(browser.ok()) << name << ": " << browser.error().message;
        auto& b = *browser.value();
        EXPECT_EQ(b.info().file_system, BrowseFileSystem::apple2);
        EXPECT_STREQ(to_string(b.info().file_system), "Apple II");
        EXPECT_EQ(b.info().label, "GAMES");
        const auto out = dir.path() / (std::string("out-") + name);
        auto all = b.extract("/", out);
        ASSERT_TRUE(all.ok()) << all.error().message;
        EXPECT_EQ(read_file(out / "HELLO"), hello);
    }
    EXPECT_FALSE(open_image_browser(dir.path() / "blank.do").ok());
}

/// Opens Acorn ADFS disks: an L disk (old map, .adl), an E disk (new map, .adf) and an L disk without the extension,
/// and extracts the files with their RISC OS names.
TEST(ImageBrowser, OpensAnAcornAdfsDisk) {
    TestDir dir;
    const auto text = pattern(5000, 3);
    const std::vector<fs::AdfsNewFile> files{
        {"Games", true, {}, 0xFFD, 0},
        {"Games/Read.Me", false, text, 0xFFF, 0},
    };
    write_file(dir.path() / "arcade.adl", fs::make_adfs_image(fs::AdfsFormat::l, "Arcade", files).value());
    write_file(dir.path() / "arcade.img", fs::make_adfs_image(fs::AdfsFormat::l, "Arcade", files).value());
    write_file(dir.path() / "riscos.adf", fs::make_adfs_image(fs::AdfsFormat::e, "Arcade", files).value());
    for (const char* name : {"arcade.adl", "arcade.img", "riscos.adf"}) {
        auto browser = open_image_browser(dir.path() / name);
        ASSERT_TRUE(browser.ok()) << name << ": " << browser.error().message;
        auto& b = *browser.value();
        EXPECT_EQ(b.info().file_system, BrowseFileSystem::adfs) << name;
        EXPECT_STREQ(to_string(b.info().file_system), "Acorn ADFS");
        EXPECT_EQ(b.info().label, "Arcade");
        const auto out = dir.path() / (std::string("out-") + name);
        auto all = b.extract("/", out);
        ASSERT_TRUE(all.ok()) << all.error().message;
        EXPECT_EQ(read_file(out / "Games" / "Read.Me"), text);
    }
}

/// Opens an E-mu SP-12 disk (a D64 image without 1541 files) as a folder of WAV files: one sound in each memory
/// bank, with the 12-bit values as stored.
TEST(ImageBrowser, OpensAnSp12DiskAsWavFiles) {
    TestDir dir;
    std::vector<u8> stream((683 - 19) * 256, 0);
    /// Writes a 16-bit little-endian value into the stream.
    const auto put16 = [&stream](usize at, u32 v) {
        stream[at] = static_cast<u8>(v);
        stream[at + 1] = static_cast<u8>(v >> 8U);
    };
    put16(0x163, 200);      // Sound 1: start 0, 200 samples.
    put16(0x163 + 4, 100);  // Sound 2: start 0, 100 samples.
    put16(0x189, 100);      // The end of bank 0.
    put16(0x18B, 200);      // The end of bank 1.
    for (usize k = 0; k < 8; ++k) {
        stream[0x27F + k * 10 + 1] = static_cast<u8>(k == 0 ? 0x87 : 0x86);  // Sound 1 in bank 1, sound 2 in bank 0.
        stream[0x27F + k * 10 + 8] = 0xFD;
        stream[0x27F + k * 10 + 9] = 0xFF;
    }
    // Sample 6 of the data (the first sample of bank 1): 0xABC. It is the first of a pair: bytes 1289 and 1291.
    stream[1280 + 9] = 0xAB;
    stream[1280 + 11] = 0x0C;
    write_file(dir.path() / "drums.d64", formats::make_sp12_image(stream));
    auto browser = open_image_browser(dir.path() / "drums.d64");
    ASSERT_TRUE(browser.ok()) << browser.error().message;
    auto& b = *browser.value();
    EXPECT_EQ(b.info().file_system, BrowseFileSystem::sp12);
    EXPECT_STREQ(to_string(b.info().file_system), "E-mu SP-12");
    auto files = b.list("/");
    ASSERT_TRUE(files.ok()) << files.error().message;
    ASSERT_EQ(files.value().size(), 2U);
    EXPECT_EQ(files.value()[0].name, "001 Sound 1.wav");
    EXPECT_EQ(files.value()[1].name, "002 Sound 2.wav");
    const auto out = dir.path() / "out";
    auto all = b.extract("/", out);
    ASSERT_TRUE(all.ok()) << all.error().message;
    const auto wav = read_file(out / "001 Sound 1.wav");
    EXPECT_EQ(wav.size(), files.value()[0].size);
    auto audio = formats::read_wav(out / "001 Sound 1.wav");
    ASSERT_TRUE(audio.ok()) << audio.error().message;
    EXPECT_EQ(audio.value().sample_rate, formats::kSp12SampleRate);
    ASSERT_EQ(audio.value().frames(), 200U);
    EXPECT_EQ(formats::float_to_int(audio.value().samples[0], 12), 0xABC - 2048);
}

/// Gives an ISO 9660 volume of one file, that starts at a sector of the disc.
std::vector<u8> small_iso(const std::string& path, const std::vector<u8>& data, u64 start, bool xa = false) {
    fs::IsoBuilder builder;
    EXPECT_TRUE(builder.add_file(path, data.size(), {}, fs::bytes_reader(data)).ok());
    fs::IsoBuildOptions options;
    options.session_start = start;
    options.xa = xa;
    fs::MemorySink sink(fs::kUserSectorBytes);
    EXPECT_TRUE(builder.build(sink, options).ok());
    return sink.bytes();
}

/// The discs with their own file systems open from an ISO file, with the name of the console.
TEST(ImageBrowser, OpensGameDiscsWithTheirOwnFileSystems) {
    TestDir dir;
    const auto data = pattern(9000, 5);
    struct Case {
        const char* name;
        std::vector<u8> image;
        BrowseFileSystem file_system;
        fs::ConsoleSystem system;
        const char* path;
    };
    const std::vector<Case> cases{
        {"3do.iso", fs::test::make_opera_disc({{"Art/x.cel", data}}), BrowseFileSystem::opera,
         fs::ConsoleSystem::three_do, "/Art/x.cel"},
        {"x360.iso", fs::test::make_xdvdfs_disc({{"default.xex", data}}, 0x02080000), BrowseFileSystem::xdvdfs,
         fs::ConsoleSystem::xbox360, "/default.xex"},
        {"cube.gcm", fs::test::make_nintendo_disc({{"a/b.bin", data}}), BrowseFileSystem::nintendo,
         fs::ConsoleSystem::gamecube, "/files/a/b.bin"},
    };
    for (const auto& c : cases) {
        test::write_file(dir.path() / c.name, c.image);
        auto browser = open_image_browser(dir.path() / c.name);
        ASSERT_TRUE(browser.ok()) << c.name << ": " << browser.error().message;
        EXPECT_EQ(browser.value()->info().file_system, c.file_system);
        EXPECT_EQ(browser.value()->info().console.system, c.system);
        const auto report = browser.value()->extract(c.path, dir.path() / "out");
        ASSERT_TRUE(report.ok());
        EXPECT_EQ(read_file(dir.path() / "out" / std::filesystem::path(c.path).filename()), data);
    }
}

/// Without a key, an encrypted disc opens and asks for keys. With the key, its files extract.
TEST(ImageBrowser, OpensEncryptedGameDiscsWithTheKeysOfTheUser) {
    if (!fs::disc_decryption_available()) {
        GTEST_SKIP() << "This build has no OpenSSL";
    }
    TestDir dir;
    const auto key = fs::test::test_key(0x31);
    const auto data = pattern(70000, 5);
    std::vector<u8> program;
    test::write_file(dir.path() / "wii.iso", fs::test::make_wii_disc({{"a/b.bin", data}}, key, key));
    test::write_file(dir.path() / "ps3.iso", fs::test::make_ps3_disc(&key, program));

    auto locked = open_image_browser(dir.path() / "wii.iso");
    ASSERT_TRUE(locked.ok()) << locked.error().message;
    EXPECT_TRUE(locked.value()->info().needs_keys);
    EXPECT_EQ(locked.value()->info().file_system, BrowseFileSystem::wii);
    EXPECT_EQ(locked.value()->info().console.system, fs::ConsoleSystem::wii);
    EXPECT_TRUE(locked.value()->list("/").value().empty());
    locked = open_image_browser(dir.path() / "ps3.iso");
    ASSERT_TRUE(locked.ok()) << locked.error().message;
    EXPECT_TRUE(locked.value()->info().needs_keys);
    EXPECT_EQ(locked.value()->info().console.system, fs::ConsoleSystem::playstation3);
    EXPECT_EQ(locked.value()->info().console.product, "TEST-00001");
    const auto refused = locked.value()->extract("/PS3_GAME/USRDIR/EBOOT.BIN", dir.path() / "no");
    ASSERT_TRUE(refused.ok());
    EXPECT_EQ(refused.value().failed.size(), 1U);

    BrowseOptions options;
    options.keys = {fs::test::test_key(1), key};
    auto open = open_image_browser(dir.path() / "wii.iso", options);
    ASSERT_TRUE(open.ok());
    EXPECT_FALSE(open.value()->info().needs_keys);
    ASSERT_TRUE(open.value()->extract("/DATA/files/a/b.bin", dir.path() / "out").ok());
    EXPECT_EQ(read_file(dir.path() / "out" / "b.bin"), data);
    open = open_image_browser(dir.path() / "ps3.iso", options);
    ASSERT_TRUE(open.ok());
    EXPECT_FALSE(open.value()->info().needs_keys);
    ASSERT_TRUE(open.value()->extract("/PS3_GAME/USRDIR/EBOOT.BIN", dir.path() / "out").ok());
    EXPECT_EQ(read_file(dir.path() / "out" / "EBOOT.BIN"), program);
}

/// An Xbox 360 disc opens its game partition first, and the video partition stays in the list.
TEST(ImageBrowser, PrefersTheGamePartitionOfAnXboxDisc) {
    TestDir dir;
    auto image = fs::test::make_xdvdfs_disc({{"default.xex", pattern(100, 1)}}, 0x02080000);
    const auto video = small_iso("/VIDEO.TXT", pattern(10, 2), 0);
    std::copy(video.begin(), video.end(), image.begin());
    test::write_file(dir.path() / "x.iso", image);
    auto browser = open_image_browser(dir.path() / "x.iso");
    ASSERT_TRUE(browser.ok()) << browser.error().message;
    EXPECT_EQ(browser.value()->info().file_system, BrowseFileSystem::xdvdfs);
    EXPECT_GE(browser.value()->info().volumes.size(), 2U);
    BrowseOptions options;
    options.volume = 1;
    browser = open_image_browser(dir.path() / "x.iso", options);
    ASSERT_TRUE(browser.ok());
    EXPECT_TRUE(browser.value()->stat("/VIDEO.TXT").ok());
}

/// The files of a Dreamcast disc can be in the last data track, after the audio tracks of the second area.
TEST(ImageBrowser, ReadsDreamcastFilesFromALaterDataTrack) {
    TestDir dir;
    const auto data = pattern(5000, 9);
    constexpr u64 kArea = 45000;
    // The volume, cut in two tracks: the folders in track 3, and the file in track 5 after a gap in place of audio.
    auto volume = small_iso("/1ST_READ.BIN", data, kArea);
    fs::test::put_text(volume, 0, "SEGA SEGAKATANA SEGA ENTERPRISES");
    const usize file_at = volume.size() / fs::kUserSectorBytes - 3;
    const auto cut = volume.begin() + static_cast<std::ptrdiff_t>(file_at * fs::kUserSectorBytes);
    test::write_file(dir.path() / "track01.iso", std::vector<u8>(2048 * 4));
    test::write_file(dir.path() / "track02.raw", std::vector<u8>(2352 * 4));
    test::write_file(dir.path() / "track03.iso", {volume.begin(), cut});
    test::write_file(dir.path() / "track05.iso", {cut, volume.end()});
    test::write_text(dir.path() / "disc.gdi",
                     "4\n1 0 4 2048 track01.iso 0\n2 4 0 2352 track02.raw 0\n3 45000 4 2048 track03.iso 0\n4 " +
                         std::to_string(kArea + file_at) + " 4 2048 track05.iso 0\n");
    auto browser = open_image_browser(dir.path() / "disc.gdi");
    ASSERT_TRUE(browser.ok()) << browser.error().message;
    EXPECT_EQ(browser.value()->info().console.system, fs::ConsoleSystem::dreamcast);
    std::vector<u8> bytes(data.size());
    const auto n = browser.value()->read("/1ST_READ.BIN", 0, bytes);
    ASSERT_TRUE(n.ok()) << n.error().message;
    EXPECT_EQ(bytes, data);
}

/// A PC Engine disc has no file system: its tracks and its program show as files.
TEST(ImageBrowser, ShowsTheTracksOfAPcEngineDisc) {
    TestDir dir;
    std::vector<u8> data(20 * 2048);
    data[2048 + 2] = 2;
    data[2048 + 3] = 1;
    fs::test::put_text(data, 2048 + 0x20, "PC Engine CD-ROM SYSTEM");
    fs::test::put_text(data, 2048 + 0x6A, "TEST GAME");
    test::write_file(dir.path() / "1.bin", std::vector<u8>(400 * 2352));
    test::write_file(dir.path() / "2.bin", data);
    test::write_text(dir.path() / "d.cue",
                     "FILE \"1.bin\" BINARY\n  TRACK 01 AUDIO\n    INDEX 01 00:00:00\n"
                     "FILE \"2.bin\" BINARY\n  TRACK 02 MODE1/2048\n    INDEX 01 00:00:00\n");
    auto browser = open_image_browser(dir.path() / "d.cue");
    ASSERT_TRUE(browser.ok()) << browser.error().message;
    EXPECT_EQ(browser.value()->info().file_system, BrowseFileSystem::tracks);
    EXPECT_EQ(browser.value()->info().label, "TEST GAME");
    const auto files = browser.value()->list("/");
    ASSERT_TRUE(files.ok());
    ASSERT_EQ(files.value().size(), 3U);
    EXPECT_EQ(files.value()[0].name, "Boot program.bin");
    EXPECT_EQ(files.value()[0].size, 2048U);
}

/// A Form 2 file of a CD-ROM XA disc gives all its 2352-byte sectors in a RIFF file, and other files stay as they are.
TEST(ImageBrowser, ReadsForm2FilesAsRawSectors) {
    TestDir dir;
    const auto plain = pattern(3000, 4);
    fs::IsoBuilder builder;
    ASSERT_TRUE(builder.add_file("/PLAIN.TXT", plain.size(), {}, fs::bytes_reader(plain)).ok());
    constexpr u32 kMovieAt = 60;
    constexpr u32 kMovieSectors = 40;
    ASSERT_TRUE(builder.add_placed_file("/MOVIE.STR", {}, {kMovieAt, u64{kMovieSectors} * 2048, true, 1}).ok());
    fs::IsoBuildOptions options;
    options.xa = true;
    fs::MemorySink sink(2048);
    ASSERT_TRUE(builder.build(sink, options).ok());
    auto user = sink.bytes();
    ASSERT_LE(user.size(), usize{kMovieAt} * 2048);
    user.resize(usize{kMovieAt} * 2048);
    std::vector<u8> raw(usize{kMovieAt + kMovieSectors} * 2352);
    const auto movie = pattern(fs::kForm2SectorBytes, 8);
    for (u32 i = 0; i < kMovieAt + kMovieSectors; ++i) {
        const std::span<u8, fs::kRawSectorBytes> out(&raw[usize{i} * 2352], 2352);
        if (i < kMovieAt) {
            fs::encode_mode2_form1_sector(i, {}, std::span<const u8, 2048>(&user[usize{i} * 2048], 2048), out);
        } else {
            fs::encode_mode2_form2_sector(i, {1, 0, fs::kXaVideo, 0},
                                          std::span<const u8, fs::kForm2SectorBytes>(movie.data(), movie.size()), out);
        }
    }
    test::write_file(dir.path() / "xa.bin", raw);
    test::write_text(dir.path() / "xa.cue", "FILE \"xa.bin\" BINARY\n  TRACK 01 MODE2/2352\n    INDEX 01 00:00:00\n");
    auto browser = open_image_browser(dir.path() / "xa.cue");
    ASSERT_TRUE(browser.ok()) << browser.error().message;
    ASSERT_TRUE(browser.value()->extract("/", dir.path() / "out").ok());
    EXPECT_EQ(read_file(dir.path() / "out" / "PLAIN.TXT"), plain);
    const auto file = read_file(dir.path() / "out" / "MOVIE.STR");
    ASSERT_EQ(file.size(), 44U + usize{kMovieSectors} * 2352);
    EXPECT_EQ(std::memcmp(file.data(), "RIFF", 4), 0);
    EXPECT_EQ(std::memcmp(&file[8], "CDXAfmt ", 8), 0);
    EXPECT_TRUE(std::equal(file.begin() + 44, file.end(), raw.begin() + std::ptrdiff_t{kMovieAt} * 2352));
}

}  // namespace
}  // namespace dc::fs_jobs
