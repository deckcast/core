// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/assets/copy.hpp>
#include <deckcast/assets/identity.hpp>
#include <deckcast/assets/scan.hpp>
#include <deckcast/assets/store.hpp>
#include <deckcast/assets/volume.hpp>

#include <gtest/gtest.h>

#include <filesystem>
#include <string>
#include <vector>

#include "assets_test_util.hpp"

namespace {

using dc::ErrorCode;
using namespace dc::assets;  // NOLINT(google-build-using-namespace): the test uses many names.
using dc::assets::test::add_host;
using dc::assets::test::add_replica;
using dc::assets::test::add_storage;
using dc::assets::test::TempFolder;
using dc::assets::test::write_file;

/// Runs the tests of the volumes, on each back end.
class Volumes : public dc::assets::test::BackendTest {
protected:
    /// Opens the store, and makes a host with two online NAS mounts, an online cache and a third
    /// storage that is not a member.
    void SetUp() override {
        BackendTest::SetUp();
        if (IsSkipped() || HasFatalFailure()) {
            return;
        }
        store_ = open_store();
        ASSERT_TRUE(store_);
        host_ = add_host(*store_, "Keep");
        nas1_ = add_storage(*store_, "nas-01", StorageKind::network, purpose_library, 10);
        nas2_ = add_storage(*store_, "nas-02", StorageKind::network, purpose_library, 20);
        other_ = add_storage(*store_, "Archive", StorageKind::network, purpose_archive, 5);
        cache_ = add_storage(*store_, "Cache", StorageKind::local, purpose_cache, 100, host_);
        for (auto [storage, folder] :
             {std::pair{nas1_, &nas1_root_}, {nas2_, &nas2_root_}, {other_, &other_root_}, {cache_, &cache_root_}}) {
            ASSERT_TRUE(store_->prepare_root(storage, folder->path()).ok());
            ASSERT_TRUE(store_->set_mount(Mount{host_, storage, folder->utf8()}).ok());
        }
        ASSERT_TRUE(store_->check_mounts(host_).ok());
        auto volume = store_->add_volume(Volume{0, {}, "media", purpose_library, 0});
        ASSERT_TRUE(volume.ok()) << volume.error().message;
        volume_ = volume.value();
        ASSERT_TRUE(store_->set_volume_member(nas1_, volume_).ok());
        ASSERT_TRUE(store_->set_volume_member(nas2_, volume_).ok());
    }

    /// Writes a file on a storage root and registers it with a scan with hashes. Gives its file ID.
    FileId add_on(StorageId storage, TempFolder& root, const std::string& rel_path, const std::string& text) {
        write_file(root.path(), rel_path, text);
        ScanOptions options;
        options.register_new = true;
        options.hash = true;
        auto scanned = scan_storage(*store_, storage, host_, options);
        EXPECT_TRUE(scanned.ok()) << (scanned.ok() ? "" : scanned.error().message);
        auto replica = store_->find_replica(storage, rel_path);
        EXPECT_TRUE(replica.ok() && replica.value()) << rel_path;
        return replica.ok() && replica.value() ? replica.value()->file : 0;
    }

