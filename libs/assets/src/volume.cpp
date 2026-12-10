// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/assets/volume.hpp"

#include <deckcast/base/path.hpp>

#include <algorithm>
#include <filesystem>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <system_error>

#include "util.hpp"

namespace dc::assets {

namespace {

using db::Value;

/// The replicas of one file on the members of a volume.
struct FileCopies {
    std::string rel_path;         ///< The path of the first replica, for the channel prefixes.
    std::int64_t size{0};         ///< The size of the file.
    std::set<StorageId> present;  ///< Members with a present replica.
    std::set<StorageId> planned;  ///< Members with a pending or copying replica.
    int bad{0};                   ///< Missing, changed or corrupt replicas on members that a host sees.
    int unknown{0};               ///< Bad replicas on members that are offline on all hosts.
};

/// The members of a volume and the replicas of its files.
struct VolumeState {
    Volume volume;                       ///< The volume.
    std::vector<Storage> members;        ///< Its members.
    std::set<StorageId> offline;         ///< Members that are offline on all hosts.
    std::map<FileId, FileCopies> files;  ///< The files, by ID.
    int needed{0};                       ///< The copies that each file needs.
};

/// Tells if a member has an online mount on at least one host.
Result<bool> online_somewhere(AssetStore& store, StorageId storage) {
    auto mounts = store.storage_mounts(storage);
    if (!mounts) {
        return mounts.error();
    }
    return std::any_of(mounts.value().begin(), mounts.value().end(),
                       [](const Mount& m) { return m.enabled && m.state == MountState::online; });
}

/// Reads the volume, its members and the replicas of its files.
Result<VolumeState> read_volume_state(AssetStore& store, VolumeId volume) {
    auto found = store.find_volume(volume);
    if (!found) {
        return found.error();
    }
    if (!found.value()) {
        return Error{ErrorCode::not_found, "The volume does not exist."};
    }
    VolumeState state;
    state.volume = *found.value();
    auto members = store.volume_members(volume);
    if (!members) {
        return members.error();
    }
    state.members = std::move(members).value();
    for (const auto& m : state.members) {
        auto online = online_somewhere(store, m.id);
        if (!online) {
            return online.error();
        }
        if (!online.value()) {
            state.offline.insert(m.id);
        }
    }
    const int count = static_cast<int>(state.members.size());
    state.needed = state.volume.min_copies == 0 ? count : std::min(state.volume.min_copies, count);
    auto rows = store.connection().query(
        "SELECT r.file_id, r.storage_id, r.state, r.rel_path, f.file_size FROM asset_replica r "
        "JOIN asset_volume_member m ON m.storage_id = r.storage_id JOIN asset_file f ON f.id = r.file_id "
        "WHERE m.volume_id = ? ORDER BY r.file_id, r.storage_id",
        {volume});
    if (!rows) {
        return rows.error();
    }
    for (const auto& row : rows.value().rows) {
        const FileId file = detail::as_int(row[0]);
        const StorageId storage = detail::as_int(row[1]);
        const auto replica_state = static_cast<ReplicaState>(detail::as_int(row[2]));
        FileCopies& copies = state.files[file];
        if (copies.rel_path.empty()) {
            copies.rel_path = detail::as_text(row[3]);
            copies.size = detail::as_int(row[4]);
        }
        switch (replica_state) {
            case ReplicaState::present: copies.present.insert(storage); break;
            case ReplicaState::pending:
            case ReplicaState::copying: copies.planned.insert(storage); break;
            case ReplicaState::missing:
            case ReplicaState::changed:
            case ReplicaState::corrupt:
                if (state.offline.contains(storage)) {
                    ++copies.unknown;
                } else {
                    ++copies.bad;
                }
                break;
        }
    }
    return state;
}

/// A member that can take copies on the host, with its free space.
struct Target {
    StorageId storage{0};  ///< The member.
    bool object{false};    ///< True for an object storage.
    std::int64_t free{0};  ///< The free bytes, less the copies that the plan gave it.
};

/// Gives the members that the host can write now, with their free space.
Result<std::vector<Target>> targets_of(AssetStore& store, const VolumeState& state, HostId host) {
    auto mounts = store.mounts(host);
    if (!mounts) {
        return mounts.error();
    }
    std::vector<Target> out;
    for (const auto& member : state.members) {
        if (member.read_only) {
            continue;
        }
        const auto mount = std::find_if(mounts.value().begin(), mounts.value().end(),
                                        [&](const Mount& m) { return m.storage == member.id; });
        if (mount == mounts.value().end() || !mount->enabled || mount->state != MountState::online) {
            continue;
        }
        if (member.kind == StorageKind::object) {
            out.push_back(Target{member.id, true, std::numeric_limits<std::int64_t>::max()});
            continue;
        }
        auto root = detail::online_root(store, member.id, host);
        if (!root) {
            continue;
        }
        std::error_code ec;
        const auto space = std::filesystem::space(path_from_utf8(root.value()), ec);
        const std::int64_t free =
            ec ? std::numeric_limits<std::int64_t>::max() / 2 : static_cast<std::int64_t>(space.available);
        out.push_back(Target{member.id, false, free});
    }
    return out;
}

}  // namespace

/// Gives the name of the health.
std::string_view to_string(VolumeHealth health) noexcept {
    switch (health) {
        case VolumeHealth::complete: return "complete";
        case VolumeHealth::degraded: return "degraded";
        case VolumeHealth::at_risk: return "at_risk";
    }
    return "complete";
}

/// Counts the present copies of each file and classifies the volume.
Result<VolumeCheck> check_volume(AssetStore& store, VolumeId volume) {
    auto state = read_volume_state(store, volume);
    if (!state) {
        return state.error();
    }
    auto prefixes = store.volume_prefixes(volume);
    if (!prefixes) {
        return prefixes.error();
    }
    VolumeCheck out;
    out.members = static_cast<int>(state.value().members.size());
    out.needed = state.value().needed;
    for (const auto& [file, copies] : state.value().files) {
        ++out.files;
        const int present = static_cast<int>(copies.present.size());
        if (present >= out.needed) {
            ++out.complete_files;
        } else if (present > 0) {
            out.degraded.push_back(file);
        } else if (copies.bad > 0) {
            out.at_risk.push_back(file);
        } else if (copies.unknown > 0) {
            out.unknown.push_back(file);
        } else {
            out.degraded.push_back(file);  // Only planned copies.
        }
        if (!prefixes.value().empty() &&
            std::none_of(prefixes.value().begin(), prefixes.value().end(),
                         [&](const VolumePrefix& p) { return copies.rel_path.starts_with(p.prefix); })) {
            ++out.outside_prefixes;
        }
    }
    if (!out.at_risk.empty()) {
        out.health = VolumeHealth::at_risk;
    } else if (!out.degraded.empty() || !out.unknown.empty()) {
        out.health = VolumeHealth::degraded;
    }
    return out;
}

/// Gives each file that needs copies to the writable members with the most free space, then plans
/// the copies of each member.
Result<VolumeSyncPlan> plan_volume_sync(AssetStore& store, VolumeId volume, HostId host) {
    auto state = read_volume_state(store, volume);
    if (!state) {
        return state.error();
    }
    auto targets = targets_of(store, state.value(), host);
    if (!targets) {
        return targets.error();
    }
    VolumeSyncPlan out;
    std::map<StorageId, std::vector<FileId>> by_target;
    for (const auto& [file, copies] : state.value().files) {
        int want = state.value().needed - static_cast<int>(copies.present.size() + copies.planned.size());
        if (want <= 0) {
            continue;
        }
        if (copies.present.empty()) {
            out.no_source.push_back(file);
            continue;
        }
        bool any = false;
        while (want > 0) {
            Target* best = nullptr;
            for (auto& t : targets.value()) {
                if (copies.present.contains(t.storage) || copies.planned.contains(t.storage)) {
                    continue;
                }
                const auto& list = by_target[t.storage];
                if (!list.empty() && list.back() == file) {
                    continue;
                }
                if (t.free < copies.size) {
                    continue;
                }
                if (best == nullptr || (best->object && !t.object) ||
                    (best->object == t.object && t.free > best->free)) {
                    best = &t;
                }
            }
            if (best == nullptr) {
                break;
            }
            by_target[best->storage].push_back(file);
            if (!best->object) {
                best->free -= copies.size;
            }
            any = true;
            --want;
        }
        if (want > 0 && !any) {
            out.no_target.push_back(file);
        }
    }
    PlanOptions options;
    options.path = CopyPath::source;
    for (const auto& [target, files] : by_target) {
        if (files.empty()) {
            continue;
        }
        auto plan = plan_copies(store, target, files, options);
        if (!plan) {
            return plan.error();
        }
        for (auto& job : plan.value().jobs) {
            out.jobs.push_back(std::move(job));
            out.targets.push_back(target);
        }
        for (FileId f : plan.value().no_source) {
            out.no_source.push_back(f);
        }
    }
    return out;
}

}  // namespace dc::assets
