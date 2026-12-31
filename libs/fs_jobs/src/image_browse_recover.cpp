// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs_jobs/image_browse.hpp>

#include "browse_volumes.hpp"

#include <deckcast/base/cancel.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/exfat_reader.hpp>
#include <deckcast/fs/fat_reader.hpp>
#include <deckcast/fs/ntfs_reader.hpp>
#include <deckcast/fs/session_scan.hpp>

#include <algorithm>
#include <fstream>
#include <optional>
#include <system_error>
#include <utility>

namespace dc::fs_jobs {

namespace {

/// Tells if a file system is a folder tree of an ISO 9660 volume.
bool is_iso_tree(BrowseFileSystem file_system) noexcept {
    return file_system == BrowseFileSystem::iso9660 || file_system == BrowseFileSystem::joliet ||
           file_system == BrowseFileSystem::rock_ridge || file_system == BrowseFileSystem::iso1999;
}

/// Gives the deleted files of a FAT, exFAT or NTFS volume, or nothing for other file systems.
std::optional<Result<std::vector<fs::RecoveredFile>>> deleted_files(fs::Volume& volume) {
    if (auto* fat = dynamic_cast<fs::FatVolume*>(&volume)) {
        return fat->deleted();
    }
    if (auto* exfat = dynamic_cast<fs::ExfatVolume*>(&volume)) {
        return exfat->deleted();
    }
    if (auto* ntfs = dynamic_cast<fs::NtfsVolume*>(&volume)) {
        return ntfs->deleted();
    }
    return std::nullopt;
}

/// Gives the free space of the volume, or nothing for a file system without a map of its free space.
std::optional<Result<std::vector<fs::Extent>>> free_space(fs::Volume& volume) {
    auto space = volume.free_space();
    if (!space.ok() && space.error().code == ErrorCode::unsupported) {
        return std::nullopt;
    }
    return space;
}

/// Gives the parts of byte ranges that are inside the free ranges. Both lists are sorted and do not overlap.
std::vector<fs::Extent> inside_free(const std::vector<fs::Extent>& ranges, const std::vector<fs::Extent>& free) {
    std::vector<fs::Extent> out;
    usize j = 0;
    for (const auto& r : ranges) {
        const u64 end = r.block + r.length;
        while (j < free.size() && free[j].block + free[j].length <= r.block) {
            ++j;
        }
        for (usize k = j; k < free.size() && free[k].block < end; ++k) {
            const u64 from = std::max(r.block, free[k].block);
            const u64 to = std::min(end, free[k].block + free[k].length);
            if (to > from) {
                out.push_back({from, to - from});
            }
        }
    }
    return out;
}

/// Sorts byte ranges and joins the ranges that touch or overlap.
void join_ranges(std::vector<fs::Extent>& ranges) {
    std::sort(ranges.begin(), ranges.end(), [](const fs::Extent& a, const fs::Extent& b) { return a.block < b.block; });
    std::vector<fs::Extent> out;
    for (const auto& r : ranges) {
        if (!out.empty() && r.block <= out.back().block + out.back().length) {
            out.back().length = std::max(out.back().length, r.block + r.length - out.back().block);
        } else if (r.length != 0) {
            out.push_back(r);
        }
    }
    ranges = std::move(out);
}

/// Moves the byte offsets of a plan from the volume to the disk.
fs::ErasePlan on_disk(fs::ErasePlan plan, u64 offset) {
    for (auto& r : plan.data) {
        r.block += offset;
    }
    for (auto& p : plan.remove) {
        p.offset += offset;
    }
    return plan;
}
}  // namespace

namespace {

/// Gives the folder of the extract for a recovered file: "Session N", "Lost files" or "Deleted files".
std::string recovered_folder(const fs::RecoveredFile& f) {
    switch (f.kind) {
        case fs::RecoveredKind::earlier_session: return "Session " + std::to_string(f.session);
        case fs::RecoveredKind::lost: return "Lost files";
        case fs::RecoveredKind::deleted: break;
    }
    return "Deleted files";
}

/// Gives the entry of the list for a recovered file.
RecoveredEntry to_recovered_entry(const fs::RecoveredFile& f) {
    RecoveredEntry e;
    e.path = f.path;
    e.folder = f.entry.folder;
    e.size = f.entry.size;
    e.modified = f.entry.modified;
    e.kind = f.kind;
    e.confidence = f.confidence;
    e.name_guessed = f.name_guessed;
    e.session = f.session;
    e.replaced = f.replaced;
    e.offset = f.entry.extents.empty() ? 0 : f.entry.extents.front().block;
    return e;
}

/// Gives a path that does not exist yet: the path, or the path with " (2)", " (3)" and more before the extension.
std::filesystem::path free_path(const std::filesystem::path& path) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        return path;
    }
    const auto stem = path_to_utf8(path.stem());
    const auto ext = path_to_utf8(path.extension());
    for (int n = 2;; ++n) {
        auto other = path.parent_path() / path_from_utf8(stem + " (" + std::to_string(n) + ")" + ext);
        if (!std::filesystem::exists(other, ec)) {
            return other;
        }
    }
}

}  // namespace

