// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/assets/store.hpp>
#include <deckcast/db/changes.hpp>
#include <deckcast/db/migrate.hpp>

#include <gtest/gtest.h>

#include "assets_test_util.hpp"

namespace {

using dc::ErrorCode;
using namespace dc::assets;  // NOLINT(google-build-using-namespace): the test uses many names.
using dc::assets::test::add_file;
using dc::assets::test::add_host;
using dc::assets::test::add_replica;
using dc::assets::test::add_storage;
using dc::assets::test::TempFolder;

/// Runs the store tests on each back end.
class Store : public dc::assets::test::BackendTest {};

/// The store makes the module "assets" at version 1.
TEST_P(Store, Schema) {
    auto store = open_store();
    ASSERT_TRUE(store);
    auto version = dc::db::schema_version(store->connection(), module);
    ASSERT_TRUE(version.ok()) << version.error().message;
    EXPECT_EQ(version.value(), schema_version);
}

/// register_host() adds a host once, and updates the name and role later.
TEST_P(Store, Hosts) {
    auto store = open_store();
    ASSERT_TRUE(store);
    const std::string uuid = make_uuid();
    auto id = store->register_host(Host{0, uuid, "Engine 1", "engine", 0});
    ASSERT_TRUE(id.ok()) << id.error().message;
    auto again = store->register_host(Host{0, uuid, "Engine A", "engine", 0});
    ASSERT_TRUE(again.ok()) << again.error().message;
    EXPECT_EQ(again.value(), id.value());

    auto found = store->find_host_by_uuid(uuid);
    ASSERT_TRUE(found.ok() && found.value());
    EXPECT_EQ(found.value()->name, "Engine A");
    EXPECT_EQ(found.value()->role, "engine");

    EXPECT_EQ(store->register_host(Host{0, "bad", "x", "", 0}).error().code, ErrorCode::invalid_argument);
    auto all = store->hosts();
    ASSERT_TRUE(all.ok());
    EXPECT_EQ(all.value().size(), 1U);
}

/// Storages keep all their fields. A storage with replicas cannot be removed.
TEST_P(Store, Storages) {
    auto store = open_store();
    ASSERT_TRUE(store);
    const HostId host = add_host(*store, "Engine 1");
    Storage s;
    s.name = "Engine cache";
    s.kind = StorageKind::local;
    s.purposes = purpose_cache | purpose_proxy;
    s.priority = 5;
    s.read_only = true;
    s.owner_host = host;
    s.quota_bytes = 200'000'000'000;
    auto id = store->add_storage(s);
    ASSERT_TRUE(id.ok()) << id.error().message;
    auto found = store->find_storage(id.value());
    ASSERT_TRUE(found.ok() && found.value());
    s.id = id.value();
    s.uuid = found.value()->uuid;
    EXPECT_TRUE(is_valid_uuid(s.uuid));
    EXPECT_EQ(*found.value(), s);

    s.name = "Cache";
    s.owner_host.reset();
    s.kind = StorageKind::network;
    ASSERT_TRUE(store->update_storage(s).ok());
    auto by_uuid = store->find_storage_by_uuid(s.uuid);
    ASSERT_TRUE(by_uuid.ok() && by_uuid.value());
    EXPECT_EQ(*by_uuid.value(), s);

    s.kind = static_cast<StorageKind>(9);
    EXPECT_EQ(store->update_storage(s).error().code, ErrorCode::invalid_argument);
    s.kind = StorageKind::network;
    s.purposes = 0x100;
    EXPECT_EQ(store->update_storage(s).error().code, ErrorCode::invalid_argument);

    const FileId file = add_file(*store, "Song");
    const ReplicaId replica = add_replica(*store, file, id.value(), "a.flac");
    EXPECT_EQ(store->remove_storage(id.value()).error().code, ErrorCode::conflict);
    ASSERT_TRUE(store->remove_replica(replica).ok());
    ASSERT_TRUE(store->remove_storage(id.value()).ok());
    EXPECT_EQ(store->remove_storage(id.value()).error().code, ErrorCode::not_found);
}

/// A mount keeps its state when the root stays, and becomes unknown when the root changes.
TEST_P(Store, Mounts) {
    auto store = open_store();
    ASSERT_TRUE(store);
    const HostId host = add_host(*store, "Engine 1");
    const StorageId nas = add_storage(*store, "NAS");
    const TempFolder root;
    ASSERT_TRUE(store->prepare_root(nas, root.path()).ok());
    ASSERT_TRUE(store->set_mount(Mount{host, nas, root.utf8()}).ok());
    auto checks = store->check_mounts(host);
    ASSERT_TRUE(checks.ok()) << checks.error().message;
    ASSERT_EQ(checks.value().size(), 1U);
    EXPECT_EQ(checks.value()[0].state, MountState::online);

    ASSERT_TRUE(store->set_mount(Mount{host, nas, root.utf8(), true}).ok());
    auto mounts = store->mounts(host);
    ASSERT_TRUE(mounts.ok());
    ASSERT_EQ(mounts.value().size(), 1U);
    EXPECT_EQ(mounts.value()[0].state, MountState::online);
    EXPECT_GT(mounts.value()[0].checked_ms, 0);

    ASSERT_TRUE(store->set_mount(Mount{host, nas, root.utf8() + "/other"}).ok());
    mounts = store->mounts(host);
    ASSERT_TRUE(mounts.ok());
    EXPECT_EQ(mounts.value()[0].state, MountState::unknown);

    EXPECT_EQ(store->set_mount(Mount{host, nas, ""}).error().code, ErrorCode::invalid_argument);
    auto of_storage = store->storage_mounts(nas);
    ASSERT_TRUE(of_storage.ok());
    EXPECT_EQ(of_storage.value().size(), 1U);
    ASSERT_TRUE(store->remove_mount(host, nas).ok());
    EXPECT_EQ(store->remove_mount(host, nas).error().code, ErrorCode::not_found);
}

/// check_mounts() finds online, offline and mismatch mounts, and sets the last seen time.
TEST_P(Store, CheckMounts) {
    auto store = open_store();
    ASSERT_TRUE(store);
    const HostId host = add_host(*store, "Engine 1");
    const StorageId good = add_storage(*store, "Good");
    const StorageId gone = add_storage(*store, "Gone");
    const StorageId wrong = add_storage(*store, "Wrong");
    const StorageId off = add_storage(*store, "Disabled");
    const TempFolder good_root;
    const TempFolder empty_root;
    const TempFolder wrong_root;
    ASSERT_TRUE(store->prepare_root(good, good_root.path()).ok());
    ASSERT_TRUE(store->prepare_root(gone, wrong_root.path()).ok());  // The marker of a different storage.
    ASSERT_TRUE(store->set_mount(Mount{host, good, good_root.utf8()}).ok());
    ASSERT_TRUE(store->set_mount(Mount{host, gone, empty_root.utf8()}).ok());
    ASSERT_TRUE(store->set_mount(Mount{host, wrong, wrong_root.utf8()}).ok());
    ASSERT_TRUE(store->set_mount(Mount{host, off, good_root.utf8(), false}).ok());

    auto checks = store->check_mounts(host);
    ASSERT_TRUE(checks.ok()) << checks.error().message;
    ASSERT_EQ(checks.value().size(), 3U);
    EXPECT_EQ(checks.value()[0].state, MountState::online);
    EXPECT_EQ(checks.value()[1].state, MountState::offline);
    EXPECT_EQ(checks.value()[2].state, MountState::mismatch);
    EXPECT_FALSE(checks.value()[2].message.empty());

    auto found = store->find_host(host);
    ASSERT_TRUE(found.ok() && found.value());
    EXPECT_GT(found.value()->last_seen_ms, 0);
    EXPECT_EQ(store->prepare_root(good, wrong_root.path()).error().code, ErrorCode::conflict);
}

/// Removing a host removes its mounts and clears the owner of its storages.
TEST_P(Store, RemoveHost) {
    auto store = open_store();
    ASSERT_TRUE(store);
    const HostId host = add_host(*store, "Engine 1");
    const StorageId cache = add_storage(*store, "Cache", StorageKind::local, purpose_cache, 1, host);
    ASSERT_TRUE(store->set_mount(Mount{host, cache, "/cache"}).ok());
    ASSERT_TRUE(store->remove_host(host).ok());
    auto mounts = store->mounts(host);
    ASSERT_TRUE(mounts.ok());
    EXPECT_TRUE(mounts.value().empty());
    auto storage = store->find_storage(cache);
    ASSERT_TRUE(storage.ok() && storage.value());
    EXPECT_FALSE(storage.value()->owner_host);
    EXPECT_EQ(store->remove_host(host).error().code, ErrorCode::not_found);
}

/// Assets and files keep their fields. A file role and name is unique in an asset.
TEST_P(Store, AssetsAndFiles) {
    auto store = open_store();
    ASSERT_TRUE(store);
    auto id = store->add_asset(Asset{0, {}, AssetKind::video, "Promo", AssetState::active, 1000, 0});
    ASSERT_TRUE(id.ok()) << id.error().message;
    auto asset = store->find_asset(id.value());
    ASSERT_TRUE(asset.ok() && asset.value());
    EXPECT_EQ(asset.value()->title, "Promo");
    EXPECT_EQ(asset.value()->kind, AssetKind::video);
    EXPECT_EQ(asset.value()->created_ms, 1000);
    EXPECT_GT(asset.value()->updated_ms, 0);
    auto by_uuid = store->find_asset_by_uuid(asset.value()->uuid);
    ASSERT_TRUE(by_uuid.ok() && by_uuid.value());
    EXPECT_EQ(by_uuid.value()->id, id.value());

    Asset changed = *asset.value();
    changed.title = "Promo (new)";
    changed.state = AssetState::archived;
    ASSERT_TRUE(store->update_asset(changed).ok());
    asset = store->find_asset(id.value());
    ASSERT_TRUE(asset.ok() && asset.value());
    EXPECT_EQ(asset.value()->title, "Promo (new)");
    EXPECT_EQ(asset.value()->state, AssetState::archived);

    AssetFile original;
    original.asset = id.value();
    original.role = FileRole::original;
    original.media_type = "video/quicktime";
    original.size = 123456789;
    original.content_hash = "blake3:00";
    original.duration_ms = 30000;
    auto file = store->add_file(original);
    ASSERT_TRUE(file.ok()) << file.error().message;
    original.id = file.value();
    auto found = store->find_file(file.value());
    ASSERT_TRUE(found.ok() && found.value());
    EXPECT_EQ(*found.value(), original);
    EXPECT_EQ(store->add_file(original).error().code, ErrorCode::conflict);

    AssetFile captions;
    captions.asset = id.value();
    captions.role = FileRole::sidecar;
    captions.name = "captions.en";
    captions.is_bundle = false;
    ASSERT_TRUE(store->add_file(captions).ok());
    captions.name = "captions.de";
    ASSERT_TRUE(store->add_file(captions).ok());
    auto by_role = store->find_file(id.value(), FileRole::sidecar, "captions.de");
    ASSERT_TRUE(by_role.ok() && by_role.value());
    auto files = store->files(id.value());
    ASSERT_TRUE(files.ok());
    ASSERT_EQ(files.value().size(), 3U);
    EXPECT_EQ(files.value()[0].role, FileRole::original);
    EXPECT_EQ(files.value()[1].name, "captions.de");

    original.media_type = "video/mp4";
    ASSERT_TRUE(store->update_file(original).ok());
    found = store->find_file(original.id);
    ASSERT_TRUE(found.ok() && found.value());
    EXPECT_EQ(found.value()->media_type, "video/mp4");

    ASSERT_TRUE(store->remove_file(by_role.value()->id).ok());
    EXPECT_EQ(store->remove_file(by_role.value()->id).error().code, ErrorCode::not_found);
    auto count = store->asset_count();
    ASSERT_TRUE(count.ok());
    EXPECT_EQ(count.value(), 1);
}

/// Replicas keep the normal path. A path and a file are unique on a storage. Removing an asset
/// removes its files and replicas.
TEST_P(Store, Replicas) {
    auto store = open_store();
    ASSERT_TRUE(store);
    const StorageId nas = add_storage(*store, "NAS");
    const FileId file = add_file(*store, "Song");
    const FileId other = add_file(*store, "Other");
    const ReplicaId id = add_replica(*store, file, nas, "Music\\House\\./Song.flac");
    auto found = store->find_replica(id);
    ASSERT_TRUE(found.ok() && found.value());
    EXPECT_EQ(found.value()->rel_path, "Music/House/Song.flac");
    auto by_path = store->find_replica(nas, "Music/House/Song.flac");
    ASSERT_TRUE(by_path.ok() && by_path.value());
    EXPECT_EQ(by_path.value()->id, id);

    Replica twin;
    twin.file = other;
    twin.storage = nas;
    twin.rel_path = "Music/House/Song.flac";
    EXPECT_EQ(store->add_replica(twin).error().code, ErrorCode::conflict);
    twin.file = file;
    twin.rel_path = "Music/Copy.flac";
    EXPECT_EQ(store->add_replica(twin).error().code, ErrorCode::conflict);
    twin.rel_path = "../x";
    EXPECT_EQ(store->add_replica(twin).error().code, ErrorCode::invalid_argument);

    ASSERT_TRUE(store->set_replica_state(id, ReplicaState::changed, 42, 1700000000).ok());
    found = store->find_replica(id);
    ASSERT_TRUE(found.ok() && found.value());
    EXPECT_EQ(found.value()->state, ReplicaState::changed);
    EXPECT_EQ(found.value()->size, 42);
    EXPECT_EQ(found.value()->mtime, 1700000000);
    EXPECT_EQ(found.value()->verified_ms, 0);
    ASSERT_TRUE(store->set_replica_state(id, ReplicaState::present, {}, {}, 5).ok());
    found = store->find_replica(id);
    ASSERT_TRUE(found.ok() && found.value());
    EXPECT_EQ(found.value()->size, 42);
    EXPECT_EQ(found.value()->verified_ms, 5);

    ASSERT_TRUE(store->move_replica(id, "Music/Renamed.flac").ok());
    ASSERT_TRUE(store->touch_replica(id, 77).ok());
    ASSERT_TRUE(store->pin_replica(id, 88).ok());
    found = store->find_replica(id);
    ASSERT_TRUE(found.ok() && found.value());
    EXPECT_EQ(found.value()->rel_path, "Music/Renamed.flac");
    EXPECT_EQ(found.value()->last_used_ms, 77);
    EXPECT_EQ(found.value()->pinned_until_ms, 88);
    EXPECT_EQ(store->touch_replica(999999, 1).error().code, ErrorCode::not_found);

    auto of_file = store->replicas(file);
    ASSERT_TRUE(of_file.ok());
    EXPECT_EQ(of_file.value().size(), 1U);
    auto count = store->replica_count(nas);
    ASSERT_TRUE(count.ok());
    EXPECT_EQ(count.value(), 1);

    auto asset = store->find_file(file);
    ASSERT_TRUE(asset.ok() && asset.value());
    ASSERT_TRUE(store->remove_asset(asset.value()->asset).ok());
    count = store->replica_count(nas);
    ASSERT_TRUE(count.ok());
    EXPECT_EQ(count.value(), 0);
    auto gone = store->find_file(file);
    ASSERT_TRUE(gone.ok());
    EXPECT_FALSE(gone.value());
}

/// find_assets() filters by words, kind, state and storage, and gives pages in the order of the IDs.
TEST_P(Store, FindAssets) {
    auto store = open_store();
    ASSERT_TRUE(store);
    const StorageId nas = add_storage(*store, "NAS");
    std::vector<AssetId> ids;
    const char* titles[] = {"Morning Show Intro", "Evening News Bed", "Morning News Sting", "100% Hits_Jingle",
                            "Station Logo"};
    for (int i = 0; i < 5; ++i) {
        auto id = store->add_asset(Asset{0,
                                         {},
                                         i == 4 ? AssetKind::image : AssetKind::audio,
                                         titles[i],
                                         i == 2 ? AssetState::archived : AssetState::active,
                                         0,
                                         0});
        ASSERT_TRUE(id.ok()) << id.error().message;
        ids.push_back(id.value());
    }
    AssetFile file;
    file.asset = ids[1];
    auto file_id = store->add_file(file);
    ASSERT_TRUE(file_id.ok());
    add_replica(*store, file_id.value(), nas, "bed.wav");

    /// Gives the IDs of a query.
    auto find = [&](const AssetQuery& q) {
        std::vector<AssetId> out;
        auto found = store->find_assets(q);
        EXPECT_TRUE(found.ok()) << (found.ok() ? "" : found.error().message);
        if (found.ok()) {
            for (const auto& a : found.value()) {
                out.push_back(a.id);
            }
        }
        return out;
    };
    AssetQuery q;
    EXPECT_EQ(find(q).size(), 5U);
    q.text = "morning";
    EXPECT_EQ(find(q), (std::vector<AssetId>{ids[0], ids[2]}));
    q.text = "NEWS morn";
    EXPECT_EQ(find(q), (std::vector<AssetId>{ids[2]}));
    q.text = "100%";
    EXPECT_EQ(find(q), (std::vector<AssetId>{ids[3]}));
    q.text = "s_j";
    EXPECT_EQ(find(q), (std::vector<AssetId>{ids[3]}));
    q.text = "0_";
    EXPECT_TRUE(find(q).empty());
    q = {};
    q.kind = AssetKind::image;
    EXPECT_EQ(find(q), (std::vector<AssetId>{ids[4]}));
    q = {};
    q.state = AssetState::archived;
    EXPECT_EQ(find(q), (std::vector<AssetId>{ids[2]}));
    q = {};
    q.on_storage = nas;
    EXPECT_EQ(find(q), (std::vector<AssetId>{ids[1]}));
    q = {};
    q.limit = 2;
    EXPECT_EQ(find(q), (std::vector<AssetId>{ids[0], ids[1]}));
    q.after = ids[1];
    EXPECT_EQ(find(q), (std::vector<AssetId>{ids[2], ids[3]}));
    q.limit = 0;
    EXPECT_EQ(store->find_assets(q).error().code, ErrorCode::invalid_argument);
}

/// The store records its changes in the change log of the module "assets".
TEST_P(Store, ChangeLog) {
    auto store = open_store();
    ASSERT_TRUE(store);
    auto start = dc::db::latest_change_id(store->connection());
    ASSERT_TRUE(start.ok());
    dc::db::ChangeReader reader(start.value());
    const HostId host = add_host(*store, "Engine 1");
    const StorageId nas = add_storage(*store, "NAS");
    ASSERT_TRUE(store->set_mount(Mount{host, nas, "/mnt/nas"}).ok());
    const FileId file = add_file(*store, "Song");
    const ReplicaId replica = add_replica(*store, file, nas, "a.flac");
    ASSERT_TRUE(store->touch_replica(replica, 1).ok());  // No change.
    ASSERT_TRUE(store->set_replica_state(replica, ReplicaState::missing).ok());

    auto batch = reader.poll(store->connection());
    ASSERT_TRUE(batch.ok()) << batch.error().message;
    std::vector<std::string> entities;
    for (const auto& change : batch.value().changes) {
        EXPECT_EQ(change.module, "assets");
        EXPECT_EQ(change.origin, "test");
        entities.push_back(change.entity);
    }
    const std::vector<std::string> expected = {"host", "storage", "mount", "asset", "asset", "replica", "replica"};
    EXPECT_EQ(entities, expected);
}

INSTANTIATE_TEST_SUITE_P(Backends, Store, dc::assets::test::all_backends(), dc::assets::test::backend_name);

}  // namespace
