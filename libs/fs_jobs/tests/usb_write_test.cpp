// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/hash.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_sink.hpp>
#include <deckcast/fs/fat32.hpp>
#include <deckcast/fs/iso_builder.hpp>
#include <deckcast/fs/removable_drive.hpp>
#include <deckcast/fs_jobs/usb_write.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "test_dir.hpp"

namespace dc::fs_jobs {
namespace {

/// A drive in memory that changes one byte of each write at an offset, as a bad flash drive does.
class FlakyDrive final : public fs::RawDrive {
public:
    /// Makes a drive of a size that changes the byte at bad_offset.
    FlakyDrive(u64 size, u64 bad_offset) : inner_(size), bad_offset_(bad_offset) {}
    /// Gives the size.
    [[nodiscard]] u64 size() const noexcept override { return inner_.size(); }
    /// Gives the sector size.
    [[nodiscard]] u32 sector_size() const noexcept override { return inner_.sector_size(); }
    /// Writes, then changes the bad byte when the write has it.
    Result<void> write(u64 offset, std::span<const u8> data) override {
        auto written = inner_.write(offset, data);
        if (written.ok() && bad_offset_ >= offset && bad_offset_ < offset + data.size()) {
            inner_.bytes()[static_cast<usize>(bad_offset_)] ^= 0xFF;
        }
        return written;
    }
    /// Reads.
    Result<void> read(u64 offset, std::span<u8> data) override { return inner_.read(offset, data); }
    /// Flushes.
    Result<void> flush() override { return inner_.flush(); }

private:
    fs::MemoryDrive inner_;
    u64 bad_offset_;
};

/// Writes an image of bytes bytes with a pattern and gives its bytes.
std::vector<u8> make_image(const std::filesystem::path& file, usize bytes) {
    std::vector<u8> data(bytes);
    for (usize i = 0; i < bytes; ++i) {
        data[i] = static_cast<u8>(i * 7 + i / 4096);
    }
    std::ofstream(file, std::ios::binary)
        .write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    return data;
}

/// Writes a small WIM image: one metadata resource of 1000 bytes and four file resources of 600000 bytes, with the
/// lookup table and XML data of 100 bytes after them.
void make_wim(const std::filesystem::path& file) {
    std::vector<u8> w(0xD0, 0);
    const auto put = [&w](usize at, u64 v, usize n) {
        for (usize i = 0; i < n; ++i) {
            w[at + i] = static_cast<u8>(v >> (8 * i));
        }
    };
    std::copy_n("MSWIM\0\0\0", 8, w.begin());
    put(0x08, 0xD0, 4);
    put(0x0C, 0x10D00, 4);
    put(0x28, 1, 2);
    put(0x2A, 1, 2);
    put(0x2C, 1, 4);
    const std::vector<u64> sizes{1000, 600000, 600000, 600000, 600000};
    std::vector<u8> table;
    for (usize r = 0; r < sizes.size(); ++r) {
        std::vector<u8> e(50, 0);
        const u64 at = w.size();
        for (usize b = 0; b < 7; ++b) {
            e[b] = static_cast<u8>(sizes[r] >> (8 * b));
        }
        e[7] = r == 0 ? 2 : 0;
        for (usize b = 0; b < 8; ++b) {
            e[8 + b] = static_cast<u8>(at >> (8 * b));
            e[16 + b] = static_cast<u8>(sizes[r] >> (8 * b));
        }
        e[24] = 1;
        e[26] = 1;
        table.insert(table.end(), e.begin(), e.end());
        for (u64 i = 0; i < sizes[r]; ++i) {
            w.push_back(static_cast<u8>(i * 13 + r));
        }
    }
    const usize table_at = w.size();
    w.insert(w.end(), table.begin(), table.end());
    put(0x30, table.size(), 7);
    w[0x37] = 2;
    put(0x38, table_at, 8);
    put(0x40, table.size(), 8);
    put(0x48, 100, 7);
    put(0x50, w.size(), 8);
    put(0x58, 100, 8);
    w.resize(w.size() + 100, 'x');
    std::ofstream(file, std::ios::binary)
        .write(reinterpret_cast<const char*>(w.data()), static_cast<std::streamsize>(w.size()));
}

/// Runs one write.
Result<UsbWriteResult> write(const std::filesystem::path& image, std::vector<UsbTarget> targets,
                             const UsbWriteSettings& settings = {}, const JobControl& control = {}) {
    return UsbWriteJob(image, std::move(targets), settings).run(control);
}

/// Makes an ISO file from the files of a folder.
/// @param tree   The folder.
/// @param file   The ISO file.
/// @param label  The volume label.
/// @param udf    The image has only a UDF volume, as a Windows ISO. False: it has ISO 9660 and Joliet.
void build_iso(const std::filesystem::path& tree, const std::filesystem::path& file, const std::string& label,
               bool udf) {
    fs::IsoBuilder builder;
    const fs::DateTime date{2026, 12, 23, 12, 0, 0, 0};
    for (const auto& entry : std::filesystem::recursive_directory_iterator(tree)) {
        const auto path = "/" + entry.path().lexically_relative(tree).generic_string();
        if (entry.is_directory()) {
            ASSERT_TRUE(builder.add_folder(path, date).ok());
            continue;
        }
        const auto bytes = std::make_shared<std::vector<u8>>(test::read_file(entry.path()));
        const auto read = [bytes](u64 offset, std::span<u8> out) -> Result<void> {
            std::copy_n(bytes->begin() + static_cast<std::ptrdiff_t>(offset), out.size(), out.begin());
            return {};
        };
        ASSERT_TRUE(builder.add_file(path, bytes->size(), date, read).ok());
    }
    fs::IsoBuildOptions options;
    options.header.label = label;
    options.iso9660 = !udf;
    options.joliet = !udf;
    options.udf = udf ? fs::UdfRevision::r1_02 : fs::UdfRevision::none;
    auto sink = fs::FileSink::create(file, 2048);
    ASSERT_TRUE(sink.ok());
    const auto built = builder.build(*sink.value(), options);
    ASSERT_TRUE(built.ok()) << built.error().message;
}

/// Writes an image that is not whole sectors to two drives (512 and 4096-byte sectors), verifies both,
/// and checks the bytes, the zeros after the image and the MD5 values.
TEST(UsbWrite, WritesAndVerifiesTwoDrives) {
    test::TestDir dir;
    const auto image = dir.path() / "stick.img";
    const auto bytes = make_image(image, (5U << 20U) + 100);
    fs::MemoryDrive one(8U << 20U, 512, 0xEE);
    fs::MemoryDrive two(8U << 20U, 4096, 0xEE);
    f64 last = 0.0;
    auto result = write(image, {{"/dev/sdb", &one}, {"/dev/sdc", &two}}, {}, JobControl([&](std::string_view, f64 p) {
                            EXPECT_GE(p, last);
                            last = p;
                        }));
    ASSERT_TRUE(result.ok()) << result.error().message;
    EXPECT_TRUE(result.value().ok());
    EXPECT_DOUBLE_EQ(last, 1.0);
    Md5 md5;
    md5.update(bytes);
    const std::string expected = md5.finish_hex();
    EXPECT_EQ(result.value().image_md5, expected);
    ASSERT_EQ(result.value().drives.size(), 2U);
    for (const auto* drive : {&one, &two}) {
        EXPECT_TRUE(std::equal(bytes.begin(), bytes.end(), drive->bytes().begin()));
        EXPECT_EQ(drive->bytes()[bytes.size()], 0);  // The zeros to the end of the last sector.
        EXPECT_EQ(drive->bytes().back(), 0xEE);      // The rest of the drive is not written.
        EXPECT_EQ(drive->flushes(), 1);
    }
    EXPECT_EQ(result.value().drives[0].written, (5U << 20U) + 512U);
    EXPECT_EQ(result.value().drives[1].written, (5U << 20U) + 4096U);
    EXPECT_EQ(result.value().drives[1].drive_md5, expected);
    EXPECT_EQ(describe_usb_drive(result.value().drives[0], true), "/dev/sdb: written and verified, MD5 " + expected);
}

/// Finds a drive that changes a byte, notes a drive that cannot be read back, and keeps the good drive.
TEST(UsbWrite, FindsBadDrives) {
    test::TestDir dir;
    const auto image = dir.path() / "stick.img";
    (void)make_image(image, 1U << 20U);
    FlakyDrive flaky(2U << 20U, 300000);
    fs::MemoryDrive unreadable(2U << 20U);
    unreadable.fail_reads_of(10);
    fs::MemoryDrive good(2U << 20U);
    auto result = write(image, {{"a", &flaky}, {"b", &unreadable}, {"c", &good}});
    ASSERT_TRUE(result.ok()) << result.error().message;
    EXPECT_FALSE(result.value().ok());
    EXPECT_EQ(result.value().drives[0].first_difference, 300000);
    EXPECT_EQ(describe_usb_drive(result.value().drives[0], true),
              "a: written, but the verify found a difference at byte 300000");
    EXPECT_FALSE(result.value().drives[1].error.empty());
    EXPECT_EQ(describe_usb_drive(result.value().drives[1], true).rfind("b: failed: Verify:", 0), 0U);
    EXPECT_TRUE(result.value().drives[2].ok());

    // Without the verification, the changed byte is not found.
    FlakyDrive again(2U << 20U, 300000);
    auto unverified = write(image, {{"a", &again}}, UsbWriteSettings{false});
    ASSERT_TRUE(unverified.ok());
    EXPECT_TRUE(unverified.value().ok());
    EXPECT_FALSE(unverified.value().drives[0].verified);
}

/// Refuses no drives, an empty image, a missing image and a drive that is too small, and stops at a cancel.
TEST(UsbWrite, Refusals) {
    test::TestDir dir;
    const auto image = dir.path() / "stick.img";
    (void)make_image(image, 1U << 20U);
    fs::MemoryDrive small(512U << 10U);
    fs::MemoryDrive large(2U << 20U);
    EXPECT_EQ(write(image, {}).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(write(image, {{"small", &small}}).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(write(dir.path() / "none.img", {{"large", &large}}).error().code, ErrorCode::not_found);
    std::ofstream(dir.path() / "empty.img").close();
    EXPECT_EQ(write(dir.path() / "empty.img", {{"large", &large}}).error().code, ErrorCode::invalid_argument);
    std::atomic<bool> cancel{true};
    EXPECT_EQ(write(image, {{"large", &large}}, {}, JobControl({}, &cancel)).error().code, ErrorCode::conflict);
    EXPECT_FALSE(write_usb_devices(image, {"/dev/not-a-drive"}).ok());
}

/// Describes a removable drive with its bus, size and volumes.
TEST(UsbWrite, DescribesDrives) {
    fs::RemovableDrive drive;
    drive.device = "/dev/sdb";
    drive.model = "SanDisk Ultra";
    drive.bus = fs::DriveBus::usb;
    drive.size = 32'000'000'000ULL;
    drive.volumes = {"/media/x"};
    EXPECT_EQ(describe_removable_drive(drive), "/dev/sdb: SanDisk Ultra, USB, 32.0 GB (mounted at /media/x)");
}

/// Builds an ISO with a UEFI boot file, a file with a long name and a folder, and gives its path.
std::filesystem::path make_boot_iso(const test::TestDir& dir, bool udf = false) {
    const auto tree = dir.path() / "tree";
    std::filesystem::create_directories(tree / "EFI" / "BOOT");
    std::filesystem::create_directories(tree / "live");
    make_image(tree / "EFI" / "BOOT" / "BOOTX64.EFI", 70000);
    make_image(tree / "live" / "Filesystem Image.squashfs", 300000);
    std::ofstream(tree / "readme.txt") << "Boot me";
    const auto iso = dir.path() / "boot.iso";
    build_iso(tree, iso, "LIVE_2026", udf);
    return iso;
}

/// Reads the facts of an ISO and of an image that is not ISO 9660.
TEST(UsbWrite, InspectsImages) {
    test::TestDir dir;
    const auto iso = make_boot_iso(dir);
    auto facts = inspect_usb_image(iso);
    ASSERT_TRUE(facts.ok()) << facts.error().message;
    EXPECT_TRUE(facts.value().volume);
    EXPECT_FALSE(facts.value().hybrid);
    EXPECT_EQ(facts.value().label, "LIVE_2026");
    EXPECT_EQ(facts.value().files, 3U);
    EXPECT_EQ(facts.value().efi_loader, "EFI/BOOT/BOOTX64.EFI");
    EXPECT_EQ(facts.value().suggested_mode(), UsbWriteMode::uefi);
    EXPECT_NE(describe_usb_image(facts.value()).find("UEFI boot file"), std::string::npos);

    make_image(dir.path() / "raw.img", 100000);
    auto raw = inspect_usb_image(dir.path() / "raw.img");
    ASSERT_TRUE(raw.ok());
    EXPECT_FALSE(raw.value().volume);
    EXPECT_EQ(raw.value().suggested_mode(), UsbWriteMode::as_is);
    EXPECT_FALSE(inspect_usb_image(dir.path() / "missing.iso").ok());

    EXPECT_EQ(parse_usb_write_mode("uefi").value(), UsbWriteMode::uefi);
    EXPECT_EQ(parse_usb_write_mode(usb_write_mode_name(UsbWriteMode::as_is)).value(), UsbWriteMode::as_is);
    EXPECT_FALSE(parse_usb_write_mode("bios").ok());
}

/// Makes two drives bootable with UEFI and verifies them: the MBR, the FAT32 partition and the files.
TEST(UsbWrite, MakesUefiDrives) {
    test::TestDir dir;
    const auto iso = make_boot_iso(dir);
    fs::MemoryDrive first(u64{48} << 20, 512, 0xEE);
    fs::MemoryDrive second(u64{300} << 20, 4096, 0xEE);
    UsbWriteSettings settings;
    settings.mode = UsbWriteMode::uefi;
    std::vector<f64> steps;
    auto result = write(iso, {{"first", &first}, {"second", &second}}, settings,
                        JobControl([&steps](std::string_view, f64 f) { steps.push_back(f); }));
    ASSERT_TRUE(result.ok()) << result.error().message;
    const auto& r = result.value();
    EXPECT_TRUE(r.ok());
    EXPECT_EQ(r.mode, UsbWriteMode::uefi);
    EXPECT_FALSE(r.bios_boot);  // No bootmgr: the MBR keeps the INT 18h code.
    ASSERT_EQ(r.drives.size(), 2U);
    for (const auto& d : r.drives) {
        EXPECT_TRUE(d.verified) << d.device;
        EXPECT_EQ(d.drive_md5, r.image_md5) << d.device;
    }
    for (const fs::MemoryDrive* drive : {&first, &second}) {
        const auto& b = drive->bytes();
        // The MBR: an active FAT32 (LBA) partition at 1 MiB.
        EXPECT_EQ(b[0], 0xCD);
        EXPECT_EQ(b[510], 0x55);
        EXPECT_EQ(b[511], 0xAA);
        EXPECT_EQ(b[446], 0x80);
        EXPECT_EQ(b[450], 0x0C);
        const u32 start = u32{b[454]} | (u32{b[455]} << 8U) | (u32{b[456]} << 16U);
        EXPECT_EQ(u64{start} * drive->sector_size(), u64{1} << 20U);
        // The volume: a FAT32 boot sector with the label of the ISO.
        const u8* v = b.data() + (u64{1} << 20U);
        EXPECT_EQ(std::string(reinterpret_cast<const char*>(v + 82), 8), "FAT32   ");
        EXPECT_EQ(std::string(reinterpret_cast<const char*>(v + 71), 11), "LIVE_2026  ");
        // The old data at the end of the drive is cleared, so no old GPT stays.
        EXPECT_EQ(b.back(), 0);
    }
    ASSERT_FALSE(steps.empty());
    EXPECT_DOUBLE_EQ(steps.back(), 1.0);
    EXPECT_TRUE(std::is_sorted(steps.begin(), steps.end()));
}

/// Makes a UEFI drive from an image that has its files only in UDF, as a Windows ISO does, and verifies it.
TEST(UsbWrite, MakesUefiDriveFromUdf) {
    test::TestDir dir;
    const auto iso = make_boot_iso(dir, true);
    auto facts = inspect_usb_image(iso);
    ASSERT_TRUE(facts.ok()) << facts.error().message;
    EXPECT_TRUE(facts.value().volume);
    EXPECT_TRUE(facts.value().udf);
    EXPECT_TRUE(facts.value().from_udf);
    EXPECT_EQ(facts.value().label, "LIVE_2026");
    EXPECT_EQ(facts.value().files, 3U);
    EXPECT_EQ(facts.value().efi_loader, "EFI/BOOT/BOOTX64.EFI");
    EXPECT_EQ(facts.value().suggested_mode(), UsbWriteMode::uefi);
    EXPECT_EQ(describe_usb_image(facts.value()).rfind("UDF \"LIVE_2026\", 3 files", 0), 0U)
        << describe_usb_image(facts.value());

    fs::MemoryDrive drive(u64{48} << 20, 512, 0xEE);
    UsbWriteSettings settings;
    settings.mode = UsbWriteMode::uefi;
    auto result = write(iso, {{"drive", &drive}}, settings);
    ASSERT_TRUE(result.ok()) << result.error().message;
    ASSERT_EQ(result.value().drives.size(), 1U);
    EXPECT_TRUE(result.value().drives.front().verified);
    EXPECT_EQ(result.value().drives.front().drive_md5, result.value().image_md5);
    const u8* v = drive.bytes().data() + (u64{1} << 20U);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(v + 71), 11), "LIVE_2026  ");
}

/// Makes a drive with a FAT32 boot partition and an NTFS partition from a Windows-like ISO in UDF, and verifies
/// the files of both partitions.
TEST(UsbWrite, MakesUefiDriveWithNtfs) {
    test::TestDir dir;
    const auto tree = dir.path() / "win";
    std::filesystem::create_directories(tree / "EFI" / "BOOT");
    std::filesystem::create_directories(tree / "sources");
    make_image(tree / "EFI" / "BOOT" / "BOOTX64.EFI", 70000);
    make_image(tree / "bootmgr.efi", 40000);
    make_image(tree / "sources" / "boot.wim", 900000);
    make_image(tree / "sources" / "install.wim", 2500000);
    make_image(tree / "sources" / "setup.exe", 30000);
    const auto iso = dir.path() / "win.iso";
    build_iso(tree, iso, "CCCOMA_X64FRE", true);

    fs::MemoryDrive drive(u64{160} << 20, 512, 0xEE);
    UsbWriteSettings settings;
    settings.mode = UsbWriteMode::uefi;
    settings.ntfs = true;
    auto result = write(iso, {{"drive", &drive}}, settings);
    ASSERT_TRUE(result.ok()) << result.error().message;
    EXPECT_TRUE(result.value().split);
    ASSERT_EQ(result.value().drives.size(), 1U);
    const auto& d = result.value().drives.front();
    EXPECT_TRUE(d.ok()) << d.error;
    EXPECT_TRUE(d.verified);
    EXPECT_EQ(d.drive_md5, result.value().image_md5);

    // The MBR: an active FAT32 boot partition of 64 MiB at 1 MiB, then NTFS to the end.
    const auto& b = drive.bytes();
    const auto entry = [&b](usize i, usize field) {
        const u8* e = &b[446 + 16 * i + field];
        return u32{e[0]} | (u32{e[1]} << 8U) | (u32{e[2]} << 16U) | (u32{e[3]} << 24U);
    };
    EXPECT_EQ(b[446], 0x80);
    EXPECT_EQ(b[450], 0x0C);
    EXPECT_EQ(entry(0, 8), 2048U);
    EXPECT_EQ(entry(0, 12), (64U << 20U) / 512U);
    EXPECT_EQ(b[462], 0x00);
    EXPECT_EQ(b[466], 0x07);
    const u32 ntfs = entry(1, 8);
    EXPECT_EQ(ntfs, 2048U + (64U << 20U) / 512U);
    EXPECT_EQ(u64{ntfs} + entry(1, 12), drive.size() / 512);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(&b[usize{ntfs} * 512 + 3]), 8), "NTFS    ");
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(&b[(u64{1} << 20U) + 71]), 11), "CCCOMA_X64F");
}

