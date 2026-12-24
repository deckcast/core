// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/text.hpp>
#include <deckcast/fs/iso9660.hpp>
#include <deckcast/fs/udf_reader.hpp>
#include <deckcast/fs/wim_split.hpp>

#include "usb_plan.hpp"

#include <algorithm>
#include <span>
#include <string_view>

namespace dc::fs_jobs::detail {

namespace {

/// The bytes of a sector of an ISO 9660 volume.
constexpr u32 kIsoBlock = 2048;

/// Walks a volume and makes a FAT node with a reader for each entry.
Result<void> collect_nodes(fs::Volume* v, IsoFiles& out) {
    return v->walk([&out, v](const std::string& path, const fs::Entry& entry) {
        fs::FatNode node;
        node.path = path.size() > 1 && path.front() == '/' ? path.substr(1) : path;
        node.folder = entry.folder;
        node.size = entry.folder ? 0 : entry.size;
        node.modified = entry.modified;
        if (!entry.folder) {
            out.file_bytes += entry.size;
            if (entry.size >= (1ULL << 32U)) {
                out.large_files.push_back(node.path);
            }
            node.read = [v, entry](u64 offset, std::span<u8> data) -> Result<void> {
                auto got = v->read(entry, offset, data);
                if (!got.ok()) {
                    return got.error();
                }
                if (got.value() != data.size()) {
                    return fail(ErrorCode::io, "The image ends inside " + entry.name);
                }
                return {};
            };
        }
        out.nodes.push_back(std::move(node));
        return true;
    });
}

/// Tells if a path is sources/install.wim, the Windows image of a Windows ISO.
bool is_install_wim(std::string_view path) {
    return text::same_name_ascii(path, "sources/install.wim");
}

/// Splits sources/install.wim into sources/install.swm, install2.swm, ... and gives the other files with the parts
/// in its place. It fails with the error of split_wim().
Result<std::vector<fs::FatNode>> nodes_with_split_wim(const IsoFiles& iso, u64 max_part, usize& parts) {
    std::vector<fs::FatNode> out;
    for (const auto& n : iso.nodes) {
        if (n.folder || !is_install_wim(n.path)) {
            out.push_back(n);
            continue;
        }
        fs::WimSplitOptions options;
        options.max_part_bytes = max_part;
        auto split = fs::split_wim(n.size, n.read, "install", options);
        if (!split.ok()) {
            return split.error();
        }
        const std::string folder = n.path.substr(0, n.path.size() - std::string_view("install.wim").size());
        for (auto& part : split.value()) {
            fs::FatNode node;
            node.path = folder + part.name;
            node.size = part.size;
            node.modified = n.modified;
            node.read = std::move(part.read);
            out.push_back(std::move(node));
        }
        parts = split.value().size();
    }
    return out;
}

}  // namespace

/// Opens the files of an image: from UDF when the image has UDF (a Windows ISO keeps its files only there), else
/// from ISO 9660.
Result<IsoFiles> open_iso_files(const std::filesystem::path& image) {
    IsoFiles out;
    auto source = fs::FileSource::open(image, kIsoBlock);
    if (!source.ok()) {
        return source.error();
    }
    out.source = std::move(source).value();
    if (fs::has_udf(*out.source)) {
        auto udf = fs::open_udf(*out.source);
        if (udf.ok()) {
            out.label = udf.value().info().label;
            out.volume = std::make_unique<fs::UdfVolume>(std::move(udf).value());
            out.from_udf = true;
            if (auto walked = collect_nodes(out.volume.get(), out); !walked.ok()) {
                return walked.error();
            }
            return out;
        }
    }
    auto volume = fs::open_iso9660(*out.source);
    if (!volume.ok()) {
        return volume.error();
    }
    out.label = volume.value().info().label;
    out.volume = std::make_unique<fs::IsoVolume>(std::move(volume).value());
    if (auto walked = collect_nodes(out.volume.get(), out); !walked.ok()) {
        return walked.error();
    }
    return out;
}

/// Gives the files and folders of the FAT32 boot partition of a drive with two partitions. For a Windows ISO
/// (with sources/boot.wim), it is all except the files in sources, and sources/boot.wim, so that Windows Setup
/// takes install.wim from the NTFS partition. For other ISOs, it is all except the files of 4 GiB or more.
std::vector<const fs::FatNode*> boot_nodes(const IsoFiles& iso) {
    const bool windows = std::any_of(iso.nodes.begin(), iso.nodes.end(), [](const fs::FatNode& n) {
        return text::same_name_ascii(n.path, "sources/boot.wim");
    });
    std::vector<const fs::FatNode*> out;
    for (const auto& n : iso.nodes) {
        const bool in_sources =
            n.path.size() > 8 && text::same_name_ascii(std::string_view(n.path).substr(0, 8), "sources/");
        if (windows && in_sources && !n.folder && !text::same_name_ascii(n.path, "sources/boot.wim")) {
            continue;
        }
        if (!n.folder && n.size >= (1ULL << 32U)) {
            continue;
        }
        out.push_back(&n);
    }
    return out;
}

/// Tells if the files have bootmgr (the Windows boot manager) in the root folder. The BIOS boot code of dc_fs starts
/// it, so a drive with these files boots with BIOS too.
bool has_bios_loader(const std::vector<fs::FatNode>& nodes) {
    return std::any_of(nodes.begin(), nodes.end(), [](const fs::FatNode& n) {
        return !n.folder && n.size > 0 && text::same_name_ascii(n.path, "bootmgr");
    });
}

/// Chooses the files of the UEFI drives. An ISO without files of 4 GiB or more gets one FAT32 partition. When the
/// only such file is sources/install.wim, or when split_wim is set and the ISO has sources/install.wim, it is split
/// into parts on the one FAT32 partition, as Windows Setup reads them. Other ISOs with such files, an install.wim
/// that cannot be split (solid resources), and ntfs give the NTFS layout.
UefiPlan plan_uefi(const IsoFiles& iso, const UsbWriteSettings& settings) {
    UefiPlan plan;
    const bool has_wim = std::any_of(iso.nodes.begin(), iso.nodes.end(),
                                     [](const fs::FatNode& n) { return !n.folder && is_install_wim(n.path); });
    const bool only_wim =
        !iso.large_files.empty() && std::all_of(iso.large_files.begin(), iso.large_files.end(),
                                                [](const std::string& p) { return is_install_wim(p); });
    if (!settings.ntfs && has_wim && (only_wim || settings.split_wim)) {
        auto split = nodes_with_split_wim(iso, settings.wim_part_bytes, plan.wim_parts);
        if (split.ok()) {
            plan.files = std::move(split).value();
            return plan;
        }
        plan.wim_parts = 0;
    }
    plan.ntfs = settings.ntfs || !iso.large_files.empty();
    if (!plan.ntfs) {
        plan.files = iso.nodes;
    }
    return plan;
}

}  // namespace dc::fs_jobs::detail