/// Runs the deleted-file scan of the volume, the search for lost files in its free space, and the session scan of
/// the disc, as the options ask.
Result<RecoverReport> ImageBrowser::find_recoverable(const RecoverScan& scan, const std::atomic<bool>* cancel) {
    recovered_.clear();
    recovered_source_ = nullptr;
    RecoverReport report;
    std::vector<fs::RecoveredFile> items;  // Kept in the browser only when all scans end.
    const auto stopped = [&] { return is_cancelled(cancel); };
    fs::BlockSource* source = part_ ? part_.get() : source_.get();
    const std::string name = to_string(info_.file_system);
    if (scan.deleted) {
        auto found = deleted_files(*volume_);
        if (!found) {
            report.skipped.push_back("Deleted files: they can be found on FAT, exFAT and NTFS, not on " + name);
        } else if (!found->ok()) {
            return found->error();
        } else {
            for (auto& f : found->value()) {
                items.push_back(std::move(f));
            }
        }
    }
    if (stopped()) {
        return fail(ErrorCode::conflict, "The scan was cancelled");
    }
    if (scan.lost) {
        auto space = free_space(*volume_);
        if (!space) {
            report.skipped.push_back("Lost files: the free space can be searched on FAT, exFAT and NTFS, not on " +
                                     name);
        } else if (!space->ok()) {
            return space->error();
        } else {
            auto found = fs::find_lost_files(*source, space->value());
            if (!found.ok()) {
                return found.error();
            }
            for (auto& f : found.value()) {
                items.push_back(std::move(f));
            }
        }
    }
    if (stopped()) {
        return fail(ErrorCode::conflict, "The scan was cancelled");
    }
    if (scan.sessions) {
        if (!is_iso_tree(info_.file_system) || !source_ || source_->block_size() != fs::kUserSectorBytes) {
            report.skipped.push_back("Earlier sessions: they can be read on ISO 9660 discs, not on " + name);
        } else {
            fs::SessionScanOptions options;
            options.full_scan = scan.full_scan;
            auto volumes = fs::find_session_volumes(*source_, session_starts_, options);
            if (!volumes.ok()) {
                return volumes.error();
            }
            report.sessions = static_cast<int>(volumes.value().size());
            auto found = fs::earlier_session_files(*source_, volumes.value());
            if (!found.ok()) {
                return found.error();
            }
            for (auto& f : found.value()) {
                items.push_back(std::move(f));
            }
            source = source_.get();
        }
    }
    recovered_ = std::move(items);
    recovered_source_ = source;
    report.entries.reserve(recovered_.size());
    for (const auto& f : recovered_) {
        report.entries.push_back(to_recovered_entry(f));
    }
    return report;
}

/// Reads a recovered file through its extents.
Result<usize> ImageBrowser::read_recovered(usize index, u64 offset, std::span<u8> out) {
    if (index >= recovered_.size() || recovered_source_ == nullptr) {
        return fail(ErrorCode::invalid_argument, "No recovered file has this number");
    }
    return fs::read_recovered(*recovered_source_, recovered_[index], offset, out);
}

/// A whole disk, or a plain disk image file, with FAT, exFAT or NTFS open.
bool ImageBrowser::can_erase() const noexcept {
    switch (info_.file_system) {
        case BrowseFileSystem::fat12:
        case BrowseFileSystem::fat16:
        case BrowseFileSystem::fat32:
        case BrowseFileSystem::exfat:
        case BrowseFileSystem::ntfs: return plain_disk_ && volume_ != nullptr;
        default: return false;
    }
}

/// The offset of the open partition in the table, or 0 for a volume on the whole disk.
u64 ImageBrowser::volume_offset() const noexcept {
    if (!part_) {
        return 0;
    }
    for (const auto& p : info_.partitions) {
        if (p.number == info_.partition) {
            return p.offset;
        }
    }
    return 0;
}

/// The blocks of the open partition, or of the whole source.
u64 ImageBrowser::volume_bytes() const noexcept {
    const fs::BlockSource* own = part_ ? part_.get() : source_.get();
    return own == nullptr ? 0 : own->block_count() * own->block_size();
}

/// Lets the file system make the plan, and moves it to the disk.
Result<fs::ErasePlan> ImageBrowser::plan_erase(const std::vector<std::string>& paths) {
    if (!can_erase()) {
        return fail(ErrorCode::unsupported,
                    "Files can be erased only on FAT, exFAT and NTFS of a USB drive, a memory "
                    "card or a raw disk image, not on " +
                        std::string(to_string(info_.file_system)) + " here");
    }
    auto plan = volume_->erase_plan(paths);
    if (!plan.ok()) {
        return plan.error();
    }
    return on_disk(std::move(plan.value()), volume_offset());
}