/// Makes a drive with one FAT32 partition from a Windows-like ISO whose install.wim is split into .swm parts, and
/// verifies the parts.
TEST(UsbWrite, MakesUefiDriveWithSplitWim) {
    test::TestDir dir;
    const auto tree = dir.path() / "win";
    std::filesystem::create_directories(tree / "EFI" / "BOOT");
    std::filesystem::create_directories(tree / "sources");
    make_image(tree / "EFI" / "BOOT" / "BOOTX64.EFI", 70000);
    make_image(tree / "sources" / "boot.wim", 900000);
    make_image(tree / "bootmgr", 50000);
    make_wim(tree / "sources" / "install.wim");
    const auto iso = dir.path() / "win.iso";
    build_iso(tree, iso, "CCCOMA_X64FRE", true);
    auto facts = inspect_usb_image(iso);
    ASSERT_TRUE(facts.ok()) << facts.error().message;
    EXPECT_TRUE(facts.value().bios_loader);
    EXPECT_NE(describe_usb_image(facts.value()).find("BIOS boot file bootmgr"), std::string::npos);

    fs::MemoryDrive drive(u64{96} << 20, 512, 0xEE);
    UsbWriteSettings settings;
    settings.mode = UsbWriteMode::uefi;
    settings.split_wim = true;
    settings.wim_part_bytes = u64{1} << 20;
    auto result = write(iso, {{"drive", &drive}}, settings);
    ASSERT_TRUE(result.ok()) << result.error().message;
    EXPECT_FALSE(result.value().split);
    EXPECT_EQ(result.value().wim_parts, 4U);
    EXPECT_TRUE(result.value().bios_boot);
    ASSERT_EQ(result.value().drives.size(), 1U);
    const auto& d = result.value().drives.front();
    EXPECT_TRUE(d.ok()) << d.error;
    EXPECT_TRUE(d.verified);
    EXPECT_EQ(d.drive_md5, result.value().image_md5);

    // One FAT32 partition, and the header of each part on the drive, with its part number.
    const auto& b = drive.bytes();
    EXPECT_EQ(b[450], 0x0C);
    EXPECT_EQ(b[466], 0x00);
    // The ISO has bootmgr, so the MBR and the volume have the BIOS boot code of core.
    const auto mbr_code = fs::bios_mbr_code();
    EXPECT_TRUE(std::equal(mbr_code.begin(), mbr_code.end(), b.begin()));
    const usize volume = usize{1} << 20U;
    EXPECT_NE(b[volume + 90], 0xCD);
    EXPECT_EQ(b[volume + 2 * 512 + 510], 0x55);
    EXPECT_EQ(b[volume + 2 * 512 + 511], 0xAA);
    std::vector<u16> parts;
    for (usize at = 0; at + 0xD0 <= b.size(); at += 512) {
        if (std::equal(b.begin() + static_cast<std::ptrdiff_t>(at), b.begin() + static_cast<std::ptrdiff_t>(at + 8),
                       "MSWIM\0\0\0")) {
            EXPECT_EQ(b[at + 0x10] & 0x08, 0x08);
            EXPECT_EQ(b[at + 0x2A], 4);
            parts.push_back(static_cast<u16>(b[at + 0x28]));
        }
    }
    EXPECT_EQ(parts, (std::vector<u16>{1, 2, 3, 4}));
}

/// Refuses a drive that is too small for FAT32 and an image that is not ISO 9660.
TEST(UsbWrite, UefiRefusals) {
    test::TestDir dir;
    const auto iso = make_boot_iso(dir);
    UsbWriteSettings settings;
    settings.mode = UsbWriteMode::uefi;
    fs::MemoryDrive tiny(u64{16} << 20);
    EXPECT_FALSE(write(iso, {{"tiny", &tiny}}, settings).ok());
    make_image(dir.path() / "raw.img", 100000);
    fs::MemoryDrive drive(u64{48} << 20);
    auto raw = write(dir.path() / "raw.img", {{"drive", &drive}}, settings);
    ASSERT_FALSE(raw.ok());
    EXPECT_NE(raw.error().message.find("as it is"), std::string::npos);
}

}  // namespace
}  // namespace dc::fs_jobs