    std::unique_ptr<AssetStore> store_;  ///< The store.
    HostId host_{0};                     ///< The host.
    StorageId nas1_{0};                  ///< The first member.
    StorageId nas2_{0};                  ///< The second member.
    StorageId other_{0};                 ///< A storage that is not a member.
    StorageId cache_{0};                 ///< The cache of the host.
    VolumeId volume_{0};                 ///< The volume "media".
    TempFolder nas1_root_;               ///< The root of nas-01.
    TempFolder nas2_root_;               ///< The root of nas-02.
    TempFolder other_root_;              ///< The root of the archive.
    TempFolder cache_root_;              ///< The root of the cache.
};

/// Adds, reads, changes and removes volumes, and checks their members.
TEST_P(Volumes, VolumesAndMembers) {
    auto found = store_->find_volume(volume_);
    ASSERT_TRUE(found.ok() && found.value());
    EXPECT_EQ(found.value()->name, "media");
    EXPECT_TRUE(is_valid_uuid(found.value()->uuid));
    EXPECT_EQ(store_->find_volume_by_name("media").value()->id, volume_);
    EXPECT_FALSE(store_->find_volume_by_name("none").value());
    EXPECT_FALSE(store_->add_volume(Volume{0, {}, "media", purpose_library, 0}).ok());
    EXPECT_EQ(store_->add_volume(Volume{0, {}, "", purpose_library, 0}).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(store_->add_volume(Volume{0, {}, "x", purpose_library, -1}).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(store_->add_volume(Volume{0, {}, "x", purpose_cache, 0}).error().code, ErrorCode::invalid_argument);
    Volume changed = *found.value();
    changed.name = "media-store";
    changed.min_copies = 2;
    ASSERT_TRUE(store_->update_volume(changed).ok());
    EXPECT_EQ(*store_->find_volume(volume_).value(), changed);
    EXPECT_EQ(store_->volumes().value().size(), 1U);

    EXPECT_EQ(store_->volume_of(nas1_).value(), volume_);
    EXPECT_FALSE(store_->volume_of(other_).value());
    const auto members = store_->volume_members(volume_).value();
    ASSERT_EQ(members.size(), 2U);
    EXPECT_EQ(members[0].id, nas1_);
    EXPECT_EQ(members[1].id, nas2_);
    EXPECT_EQ(store_->set_volume_member(cache_, volume_).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(store_->set_volume_member(other_, 9999).error().code, ErrorCode::not_found);
    Storage nas = *store_->find_storage(nas1_).value();
    nas.purposes |= purpose_cache;
    EXPECT_EQ(store_->update_storage(nas).error().code, ErrorCode::invalid_argument);

    // A volume with members stays. A storage leaves its volume when it is removed.
    EXPECT_EQ(store_->remove_volume(volume_).error().code, ErrorCode::conflict);
    ASSERT_TRUE(store_->set_volume_member(nas1_, std::nullopt).ok());
    EXPECT_FALSE(store_->volume_of(nas1_).value());
    ASSERT_TRUE(store_->remove_storage(nas2_).ok());
    EXPECT_TRUE(store_->volume_members(volume_).value().empty());
    ASSERT_TRUE(store_->set_volume_prefix(volume_, "fm", "radio/fm").ok());
    ASSERT_TRUE(store_->remove_volume(volume_).ok());
    EXPECT_FALSE(store_->find_volume(volume_).value());
    EXPECT_EQ(store_->remove_volume(volume_).error().code, ErrorCode::not_found);
}

/// Sets the prefixes of channels, refuses prefixes that overlap, and finds the channel of a path.
TEST_P(Volumes, ChannelPrefixes) {
    ASSERT_TRUE(store_->set_volume_prefix(volume_, "fm", "radio/fm/").ok());
    ASSERT_TRUE(store_->set_volume_prefix(volume_, "web", "radio/web").ok());
    ASSERT_TRUE(store_->set_volume_prefix(volume_, "", "shared").ok());
    EXPECT_EQ(store_->set_volume_prefix(volume_, "tv1", "radio/").error().code, ErrorCode::conflict);
    EXPECT_EQ(store_->set_volume_prefix(volume_, "tv1", "radio/fm/news/").error().code, ErrorCode::conflict);
    EXPECT_EQ(store_->set_volume_prefix(volume_, "tv1", "../tv").error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(store_->set_volume_prefix(volume_, "tv1", "").error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(store_->set_volume_prefix(9999, "tv1", "tv/").error().code, ErrorCode::not_found);
    // The same channel can move to a prefix below its old one.
    ASSERT_TRUE(store_->set_volume_prefix(volume_, "fm", "radio/fm/2027/").ok());
    EXPECT_EQ(store_->prefix_of(volume_, "fm").value(), "radio/fm/2027/");
    EXPECT_EQ(store_->prefix_of(volume_, "web").value(), "radio/web/");
    EXPECT_FALSE(store_->prefix_of(volume_, "tv1").value());

    const auto prefixes = store_->volume_prefixes(volume_).value();
    ASSERT_EQ(prefixes.size(), 3U);
    EXPECT_EQ(prefixes[0], (VolumePrefix{volume_, "fm", "radio/fm/2027/"}));
    EXPECT_EQ(store_->channel_of(volume_, "radio/web/jingle.wav").value(), "web");
    EXPECT_EQ(store_->channel_of(volume_, "shared/ident.wav").value(), "");
    EXPECT_FALSE(store_->channel_of(volume_, "radio/fm/old.wav").value());
    EXPECT_FALSE(store_->channel_of(volume_, "radio/webcast.wav").value());
    ASSERT_TRUE(store_->remove_volume_prefix(volume_, "web").ok());
    ASSERT_TRUE(store_->remove_volume_prefix(volume_, "web").ok());
    EXPECT_FALSE(store_->channel_of(volume_, "radio/web/jingle.wav").value());
}

/// The marker of a member has the volume (format 2), and loses it when the member leaves.
TEST_P(Volumes, Markers) {
    ASSERT_TRUE(store_->prepare_root(nas1_, nas1_root_.path()).ok());
    auto marker = read_marker(nas1_root_.path());
    ASSERT_TRUE(marker.ok()) << marker.error().message;
    EXPECT_EQ(marker.value().volume_uuid, store_->find_volume(volume_).value()->uuid);
    EXPECT_EQ(marker.value().storage_uuid, store_->find_storage(nas1_).value()->uuid);
    EXPECT_TRUE(read_marker(other_root_.path()).value().volume_uuid.empty());
    ASSERT_TRUE(store_->set_volume_member(nas1_, std::nullopt).ok());
    ASSERT_TRUE(store_->prepare_root(nas1_, nas1_root_.path()).ok());
    EXPECT_TRUE(read_marker(nas1_root_.path()).value().volume_uuid.empty());
    const auto json = marker_json(make_uuid(), "x", make_uuid());
    EXPECT_NE(json.find("\"format\": 2"), std::string::npos) << json;
    EXPECT_EQ(write_marker(nas1_root_.path(), make_uuid(), "x").error().code, ErrorCode::conflict);
}

/// Resolve can keep to the members of one volume.
TEST_P(Volumes, ResolveInVolume) {
    const FileId file = add_on(other_, other_root_, "a.wav", "audio");
    add_replica(*store_, file, nas2_, "a.wav");
    write_file(nas2_root_.path(), "a.wav", "audio");
    auto best = store_->resolve(file, host_);
    ASSERT_TRUE(best.ok());
    EXPECT_EQ(best.value().storage, other_);
    ResolveOptions options;
    options.volume = volume_;
    auto in_volume = store_->resolve(file, host_, options);
    ASSERT_TRUE(in_volume.ok()) << in_volume.error().message;
    EXPECT_EQ(in_volume.value().storage, nas2_);
    EXPECT_EQ(store_->resolve_all(file, host_, options).value().size(), 1U);
    const std::vector<FileId> files{file};
    EXPECT_EQ(store_->resolve_many(files, host_, options).value()[0]->storage, nas2_);
    options.volume = 9999;
    EXPECT_EQ(store_->resolve(file, host_, options).error().code, ErrorCode::not_found);
}

/// Checks a mirror, plans the copies that complete it, runs them, and checks it again.
TEST_P(Volumes, CheckAndSync) {
    ASSERT_TRUE(store_->set_volume_prefix(volume_, "fm", "fm/").ok());
    const FileId both = add_on(nas1_, nas1_root_, "fm/both.wav", "on both members");
    write_file(nas2_root_.path(), "fm/both.wav", "on both members");
    const FileId one = add_on(nas1_, nas1_root_, "fm/one.wav", "on nas-01 only");
    const FileId lost = add_on(nas1_, nas1_root_, "loose.wav", "lost");
    add_replica(*store_, both, nas2_, "fm/both.wav");
    std::filesystem::remove(nas1_root_.path() / "loose.wav");
    ASSERT_TRUE(scan_storage(*store_, nas1_, host_, {}).ok());
    ASSERT_EQ(store_->find_replica(nas1_, "loose.wav").value()->state, ReplicaState::missing);

    auto check = check_volume(*store_, volume_);
    ASSERT_TRUE(check.ok()) << check.error().message;
    EXPECT_EQ(check.value().health, VolumeHealth::at_risk);
    EXPECT_EQ(to_string(check.value().health), "at_risk");
    EXPECT_EQ(check.value().members, 2);
    EXPECT_EQ(check.value().needed, 2);
    EXPECT_EQ(check.value().files, 3);
    EXPECT_EQ(check.value().complete_files, 1);
    EXPECT_EQ(check.value().degraded, std::vector<FileId>{one});
    EXPECT_EQ(check.value().at_risk, std::vector<FileId>{lost});
    EXPECT_EQ(check.value().outside_prefixes, 1);

    auto plan = plan_volume_sync(*store_, volume_, host_);
    ASSERT_TRUE(plan.ok()) << plan.error().message;
    ASSERT_EQ(plan.value().jobs.size(), 1U);
    EXPECT_EQ(plan.value().jobs[0].file, one);
    EXPECT_EQ(plan.value().jobs[0].rel_path, "fm/one.wav");
    EXPECT_EQ(plan.value().targets, std::vector<StorageId>{nas2_});
    EXPECT_EQ(plan.value().no_source, std::vector<FileId>{lost});
    CopyOptions copy;
    auto ran = run_copies(*store_, plan.value().jobs, host_, copy);
    ASSERT_TRUE(ran.ok());
    EXPECT_EQ(ran.value().copied, 1);
    EXPECT_TRUE(std::filesystem::exists(nas2_root_.path() / "fm" / "one.wav"));
    // A second plan has nothing to copy.
    EXPECT_TRUE(plan_volume_sync(*store_, volume_, host_).value().jobs.empty());

    ASSERT_TRUE(store_->remove_replica(store_->find_replica(nas1_, "loose.wav").value()->id).ok());
    auto again = check_volume(*store_, volume_);
    ASSERT_TRUE(again.ok());
    EXPECT_EQ(again.value().health, VolumeHealth::complete);
    EXPECT_EQ(again.value().complete_files, 2);

    // With one copy needed, a file on one member is complete.
    Volume one_copy = *store_->find_volume(volume_).value();
    one_copy.min_copies = 1;
    ASSERT_TRUE(store_->update_volume(one_copy).ok());
    const FileId single = add_on(nas1_, nas1_root_, "fm/single.wav", "single");
    EXPECT_EQ(check_volume(*store_, volume_).value().health, VolumeHealth::complete);
    EXPECT_TRUE(plan_volume_sync(*store_, volume_, host_).value().jobs.empty());
    (void)single;
    EXPECT_EQ(check_volume(*store_, 9999).error().code, ErrorCode::not_found);
}

/// A bad replica on a member that is offline on all hosts is unknown, not at risk (spec 5.2).
TEST_P(Volumes, OfflineMember) {
    const FileId file = add_on(nas2_, nas2_root_, "b.wav", "b");
    auto replica = store_->find_replica(nas2_, "b.wav").value();
    ASSERT_TRUE(store_->set_replica_state(replica->id, ReplicaState::missing).ok());
    std::filesystem::remove(nas2_root_.path() / std::string(marker_file_name));
    ASSERT_TRUE(store_->check_mounts(host_).ok());
    auto check = check_volume(*store_, volume_);
    ASSERT_TRUE(check.ok());
    EXPECT_EQ(check.value().unknown, std::vector<FileId>{file});
    EXPECT_TRUE(check.value().at_risk.empty());
    EXPECT_EQ(check.value().health, VolumeHealth::degraded);
    // The offline member is not a target of a sync.
    const FileId only = add_on(nas1_, nas1_root_, "c.wav", "c");
    auto plan = plan_volume_sync(*store_, volume_, host_);
    ASSERT_TRUE(plan.ok());
    EXPECT_TRUE(plan.value().jobs.empty());
    EXPECT_EQ(plan.value().no_target, std::vector<FileId>{only});
}

INSTANTIATE_TEST_SUITE_P(Backends, Volumes, dc::assets::test::all_backends(), dc::assets::test::backend_name);

}  // namespace
