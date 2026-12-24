// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/path.hpp>
#include <deckcast/base/text.hpp>
#include <deckcast/base/text_format.hpp>
#include <deckcast/fs/udf_reader.hpp>
#include <deckcast/fs/virtual_disk.hpp>
#include <deckcast/fs_jobs/usb_write.hpp>

#include "image_reader.hpp"
#include "usb_plan.hpp"

#include <array>
#include <fstream>
#include <system_error>

namespace dc::fs_jobs {

namespace {

/// Tells if the first sector of the image has an MBR: the 55h AAh signature and a partition entry with a type
/// and a size.
bool has_mbr(std::ifstream& in) {
    std::array<u8, 512> mbr{};
    in.clear();
    in.seekg(0);
    in.read(reinterpret_cast<char*>(mbr.data()), static_cast<std::streamsize>(mbr.size()));
    if (in.gcount() != static_cast<std::streamsize>(mbr.size()) || mbr[510] != 0x55 || mbr[511] != 0xAA) {
        return false;
    }
    for (usize i = 0; i < 4; ++i) {
        const u8* e = &mbr[446 + 16 * i];
        const u32 sectors = u32{e[12]} | (u32{e[13]} << 8U) | (u32{e[14]} << 16U) | (u32{e[15]} << 24U);
        if (e[4] != 0 && sectors != 0) {
            return true;
        }
    }
    return false;
}

}  // namespace

/// Gives "as-is" or "uefi".
const char* usb_write_mode_name(UsbWriteMode mode) noexcept {
    return mode == UsbWriteMode::uefi ? "uefi" : "as-is";
}

/// Reads "as-is" or "uefi".
Result<UsbWriteMode> parse_usb_write_mode(std::string_view name) {
    if (name == "as-is") {
        return UsbWriteMode::as_is;
    }
    if (name == "uefi") {
        return UsbWriteMode::uefi;
    }
    return fail(ErrorCode::invalid_argument, "The USB mode must be as-is or uefi");
}

/// A hybrid image, or an image without a volume of files or without a UEFI boot file, is written as it is.
UsbWriteMode UsbImageFacts::suggested_mode() const noexcept {
    return volume && !hybrid && !efi_loader.empty() ? UsbWriteMode::uefi : UsbWriteMode::as_is;
}

/// Reads the first sector, the volume descriptors and the files.
Result<UsbImageFacts> inspect_usb_image(const std::filesystem::path& image) {
    UsbImageFacts facts;
    if (fs::detect_virtual_disk(image) != fs::VirtualDiskFormat::unknown) {
        auto disk = detail::ImageReader::open(image);
        if (!disk.ok()) {
            return disk.error();
        }
        facts.bytes = disk.value().bytes();
        facts.virtual_disk = fs::to_string(fs::detect_virtual_disk(image));
        std::array<u8, 512> mbr{};
        if (auto r = disk.value().read(0, mbr); !r.ok()) {
            return r.error();
        }
        facts.hybrid = mbr[510] == 0x55 && mbr[511] == 0xAA;
        return facts;
    }
    std::error_code error;
    facts.bytes = std::filesystem::file_size(image, error);
    if (error) {
        return fail(ErrorCode::not_found, "Cannot find the image " + path_to_utf8(image));
    }
    std::ifstream in(image, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::io, "Cannot open the image " + path_to_utf8(image));
    }
    facts.hybrid = has_mbr(in);
    if (auto sectors = fs::FileSource::open(image, 2048); sectors.ok()) {
        facts.udf = fs::has_udf(*sectors.value());
    }
    auto iso = detail::open_iso_files(image);
    if (!iso.ok()) {
        return facts;
    }
    facts.volume = true;
    facts.label = iso.value().label;
    facts.from_udf = iso.value().from_udf;
    facts.file_bytes = iso.value().file_bytes;
    facts.large_files = iso.value().large_files;
    facts.bios_loader = detail::has_bios_loader(iso.value().nodes);
    if (!facts.large_files.empty()) {
        facts.wim_parts = detail::plan_uefi(iso.value(), {}).wim_parts;
    }
    for (const auto& node : iso.value().nodes) {
        if (node.folder) {
            continue;
        }
        ++facts.files;
        const std::string upper = text::ascii_upper(node.path);
        if (facts.efi_loader.empty() && upper.rfind("EFI/BOOT/BOOT", 0) == 0 && upper.size() > 4 &&
            upper.substr(upper.size() - 4) == ".EFI") {
            facts.efi_loader = node.path;
        }
    }
    return facts;
}

/// Names the volume, the files, the size and the boot facts.
std::string describe_usb_image(const UsbImageFacts& facts) {
    std::string line;
    if (facts.volume) {
        line = facts.from_udf ? "UDF" : "ISO 9660";
        if (!facts.label.empty()) {
            line += " \"" + facts.label + "\"";
        }
        line += ", " + std::to_string(facts.files) + (facts.files == 1 ? " file, " : " files, ") +
                format_size(facts.file_bytes);
    } else if (!facts.virtual_disk.empty()) {
        line = facts.virtual_disk + " virtual disk, " + format_size(facts.bytes);
    } else {
        line = "Not an ISO 9660 or UDF image, " + format_size(facts.bytes);
    }
    if (facts.udf && !facts.from_udf) {
        line += ", UDF";
    }
    if (facts.hybrid) {
        line += ", hybrid (partition table)";
    }
    if (!facts.efi_loader.empty()) {
        line += ", UEFI boot file " + facts.efi_loader;
    }
    if (facts.bios_loader) {
        line += ", BIOS boot file bootmgr";
    }
    if (!facts.large_files.empty()) {
        line += ", " + std::to_string(facts.large_files.size()) + (facts.large_files.size() == 1 ? " file" : " files") +
                " of 4 GiB or more";
    }
    return line;
}

/// Gives one line for a removable drive.
std::string describe_removable_drive(const fs::RemovableDrive& drive) {
    std::string line = drive.device + ": " + (drive.model.empty() ? std::string("Removable drive") : drive.model) +
                       ", " + fs::drive_bus_name(drive.bus) + ", " + format_size(drive.size);
    if (!drive.volumes.empty()) {
        std::string volumes;
        for (const auto& v : drive.volumes) {
            volumes += (volumes.empty() ? "" : ", ") + v;
        }
        line += " (mounted at " + volumes + ")";
    }
    return line;
}

/// Gives one line for the result of one drive.
std::string describe_usb_drive(const UsbDriveResult& drive, bool verify) {
    if (!drive.error.empty()) {
        return drive.device + ": failed: " + drive.error;
    }
    if (drive.first_difference >= 0) {
        return drive.device + ": written, but the verify found a difference at byte " +
               std::to_string(drive.first_difference);
    }
    if (verify && drive.verified) {
        return drive.device + ": written and verified, MD5 " + drive.drive_md5;
    }
    return drive.device + ": written (" + format_size(drive.written) + ")";
}

}  // namespace dc::fs_jobs