/// Takes the byte ranges of the recovered files that are still free: a cluster that a live file uses again is never
/// in the plan.
Result<fs::ErasePlan> ImageBrowser::plan_recovered_erase(const std::vector<usize>& indexes) {
    fs::BlockSource* own = part_ ? part_.get() : source_.get();
    if (!can_erase() || recovered_source_ != own) {
        return fail(ErrorCode::unsupported,
                    "Deleted and lost files can be written over only on FAT, exFAT and NTFS of a USB "
                    "drive, a memory card or a raw disk image");
    }
    auto space = volume_->free_space();
    if (!space.ok()) {
        return space.error();
    }
    fs::ErasePlan plan;
    for (const usize index : indexes) {
        if (index >= recovered_.size()) {
            return fail(ErrorCode::invalid_argument, "No recovered file has this number");
        }
        const auto& item = recovered_[index];
        if (item.entry.folder) {
            ++plan.folders;
        } else {
            ++plan.files;
            plan.bytes += item.entry.size;
        }
        if (item.entry.extents.empty()) {
            if (!item.entry.data.empty()) {
                plan.kept.push_back(item.path + ": the data is in its record");
            }
            continue;
        }
        std::vector<fs::Extent> ranges = item.entry.extents;
        join_ranges(ranges);
        u64 want = 0;
        for (const auto& r : ranges) {
            want += r.length;
        }
        auto free = inside_free(ranges, space.value());
        u64 got = 0;
        for (const auto& r : free) {
            got += r.length;
            plan.data.push_back(r);
        }
        if (got < want) {
            plan.kept.push_back(item.path + ": other files use some of its clusters now");
        }
    }
    join_ranges(plan.data);
    return on_disk(std::move(plan), volume_offset());
}

/// Takes all free clusters of the volume.
Result<fs::ErasePlan> ImageBrowser::plan_free_space_erase() {
    if (!can_erase()) {
        return fail(ErrorCode::unsupported,
                    "The free space can be written over only on FAT, exFAT and NTFS of a USB drive, a "
                    "memory card or a raw disk image");
    }
    auto space = volume_->free_space();
    if (!space.ok()) {
        return space.error();
    }
    fs::ErasePlan plan;
    plan.data = std::move(space.value());
    return on_disk(std::move(plan), volume_offset());
}

/// Writes each selected recovered file below the folder of its kind.
Result<ExtractReport> ImageBrowser::extract_recovered(const std::vector<usize>& indexes,
                                                      const std::filesystem::path& to, const ExtractProgress& progress,
                                                      const std::atomic<bool>* cancel) {
    ExtractReport report;
    u64 total = 0;
    for (const usize i : indexes) {
        if (i >= recovered_.size()) {
            return fail(ErrorCode::invalid_argument, "No recovered file has this number");
        }
        if (!recovered_[i].entry.folder) {
            total += recovered_[i].entry.size;
        }
    }
    std::vector<u8> buffer(detail::kExtractChunk);
    u64 done = 0;
    std::error_code ec;
    for (const usize i : indexes) {
        const auto& f = recovered_[i];
        if (f.entry.folder) {
            continue;
        }
        if (is_cancelled(cancel)) {
            return fail(ErrorCode::conflict, "The extract was cancelled");
        }
        std::filesystem::path out = to / path_from_utf8(recovered_folder(f));
        for (const auto& part : detail::split_path(f.path)) {
            out /= path_from_utf8(safe_file_name(part));
        }
        std::filesystem::create_directories(out.parent_path(), ec);
        if (ec) {
            return fail(ErrorCode::io,
                        "Cannot make the folder " + path_to_utf8(out.parent_path()) + ": " + ec.message());
        }
        out = free_path(out);
        std::ofstream file(out, std::ios::binary | std::ios::trunc);
        if (!file) {
            return fail(ErrorCode::io, "Cannot write " + path_to_utf8(out));
        }
        if (progress) {
            progress(done, total, f.path);
        }
        bool failed = false;
        for (u64 at = 0; at < f.entry.size;) {
            if (is_cancelled(cancel)) {
                file.close();
                std::filesystem::remove(out, ec);
                return fail(ErrorCode::conflict, "The extract was cancelled");
            }
            auto n = read_recovered(i, at, buffer);
            if (!n.ok() || n.value() == 0) {
                report.failed.push_back(f.path + ": " +
                                        (n.ok() ? std::string("the file ends before its size") : n.error().message));
                failed = true;
                break;
            }
            file.write(reinterpret_cast<const char*>(buffer.data()), static_cast<std::streamsize>(n.value()));
            if (!file) {
                return fail(ErrorCode::io, "Cannot write " + path_to_utf8(out));
            }
            at += n.value();
            done += n.value();
            report.bytes += n.value();
            if (progress) {
                progress(done, total, f.path);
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
