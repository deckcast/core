// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The check and the sync of a volume (asset storage spec, section 18.4). The store keeps the
/// volumes, their members and their channel prefixes (AssetStore::add_volume() and the functions
/// after it). check_volume() counts the present replicas of each file on the members, and
/// plan_volume_sync() makes the copy jobs that bring each file to the number of copies of the volume.

#include <deckcast/assets/copy.hpp>
#include <deckcast/assets/store.hpp>
#include <deckcast/assets/types.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <cstdint>
#include <string_view>
#include <vector>

namespace dc::assets {

/// The result of a volume check.
enum class VolumeHealth : u8 {
    complete = 0,  ///< Each file has the number of copies of the volume.
    degraded = 1,  ///< A file has fewer copies, or its copies are on members that are offline on all hosts.
    at_risk = 2,   ///< A file has no present copy on a member: only missing, changed or corrupt ones.
};

/// Gives the name of a volume health: "complete", "degraded" or "at_risk".
[[nodiscard]] std::string_view to_string(VolumeHealth health) noexcept;

/// The report of check_volume().
struct VolumeCheck {
    VolumeHealth health{VolumeHealth::complete};  ///< The result.
    int members{0};                               ///< The members of the volume.
    int needed{0};                                ///< The copies that each file needs (min_copies, or all members).
    s64 files{0};                                 ///< The files that have a replica on a member.
    s64 complete_files{0};                        ///< Files with the copies that they need.
    std::vector<FileId> degraded;                 ///< Files with fewer present copies, but at least one.
    std::vector<FileId> at_risk;                  ///< Files with no present copy, and a bad one.
    std::vector<FileId> unknown;                  ///< Files whose only copies are on members offline on all hosts.
    s64 outside_prefixes{0};                      ///< Files below no channel prefix (when the volume has prefixes).
};

/// Checks a volume: for each file that has a replica on a member, it counts the members with a
/// present replica (spec 18.4). A missing, changed or corrupt replica on a member that is offline on
/// all hosts is not counted as bad (spec 5.2): the file is unknown when it has no other copy. A
/// volume that does not exist gives not_found.
[[nodiscard]] Result<VolumeCheck> check_volume(AssetStore& store, VolumeId volume);

/// The plan of plan_volume_sync().
struct VolumeSyncPlan {
    std::vector<CopyJob> jobs;       ///< The copies to make, with the target member of each one.
    std::vector<StorageId> targets;  ///< The target member of each job, in the order of the jobs.
    std::vector<FileId> no_target;   ///< Files that need a copy but have no member that the host can write.
    std::vector<FileId> no_source;   ///< Files with no present copy to copy from.
};

/// Makes the copy jobs that bring each file of a volume to the copies that it needs (spec 18.4). The
/// targets are the members that the host mounts, that are online and writable, and that do not
/// have a present replica of the file. Disk members come first, the one with the most free space
/// first; object members come after them, because their space has no limit and their copies cost
/// more. The jobs keep the relative path of the source (spec 18.1, rule 1). Run the jobs with
/// run_copies(), or run_object_copies() when a target is an object storage.
[[nodiscard]] Result<VolumeSyncPlan> plan_volume_sync(AssetStore& store, VolumeId volume, HostId host);

}  // namespace dc::assets
