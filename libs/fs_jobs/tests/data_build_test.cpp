// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/iso9660.hpp>
#include <deckcast/fs/volume_header.hpp>
#include <deckcast/fs_jobs/data_build.hpp>

#include <atomic>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

#include "test_dir.hpp"

namespace dc::fs_jobs {
namespace {

/// Writes a file of n bytes that count up from a start value.
void write_file(const std::filesystem::path& file, usize n, u8 start) {
    std::filesystem::create_directories(file.parent_path());
    std::ofstream out(file, std::ios::binary);
    for (usize i = 0; i < n; ++i) {
        out.put(static_cast<char>(static_cast<u8>(start + i)));
    }
}

/// Reads all bytes of a file.
std::vector<u8> read_file(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

/// Makes a folder "Holiday" with two files and a subfolder.
std::filesystem::path sample_folder(const test::TestDir& dir) {
    const auto root = dir.path() / "Holiday";
    write_file(root / "notes.txt", 3000, 1);
    write_file(root / "Photos" / "beach photo.jpg", 9000, 2);
    write_file(root / "Photos" / "empty.bin", 0, 0);
    return root;
}

/// Reads the names, the file systems and the UDF revisions.
TEST(DataBuild, Names) {
    EXPECT_EQ(file_systems_name(FileSystems::iso9660_joliet_udf), "iso+joliet+udf");
    EXPECT_EQ(parse_file_systems("udf").value(), FileSystems::udf);
    EXPECT_FALSE(parse_file_systems("hfs").ok());
    EXPECT_EQ(parse_udf_revision("2.60").value(), fs::UdfRevision::r2_60);
    EXPECT_FALSE(parse_udf_revision("2.10").ok());
}

/// Plans an image without a write: the plan gives the same size and facts as the build, and an image file that
/// exists does not stop it.
TEST(DataBuild, Plan) {
    test::TestDir dir;
    DataBuildSettings s;
    s.sources = {sample_folder(dir)};
    s.output = dir.path();
    s.systems = FileSystems::iso9660_joliet_udf;
    auto plan = plan_data_image(s);
    ASSERT_TRUE(plan.ok()) << plan.error().message;
    EXPECT_EQ(plan.value().image, dir.path() / "Holiday.iso");
    EXPECT_FALSE(std::filesystem::exists(plan.value().image));
    auto report = DataBuildJob(s).run();
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(plan.value().sectors, report.value().sectors);
    EXPECT_EQ(plan.value().files, report.value().files);
    EXPECT_EQ(plan.value().bytes, 12000U);
    EXPECT_TRUE(plan_data_image(s).ok());
    s.sources = {dir.path() / "missing"};
    EXPECT_EQ(plan_data_image(s).error().code, ErrorCode::not_found);
}

/// Builds an ISO 9660, Joliet and UDF image of one folder: its contents go into the root folder, and the label is
/// the folder name. ISO 9660 reads each file.
TEST(DataBuild, BuildsBridgeImage) {
    test::TestDir dir;
    DataBuildSettings s;
    s.sources = {sample_folder(dir)};
    s.output = dir.path() / "holiday.iso";
    s.systems = FileSystems::iso9660_joliet_udf;
    s.udf = fs::UdfRevision::r2_01;
    f64 last = 0.0;
    auto report = DataBuildJob(s).run(JobControl([&](std::string_view, f64 p) { last = p; }));
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(report.value().label, "Holiday");
    EXPECT_EQ(report.value().files, 3U);
    EXPECT_EQ(report.value().folders, 1U);
    EXPECT_EQ(report.value().bytes, 12000U);
    EXPECT_DOUBLE_EQ(last, 1.0);
    EXPECT_EQ(std::filesystem::file_size(s.output), report.value().sectors * 2048);

    const std::vector<u8> bytes = read_file(s.output);
    ASSERT_GT(bytes.size(), 257U * 2048);
    EXPECT_EQ(std::memcmp(bytes.data() + 19 * 2048 + 1, "BEA01", 5), 0);
    EXPECT_EQ(std::memcmp(bytes.data() + 20 * 2048 + 1, "NSR03", 5), 0);
    EXPECT_EQ(bytes[256 * 2048], 2);  // The anchor volume descriptor pointer.

    fs::MemorySource source(bytes, 2048);
    auto volume = fs::open_iso9660(source);
    ASSERT_TRUE(volume.ok()) << volume.error().message;
    auto photo = volume.value().find("/Photos/beach photo.jpg");
    ASSERT_TRUE(photo.ok()) << photo.error().message;
    std::vector<u8> data(9000);
    ASSERT_TRUE(volume.value().read(photo.value(), 0, data).ok());
    EXPECT_EQ(data, read_file(dir.path() / "Holiday" / "Photos" / "beach photo.jpg"));
    EXPECT_TRUE(photo.value().modified.valid());
}

/// Reads and writes the dates of the volume header, and refuses bad dates.
TEST(DataBuild, HeaderDates) {
    auto d = parse_header_date("2025-03-04 05:06:07");
    ASSERT_TRUE(d.ok()) << d.error().message;
    EXPECT_EQ(d.value().year, 2025);
    EXPECT_EQ(d.value().second, 7);
    EXPECT_EQ(header_date_text(d.value()), "2025-03-04 05:06:07");
    EXPECT_EQ(header_date_text(parse_header_date("2030-12-31").value()), "2030-12-31 00:00:00");
    EXPECT_EQ(header_date_text(parse_header_date("2030-12-31 23:59").value()), "2030-12-31 23:59:00");
    EXPECT_FALSE(parse_header_date("").value().valid());
    EXPECT_EQ(header_date_text({}), "");
    for (const char* bad : {"2025-13-01", "2025-1-1", "1899-01-01", "2025-01-01T00:00", "2025-01-01 24:00", "x"}) {
        EXPECT_FALSE(parse_header_date(bad).ok()) << bad;
    }
}

/// Writes the fields of the volume header that the settings give, and keeps the defaults for the others.
TEST(DataBuild, HeaderFields) {
    test::TestDir dir;
    DataBuildSettings s;
    s.sources = {sample_folder(dir)};
    s.output = dir.path() / "header.iso";
    s.header.publisher = "DECKCAST";
    s.header.volume_set = "SET_1";
    s.header.expires = parse_header_date("2040-01-02 03:04:05").value();
    ASSERT_TRUE(DataBuildJob(s).run().ok());
    const std::vector<u8> bytes = read_file(s.output);
    fs::MemorySource source(bytes, 2048);
    auto volume = fs::open_iso9660(source);
    ASSERT_TRUE(volume.ok()) << volume.error().message;
    const fs::VolumeHeader header = fs::header_of(volume.value().info());
    EXPECT_EQ(header.publisher, "DECKCAST");
    EXPECT_EQ(header.volume_set, "SET_1");
    EXPECT_EQ(header.preparer, "DECKCAST");  // ISO 9660 keeps capital letters.
    EXPECT_EQ(header.expires.year, 2040);
    EXPECT_EQ(header.expires.second, 5);
    EXPECT_TRUE(header.created.valid());
}

/// Builds a UDF image of two sources: each goes into the root folder with its name.
TEST(DataBuild, UdfAloneAndTwoSources) {
    test::TestDir dir;
    write_file(dir.path() / "a.txt", 10, 0);
    DataBuildSettings s;
    s.sources = {sample_folder(dir), dir.path() / "a.txt"};
    s.output = dir.path() / "two.udf";
    s.systems = FileSystems::udf;
    s.udf = fs::UdfRevision::r2_50;
    auto report = DataBuildJob(s).run();
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(report.value().label, "DATA");
    EXPECT_EQ(report.value().files, 4U);
    EXPECT_EQ(report.value().folders, 2U);
    const std::vector<u8> bytes = read_file(s.output);
    EXPECT_EQ(std::memcmp(bytes.data() + 16 * 2048 + 1, "BEA01", 5), 0);
    fs::MemorySource source(bytes, 2048);
    EXPECT_FALSE(fs::open_iso9660(source).ok());
}

/// Builds a bootable image with a BIOS and a UEFI boot image: the boot record follows the primary descriptor, and
/// the catalog points to the bytes of each image.
TEST(DataBuild, Bootable) {
    test::TestDir dir;
    write_file(dir.path() / "boot" / "loader.bin", 2048, 9);
    write_file(dir.path() / "boot" / "efi.img", 4096, 3);
    DataBuildSettings s;
    s.sources = {sample_folder(dir)};
    s.output = dir.path() / "boot.iso";
    BootImage bios;
    bios.file = dir.path() / "boot" / "loader.bin";
    bios.id = "DeckCast";
    BootImage efi;
    efi.file = dir.path() / "boot" / "efi.img";
    efi.platform = fs::BootPlatform::efi;
    s.boot = {bios, efi};
    auto report = DataBuildJob(s).run();
    ASSERT_TRUE(report.ok()) << report.error().message;
    const std::vector<u8> bytes = read_file(s.output);
    const u8* record = bytes.data() + 17 * 2048;
    EXPECT_EQ(std::memcmp(record + 7, "EL TORITO SPECIFICATION", 23), 0);
    const u32 catalog = record[71] | (u32{record[72]} << 8U) | (u32{record[73]} << 16U);
    const u8* c = bytes.data() + catalog * 2048;
    EXPECT_EQ(c[32], 0x88);
    const u32 bios_block = c[40] | (u32{c[41]} << 8U) | (u32{c[42]} << 16U);
    EXPECT_EQ(std::vector<u8>(bytes.data() + bios_block * 2048, bytes.data() + bios_block * 2048 + 2048),
              read_file(bios.file));
    EXPECT_EQ(c[64], 0x91);
    EXPECT_EQ(c[65], 0xEF);

    s.boot[1].file = dir.path() / "boot" / "missing.img";
    s.overwrite = true;
    EXPECT_EQ(DataBuildJob(s).run().error().code, ErrorCode::not_found);
    s.boot = {bios};
    s.systems = FileSystems::udf;
    EXPECT_EQ(DataBuildJob(s).run().error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(parse_boot_emulation("1.44").value(), fs::BootEmulation::floppy_1_44);
    EXPECT_FALSE(parse_boot_emulation("zip").ok());
}

/// Writes the hybrid partition table: the BIOS code, the active partition over the image and the EFI system
/// partition. Refuses code of the wrong size and code that does not exist.
TEST(DataBuild, Hybrid) {
    test::TestDir dir;
    write_file(dir.path() / "boot" / "loader.bin", 2048, 9);
    write_file(dir.path() / "boot" / "efi.img", 4096, 3);
    write_file(dir.path() / "boot" / "isohdpfx.bin", 432, 5);
    DataBuildSettings s;
    s.sources = {sample_folder(dir)};
    s.output = dir.path() / "hybrid.iso";
    BootImage bios;
    bios.file = dir.path() / "boot" / "loader.bin";
    BootImage efi;
    efi.file = dir.path() / "boot" / "efi.img";
    efi.platform = fs::BootPlatform::efi;
    s.boot = {bios, efi};
    s.hybrid_code = dir.path() / "boot" / "isohdpfx.bin";
    auto report = DataBuildJob(s).run();
    ASSERT_TRUE(report.ok()) << report.error().message;
    const std::vector<u8> bytes = read_file(s.output);
    const std::vector<u8> code = read_file(s.hybrid_code);
    EXPECT_EQ(std::vector<u8>(bytes.data(), bytes.data() + 432), code);
    EXPECT_EQ(bytes[446], 0x80);
    EXPECT_EQ(bytes[450], 0x17);
    EXPECT_EQ(bytes[466], 0xEF);
    EXPECT_EQ(bytes[510], 0x55);
    EXPECT_EQ(bytes[511], 0xAA);

    s.overwrite = true;
    write_file(s.hybrid_code, 100, 5);
    EXPECT_EQ(DataBuildJob(s).run().error().code, ErrorCode::invalid_argument);
    s.hybrid_code = dir.path() / "boot" / "missing.bin";
    EXPECT_EQ(DataBuildJob(s).run().error().code, ErrorCode::not_found);
    s.hybrid_code.clear();
    s.hybrid = true;
    s.boot = {bios};
    EXPECT_EQ(DataBuildJob(s).run().error().code, ErrorCode::invalid_argument);
}

/// Refuses an image that exists, a source that does not exist and a bad level.
TEST(DataBuild, Errors) {
    test::TestDir dir;
    DataBuildSettings s;
    s.sources = {sample_folder(dir)};
    s.output = dir.path() / "out.iso";
    write_file(s.output, 1, 0);
    EXPECT_EQ(DataBuildJob(s).run().error().code, ErrorCode::conflict);
    s.overwrite = true;
    s.iso_level = 4;
    EXPECT_EQ(DataBuildJob(s).run().error().code, ErrorCode::invalid_argument);
    s.iso_level = 1;
    s.sources = {dir.path() / "missing"};
    EXPECT_EQ(DataBuildJob(s).run().error().code, ErrorCode::not_found);
    s.sources = {};
    EXPECT_EQ(DataBuildJob(s).run().error().code, ErrorCode::invalid_argument);
}

/// Cancels a build during the file data: the job leaves no partial file and keeps the old image.
TEST(DataBuild, CancelKeepsTheOldImage) {
    test::TestDir dir;
    DataBuildSettings s;
    s.sources = {sample_folder(dir)};
    s.output = dir.path() / "out.iso";
    s.overwrite = true;
    write_file(s.output, 5, 7);
    const auto old = read_file(s.output);
    std::atomic<bool> cancel{false};
    const JobControl control([&](std::string_view, f64) { cancel = true; }, &cancel);
    EXPECT_EQ(DataBuildJob(s).run(control).error().code, ErrorCode::conflict);
    EXPECT_EQ(read_file(s.output), old);
    EXPECT_EQ(std::distance(std::filesystem::directory_iterator(dir.path()), {}), 2);
}

}  // namespace
}  // namespace dc::fs_jobs
