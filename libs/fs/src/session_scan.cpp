// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/fs/session_scan.hpp"

#include <algorithm>
#include <cstring>
#include <map>
#include <set>
#include <utility>

namespace dc::fs {

namespace {

/// The bytes of one block of the user data.
constexpr u64 kBlockBytes = 2048;
/// The blocks that one read of the full scan takes.
constexpr u32 kScanRun = 64;

/// Tells if a block is a primary volume descriptor: type 1, "CD001" and version 1.
bool primary_descriptor(const u8* b) {
    return b[0] == 1 && std::memcmp(b + 1, "CD001", 5) == 0 && b[6] == 1;
}

/// Opens the volume of a session start, and checks that its root folder is inside the session, so that an ISO image
/// that is a file of the disc does not count as a session.
std::optional<SessionVolume> volume_at(BlockSource& disc, u64 start, bool from_toc) {
    if (start + 17 > disc.block_count() || !has_iso9660(disc, start)) {
        return std::nullopt;
    }
    std::vector<u8> pvd(kBlockBytes);
    if (!disc.read_bytes((start + 16) * kBlockBytes, pvd).ok() || !primary_descriptor(pvd.data())) {
        return std::nullopt;
    }
    IsoOptions options;
    options.session_start = start;
    auto volume = open_iso9660(disc, options);
    if (!volume.ok()) {
        return std::nullopt;
    }
    const auto& root = volume.value().root();
    if (root.extents.empty() || root.extents.front().block < start + 16 ||
        root.extents.front().block >= disc.block_count()) {
        return std::nullopt;
    }
    SessionVolume v;
    v.start = start;
    v.blocks = volume.value().info().block_count;
    v.label = volume.value().info().label;
    v.created = volume.value().info().created;
    v.from_toc = from_toc;
    return v;
}

}  // namespace

/// Tries the starts of the TOC, the starts that the full scan finds, and the start after each volume plus the gap.
Result<std::vector<SessionVolume>> find_session_volumes(BlockSource& disc, const std::vector<u64>& toc_starts,
                                                        const SessionScanOptions& options) {
    if (disc.block_size() != kBlockBytes) {
        return fail(ErrorCode::invalid_argument, "The source of a disc must have blocks of 2048 bytes");
    }
    std::map<u64, bool> candidates;  // The start, and whether the TOC gave it.
    for (const u64 s : toc_starts) {
        candidates[s] = true;
    }
    if (options.full_scan) {
        std::vector<u8> run(usize{kScanRun} * kBlockBytes);
        for (u64 first = 0; first < disc.block_count(); first += kScanRun) {
            const auto n = static_cast<u32>(std::min<u64>(kScanRun, disc.block_count() - first));
            if (auto r = disc.read(first, n, std::span<u8>(run.data(), usize{n} * kBlockBytes)); !r.ok()) {
                return r.error();
            }
            for (u32 i = 0; i < n; ++i) {
                if (first + i >= 16 && primary_descriptor(run.data() + usize{i} * kBlockBytes)) {
                    candidates.emplace(first + i - 16, false);
                }
            }
        }
    }
    if (candidates.empty()) {
        candidates[0] = false;
    }
    std::vector<SessionVolume> out;
    std::set<u64> tried;
    while (!candidates.empty()) {
        const auto [start, from_toc] = *candidates.begin();
        candidates.erase(candidates.begin());
        if (!tried.insert(start).second) {
            continue;
        }
        auto v = volume_at(disc, start, from_toc);
        if (!v) {
            continue;
        }
        // The volume space size of a later session counts from the start of the disc.
        const u64 end = v->blocks > start ? v->blocks : start + v->blocks;
        if (end + kSessionGap < disc.block_count() && !tried.count(end + kSessionGap)) {
            candidates.emplace(end + kSessionGap, false);
        }
        out.push_back(std::move(*v));
    }
    std::sort(out.begin(), out.end(), [](const SessionVolume& x, const SessionVolume& y) { return x.start < y.start; });
    for (usize i = 0; i < out.size(); ++i) {
        out[i].session = static_cast<int>(i + 1);
    }
    return out;
}

/// Walks the last volume, then each earlier one from the newest, and keeps the files that the last one does not have
/// with the same first block and size.
Result<std::vector<RecoveredFile>> earlier_session_files(BlockSource& disc, const std::vector<SessionVolume>& volumes,
                                                         const IsoOptions& options) {
    std::vector<RecoveredFile> out;
    if (volumes.size() < 2) {
        return out;
    }
    /// Opens the volume of a session with the options.
    const auto open = [&](const SessionVolume& v) {
        IsoOptions o = options;
        o.session_start = v.start;
        return open_iso9660(disc, o);
    };
    auto last = open(volumes.back());
    if (!last.ok()) {
        return last.error();
    }
    std::map<std::string, std::pair<u64, u64>> current;  // The path, the first block and the size.
    if (auto walked = last.value().walk([&](const std::string& path, const Entry& e) {
            if (!e.folder && e.link.empty()) {
                current[path] = {e.extents.empty() ? 0 : e.extents.front().block, e.size};
            }
            return true;
        });
        !walked.ok()) {
        return walked.error();
    }
    std::set<std::pair<u64, u64>> reported;  // The first block and the size of each file in the list.
    for (usize i = volumes.size() - 1; i-- > 0;) {
        auto volume = open(volumes[i]);
        if (!volume.ok()) {
            continue;  // A damaged earlier session does not stop the others.
        }
        (void)volume.value().walk([&](const std::string& path, const Entry& e) {
            if (e.folder || !e.link.empty() || e.size == 0 || e.extents.empty() || out.size() >= 1'000'000) {
                return true;
            }
            const std::pair<u64, u64> data{e.extents.front().block, e.size};
            const auto it = current.find(path);
            if ((it != current.end() && it->second == data) || !reported.insert(data).second) {
                return true;
            }
            RecoveredFile item;
            item.entry = e;
            item.entry.extents.clear();
            for (const auto& x : e.extents) {
                item.entry.extents.push_back({x.block * kBlockBytes, x.length});
            }
            item.path = path;
            item.kind = RecoveredKind::earlier_session;
            item.confidence = Confidence::high;
            item.session = volumes[i].session;
            item.replaced = it != current.end();
            out.push_back(std::move(item));
            return true;
        });
    }
    std::sort(out.begin(), out.end(), [](const RecoveredFile& x, const RecoveredFile& y) {
        return x.session != y.session ? x.session < y.session : x.path < y.path;
    });
    return out;
}

}  // namespace dc::fs
