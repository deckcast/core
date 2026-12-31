// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs_jobs/image_browse.hpp>

#include "browse_volumes.hpp"

#include <deckcast/base/cancel.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/formats/akai_sample.hpp>
#include <deckcast/formats/sp12.hpp>
#include <deckcast/fs/akai.hpp>
#include <deckcast/fs/amiga.hpp>
#include <deckcast/fs/apple2.hpp>
#include <deckcast/fs/archive.hpp>
#include <deckcast/fs/cpm.hpp>

#include <algorithm>
#include <fstream>
#include <system_error>
#include <utility>

namespace dc::fs_jobs {

namespace {

/// Makes the browser entry of a file system entry.
BrowseEntry to_browse_entry(const fs::Entry& e) {
    BrowseEntry b;
    b.name = e.name;
    b.folder = e.folder;
    b.hidden = e.hidden;
    b.size = e.folder ? 0 : e.size;
    b.modified = e.modified;
    b.link = e.link;
    b.mode = e.mode;
    return b;
}

/// Orders entries: folders first, then by name.
bool entry_before(const fs::Entry& a, const fs::Entry& b) {
    if (a.folder != b.folder) {
        return a.folder;
    }
    return a.name < b.name;
}

}  // namespace

/// Gives the name of a file system.
const char* to_string(BrowseFileSystem file_system) noexcept {
    switch (file_system) {
        case BrowseFileSystem::iso9660: return "ISO 9660";
        case BrowseFileSystem::joliet: return "Joliet";
        case BrowseFileSystem::rock_ridge: return "Rock Ridge";
        case BrowseFileSystem::udf: return "UDF";
        case BrowseFileSystem::hfs: return "HFS";
        case BrowseFileSystem::hfsplus: return "HFS+";
        case BrowseFileSystem::logical: return "EnCase logical evidence";
        case BrowseFileSystem::fat12: return "FAT12";
        case BrowseFileSystem::fat16: return "FAT16";
        case BrowseFileSystem::fat32: return "FAT32";
        case BrowseFileSystem::ntfs: return "NTFS";
        case BrowseFileSystem::exfat: return "exFAT";
        case BrowseFileSystem::ensoniq: return "Ensoniq";
        case BrowseFileSystem::d64: return "Commodore 1541";
        case BrowseFileSystem::emu_e4: return "E-mu E4";
        case BrowseFileSystem::akai: return "Akai";
        case BrowseFileSystem::cpm: return "CP/M";
        case BrowseFileSystem::amiga: return "Amiga";
        case BrowseFileSystem::apple2: return "Apple II";
        case BrowseFileSystem::adfs: return "Acorn ADFS";
        case BrowseFileSystem::qdos: return "Fairlight CMI";
        case BrowseFileSystem::cmi_voice: return "Fairlight CMI voice";
        case BrowseFileSystem::sp12: return "E-mu SP-12";
        case BrowseFileSystem::archive: return "Archive";
        case BrowseFileSystem::iso1999: return "ISO 9660:1999";
        case BrowseFileSystem::opera: return "3DO Opera";
        case BrowseFileSystem::xdvdfs: return "Xbox XDVDFS";
        case BrowseFileSystem::nintendo: return "GameCube";
        case BrowseFileSystem::wii: return "Wii partitions";
        case BrowseFileSystem::wii_u: return "Wii U partitions";
        case BrowseFileSystem::tracks: return "Tracks";
    }
    return "ISO 9660";
}

/// Joins the name of the file system, its detail and the sector of its descriptor.
std::string describe_volume(const BrowseVolume& volume) {
    std::string text = to_string(volume.file_system);
    if (!volume.detail.empty()) {
        text += ", " + volume.detail;
    }
    if (volume.descriptor != 0) {
        text += ", descriptor in sector " + std::to_string(volume.descriptor);
    }
    return text;
}

/// Replaces the parts of a name that are not safe in a path.
std::string safe_file_name(std::string_view name) {
    if (name.empty() || name == "." || name == "..") {
        return "_";
    }
    std::string out(name);
    for (char& c : out) {
        const auto u = static_cast<unsigned char>(c);
        if (u < 0x20 || c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' ||
            c == '|') {
            c = '_';
        }
    }
    return out;
}

/// Makes an empty browser.
ImageBrowser::ImageBrowser() = default;

/// Closes the volume, then the source, then the image.
ImageBrowser::~ImageBrowser() {
    volume_.reset();
    part_.reset();
    source_.reset();
    image_.reset();
}

/// Finds the entry of a path: "/" gives the root folder.
Result<fs::Entry> ImageBrowser::find(std::string_view path) {
    const auto parts = detail::split_path(path);
    fs::Entry at = volume_->root();
    for (const auto& part : parts) {
        if (!at.folder) {
            return fail(ErrorCode::not_found, std::string(path) + " is not in the image");
        }
        auto items = list_entry(at);
        if (!items.ok()) {
            return items.error();
        }
        const auto it = std::find_if(items.value().begin(), items.value().end(),
                                     [&part](const fs::Entry& e) { return e.name == part; });
        if (it == items.value().end()) {
            return fail(ErrorCode::not_found, std::string(path) + " is not in the image");
        }
        at = *it;
    }
    return at;
}

/// Lists a folder entry through the open volume.
Result<std::vector<fs::Entry>> ImageBrowser::list_entry(const fs::Entry& folder) {
    return volume_->list(folder);
}

/// Reads a file entry through the open volume.
Result<usize> ImageBrowser::read_entry(const fs::Entry& file, u64 offset, std::span<u8> out) {
    return volume_->read(file, offset, out);
}

/// Lists a folder, folders first.
Result<std::vector<BrowseEntry>> ImageBrowser::list(std::string_view path) {
    auto folder = find(path);
    if (!folder.ok()) {
        return folder.error();
    }
    if (!folder.value().folder) {
        return fail(ErrorCode::invalid_argument, std::string(path) + " is a file, not a folder");
    }
    auto items = list_entry(folder.value());
    if (!items.ok()) {
        return items.error();
    }
    std::sort(items.value().begin(), items.value().end(), entry_before);
    std::vector<BrowseEntry> out;
    out.reserve(items.value().size());
    for (const auto& e : items.value()) {
        out.push_back(to_browse_entry(e));
    }
    return out;
}

/// Gives the entry of a path.
Result<BrowseEntry> ImageBrowser::stat(std::string_view path) {
    auto e = find(path);
    if (!e.ok()) {
        return e.error();
    }
    return to_browse_entry(e.value());
}

/// Reads bytes of a file.
Result<usize> ImageBrowser::read(std::string_view path, u64 offset, std::span<u8> out) {
    auto e = find(path);
    if (!e.ok()) {
        return e.error();
    }
    if (e.value().folder) {
        return fail(ErrorCode::invalid_argument, std::string(path) + " is a folder");
    }
    return read_entry(e.value(), offset, out);
}

/// Writes a file or a folder tree into a folder.
Result<ExtractReport> ImageBrowser::extract(std::string_view path, const std::filesystem::path& to,
                                            const ExtractProgress& progress, const std::atomic<bool>* cancel) {
    auto top = find(path);
    if (!top.ok()) {
        return top.error();
    }
    // The work: each entry with its path in the image and its path below "to".
    struct Item {
        fs::Entry entry;
        std::string image_path;
        std::filesystem::path out;
    };
    const auto parts = detail::split_path(path);
    const std::string top_name = parts.empty() ? std::string() : parts.back();
    std::vector<Item> items;
    ExtractReport report;
    u64 total = 0;
    // The root folder writes its contents into "to"; another entry writes itself into "to".
    const auto top_out = parts.empty() ? to : to / path_from_utf8(safe_file_name(top_name));
    std::vector<Item> stack{{top.value(), parts.empty() ? std::string("/") : std::string(path), top_out}};
    while (!stack.empty()) {
        auto item = std::move(stack.back());
        stack.pop_back();
        if (item.entry.folder) {
            auto children = list_entry(item.entry);
            if (!children.ok()) {
                report.failed.push_back(item.image_path + ": " + children.error().message);
            } else {
                std::sort(children.value().begin(), children.value().end(), entry_before);
                for (auto it = children.value().rbegin(); it != children.value().rend(); ++it) {
                    const auto base = item.image_path == "/" ? std::string() : item.image_path;
                    stack.push_back({*it, base + "/" + it->name, item.out / path_from_utf8(safe_file_name(it->name))});
                }
            }
        } else if (item.entry.link.empty()) {
            total += item.entry.size;
        }
        items.push_back(std::move(item));
    }

    std::vector<u8> buffer(detail::kExtractChunk);
    u64 done = 0;
    std::error_code ec;
    for (const auto& item : items) {
        if (is_cancelled(cancel)) {
            return fail(ErrorCode::conflict, "The extract was cancelled");
        }
        if (item.entry.folder) {
            std::filesystem::create_directories(item.out, ec);
            if (ec) {
                return fail(ErrorCode::io, "Cannot make the folder " + path_to_utf8(item.out) + ": " + ec.message());
            }
            ++report.folders;
            continue;
        }
        std::filesystem::create_directories(item.out.parent_path(), ec);
        std::ofstream file(item.out, std::ios::binary | std::ios::trunc);
        if (!file) {
            return fail(ErrorCode::io, "Cannot write " + path_to_utf8(item.out));
        }
        if (!item.entry.link.empty()) {
            file << item.entry.link;
            ++report.links;
            continue;
        }
        if (progress) {
            progress(done, total, item.image_path);
        }
        bool failed = false;
        for (u64 at = 0; at < item.entry.size;) {
            if (is_cancelled(cancel)) {
                file.close();
                std::filesystem::remove(item.out, ec);
                return fail(ErrorCode::conflict, "The extract was cancelled");
            }
            auto n = read_entry(item.entry, at, buffer);
            if (!n.ok() || n.value() == 0) {
                report.failed.push_back(item.image_path + ": " +
                                        (n.ok() ? std::string("the file ends before its size") : n.error().message));
                failed = true;
                break;
            }
            file.write(reinterpret_cast<const char*>(buffer.data()), static_cast<std::streamsize>(n.value()));
            if (!file) {
                return fail(ErrorCode::io, "Cannot write " + path_to_utf8(item.out));
            }
            at += n.value();
            done += n.value();
            report.bytes += n.value();
            if (progress) {
                progress(done, total, item.image_path);
            }
        }
        if (!failed) {
            ++report.files;
        }
    }
    if (progress) {
        progress(total, total, {});
    }
    return report;
}

}  // namespace dc::fs_jobs
