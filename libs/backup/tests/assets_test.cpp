// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/assets/copy.hpp>
#include <deckcast/assets/scan.hpp>
#include <deckcast/assets/store.hpp>
#include <deckcast/backup/assets.hpp>
#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "assets_test_util.hpp"

#if defined(DC_BACKUP_TEST_WITH_OBJECT)
#include <deckcast/assets/object.hpp>

#include "fake_s3.hpp"
#endif

using dc::s64;

namespace {

using dc::ErrorCode;
using namespace dc::assets;  // NOLINT(google-build-using-namespace): the test uses many names.
using dc::assets::test::add_host;
using dc::assets::test::add_storage;
using dc::assets::test::TempFolder;
using dc::assets::test::write_file;
using dc::backup::BackupSelection;

constexpr s64 day_ms = 86400000;

/// The selection JSON keeps the defaults for missing fields, and refuses unknown kinds.
TEST(BackupSelection, Json) {
    auto empty = dc::backup::parse_selection("");
    ASSERT_TRUE(empty.ok());
    EXPECT_TRUE(empty.value().kinds.empty());
    EXPECT_FALSE(empty.value().archived);
    auto some = dc::backup::parse_selection(R"({"kinds": ["audio", "video"], "archived": true, "storages": ["u1"]})");
    ASSERT_TRUE(some.ok()) << some.error().message;
    EXPECT_EQ(some.value().kinds, (std::vector<AssetKind>{AssetKind::audio, AssetKind::video}));
    EXPECT_TRUE(some.value().archived);
    EXPECT_EQ(some.value().storages, (std::vector<std::string>{"u1"}));
    auto again = dc::backup::parse_selection(dc::backup::selection_json(some.value()));
    ASSERT_TRUE(again.ok());
    EXPECT_EQ(again.value().kinds, some.value().kinds);
    EXPECT_EQ(again.value().storages, some.value().storages);
    for (const char* bad :
         {"[]", R"({"kinds": ["music"]})", R"({"kinds": "audio"})", R"({"archived": 1})", R"({"storages": [1]})"}) {
        EXPECT_EQ(dc::backup::parse_selection(bad).error().code, ErrorCode::invalid_argument) << bad;
    }
}

/// Runs the asset backup tests on each back end: a NAS with the library, and a backup drive.
class AssetBackup : public dc::assets::test::BackendTest {
protected:
    /// Opens the store with one host, an online NAS and an online backup storage.
    void SetUp() override {
        BackendTest::SetUp();
        if (IsSkipped() || HasFatalFailure()) {
            return;
        }
        store_ = open_store();
        ASSERT_TRUE(store_);
        host_ = add_host(*store_, "Keep");
        nas_ = add_storage(*store_, "NAS", StorageKind::network, purpose_library, 10);
        backup_ = add_storage(*store_, "Backup drive", StorageKind::removable, purpose_backup, 200, host_);
        for (auto [storage, folder] : {std::pair{nas_, &nas_root_}, {backup_, &backup_root_}}) {
            ASSERT_TRUE(store_->prepare_root(storage, folder->path()).ok());
            ASSERT_TRUE(store_->set_mount(Mount{host_, storage, folder->utf8()}).ok());
        }
        ASSERT_TRUE(store_->check_mounts(host_).ok());
    }

    /// Writes a file on the NAS and registers it with a scan with hashes. Gives its file ID.
    FileId add_on_nas(const std::string& rel_path, const std::string& text) {
        write_file(nas_root_.path(), rel_path, text);
        ScanOptions options;
        options.register_new = true;
        options.hash = true;
        auto scanned = scan_storage(*store_, nas_, host_, options);
        EXPECT_TRUE(scanned.ok()) << (scanned.ok() ? "" : scanned.error().message);
        auto replica = store_->find_replica(nas_, rel_path);
        EXPECT_TRUE(replica.ok() && replica.value()) << rel_path;
        return replica.ok() && replica.value() ? replica.value()->file : 0;
    }

    /// Sets the kind and the state of the asset of a file.
    void set_asset(FileId file, AssetKind kind, AssetState state) {
        auto f = store_->find_file(file);
        ASSERT_TRUE(f.ok() && f.value());
        auto asset = store_->find_asset(f.value()->asset);
        ASSERT_TRUE(asset.ok() && asset.value());
        Asset changed = *asset.value();
        changed.kind = kind;
        changed.state = state;
        ASSERT_TRUE(store_->update_asset(changed).ok());
    }

    /// Gives the state of the replica of a file on the backup storage, or no value.
    std::optional<ReplicaState> backup_state(FileId file) {
        auto all = store_->replicas(file);
        EXPECT_TRUE(all.ok());
        for (const auto& r : all.value()) {
            if (r.storage == backup_) {
                return r.state;
            }
        }
        return std::nullopt;
    }

    std::unique_ptr<AssetStore> store_;
    HostId host_{0};
    StorageId nas_{0};
    StorageId backup_{0};
    TempFolder nas_root_;
    TempFolder backup_root_;
};

/// The selection filters by kind, state and storage.
TEST_P(AssetBackup, Select) {
    const FileId song = add_on_nas("music/song.flac", "song");
    const FileId clip = add_on_nas("video/clip.mp4", "clip");
    const FileId old = add_on_nas("music/old.flac", "old");
    set_asset(clip, AssetKind::video, AssetState::active);
    set_asset(old, AssetKind::audio, AssetState::archived);
    const auto select = [&](const BackupSelection& s) {
        auto files = dc::backup::select_backup_files(*store_, s);
        EXPECT_TRUE(files.ok()) << (files.ok() ? "" : files.error().message);
        return files.ok() ? files.value() : std::vector<FileId>{};
    };
    EXPECT_EQ(select({}), (std::vector<FileId>{song, clip}));
    EXPECT_EQ(select({{AssetKind::audio}, true, {}}), (std::vector<FileId>{song, old}));
    auto nas = store_->find_storage(nas_);
    ASSERT_TRUE(nas.ok() && nas.value());
    EXPECT_EQ(select({{}, false, {nas.value()->uuid}}), (std::vector<FileId>{song, clip}));
    auto backup = store_->find_storage(backup_);
    EXPECT_TRUE(select({{}, false, {backup.value()->uuid}}).empty());
    EXPECT_EQ(dc::backup::select_backup_files(*store_, {{}, false, {"no-such-storage"}}).error().code,
              ErrorCode::not_found);
}

/// A run copies the new files with their paths, a second run copies nothing, and a corrupt backup
/// replica that the sample check finds is copied again.
TEST_P(AssetBackup, RunAndSample) {
    const FileId song = add_on_nas("music/song.flac", "song data");
    const FileId jingle = add_on_nas("jingles/top.wav", "jingle data");
    EXPECT_EQ(dc::backup::run_asset_backup(*store_, nas_, {}, host_).error().code, ErrorCode::invalid_argument);

    auto first = dc::backup::run_asset_backup(*store_, backup_, {}, host_);
    ASSERT_TRUE(first.ok()) << first.error().message;
    EXPECT_EQ(first.value().selected, 2);
    EXPECT_EQ(first.value().copied, 2);
    EXPECT_EQ(first.value().failed, 0);
    EXPECT_TRUE(std::filesystem::exists(backup_root_.path() / "music" / "song.flac"));
    EXPECT_TRUE(std::filesystem::exists(backup_root_.path() / "jingles" / "top.wav"));
    EXPECT_EQ(backup_state(song), ReplicaState::present);

    auto second = dc::backup::run_asset_backup(*store_, backup_, {}, host_);
    ASSERT_TRUE(second.ok());
    EXPECT_EQ(second.value().already, 2);
    EXPECT_EQ(second.value().copied, 0);

    // A changed byte on the backup drive, with the same size.
    write_file(backup_root_.path(), "jingles/top.wav", "jingle dat!");
    auto sample = dc::backup::verify_backup_sample(*store_, backup_, host_);
    ASSERT_TRUE(sample.ok()) << sample.error().message;
    EXPECT_EQ(sample.value().total, 2);
    EXPECT_EQ(sample.value().checked, 2);
    EXPECT_EQ(sample.value().ok, 1);
    EXPECT_EQ(sample.value().corrupt, 1);
    EXPECT_EQ(backup_state(jingle), ReplicaState::corrupt);

    auto third = dc::backup::run_asset_backup(*store_, backup_, {}, host_);
    ASSERT_TRUE(third.ok());
    EXPECT_EQ(third.value().copied, 1);
    EXPECT_EQ(backup_state(jingle), ReplicaState::present);

    // A sample of 1 % with a minimum of 1 reads the replica that was verified longest ago.
    dc::backup::SampleOptions small;
    small.minimum = 1;
    auto one = dc::backup::verify_backup_sample(*store_, backup_, host_, small);
    ASSERT_TRUE(one.ok());
    EXPECT_EQ(one.value().checked, 1);
    small.fraction = 2.0;
    EXPECT_EQ(dc::backup::verify_backup_sample(*store_, backup_, host_, small).error().code,
              ErrorCode::invalid_argument);
}

/// The backup replicas of a deleted asset stay for the retention days, then the clean-up removes
/// the file and the row.
TEST_P(AssetBackup, Clean) {
    const FileId song = add_on_nas("music/song.flac", "song data");
    const FileId keep = add_on_nas("music/keep.flac", "keep data");
    ASSERT_TRUE(dc::backup::run_asset_backup(*store_, backup_, {}, host_).ok());
    set_asset(song, AssetKind::audio, AssetState::deleted);
    auto f = store_->find_file(song);
    auto asset = store_->find_asset(f.value()->asset);
    const s64 deleted_ms = asset.value()->updated_ms;
    const dc::backup::RetentionPolicy policy;

    auto early = dc::backup::clean_backup(*store_, backup_, host_, policy, deleted_ms + day_ms);
    ASSERT_TRUE(early.ok()) << early.error().message;
    EXPECT_EQ(early.value().removed, 0);
    EXPECT_EQ(early.value().kept, 1);
    EXPECT_TRUE(std::filesystem::exists(backup_root_.path() / "music" / "song.flac"));

    auto late = dc::backup::clean_backup(*store_, backup_, host_, policy, deleted_ms + 30 * day_ms);
    ASSERT_TRUE(late.ok()) << late.error().message;
    EXPECT_EQ(late.value().removed, 1);
    EXPECT_TRUE(late.value().errors.empty());
    EXPECT_FALSE(std::filesystem::exists(backup_root_.path() / "music" / "song.flac"));
    EXPECT_FALSE(backup_state(song).has_value());
    EXPECT_EQ(backup_state(keep), ReplicaState::present);
    EXPECT_TRUE(std::filesystem::exists(nas_root_.path() / "music" / "song.flac"));
}

#if defined(DC_BACKUP_TEST_WITH_OBJECT)
/// A backup to an object storage, with a sample check that reads the objects and a clean-up that
/// keeps the objects (a bucket with object lock).
TEST_P(AssetBackup, ObjectStorage) {
    const FileId song = add_on_nas("music/song.flac", "song data");
    const StorageId bucket = add_storage(*store_, "Offsite", StorageKind::object, purpose_backup, 500);
    ObjectStore location;
    location.storage = bucket;
    location.endpoint = "http://s3.test";
    location.bucket = "backups";
    location.prefix = "media/";
    ASSERT_TRUE(store_->set_object_store(location).ok());
    ASSERT_TRUE(store_->set_mount(Mount{host_, bucket, "offsite"}).ok());
    dc::assets::test::FakeS3 s3;
    ObjectAccessOptions access_options;
    access_options.credentials = [](std::string_view) -> dc::Result<dc::object::Credentials> {
        return dc::object::Credentials{"id", "secret", ""};
    };
    access_options.s3.retry.max_attempts = 1;
    ObjectAccess access(*store_, s3, host_, access_options);
    ASSERT_TRUE(prepare_object_root(*store_, access, bucket).ok());
    ASSERT_TRUE(check_object_mounts(*store_, access).ok());

    dc::backup::AssetBackupOptions options;
    EXPECT_EQ(dc::backup::run_asset_backup(*store_, bucket, {}, host_, options).error().code,
              ErrorCode::invalid_argument);
    options.object = &access;
    auto run = dc::backup::run_asset_backup(*store_, bucket, {}, host_, options);
    ASSERT_TRUE(run.ok()) << run.error().message;
    EXPECT_EQ(run.value().copied, 1);
    ASSERT_TRUE(s3.objects.contains("media/music/song.flac"));

    dc::backup::SampleOptions sample_options;
    sample_options.object = &access;
    auto sample = dc::backup::verify_backup_sample(*store_, bucket, host_, sample_options);
    ASSERT_TRUE(sample.ok()) << sample.error().message;
    EXPECT_EQ(sample.value().ok, 1);
    s3.objects["media/music/song.flac"].body = "song dat!";
    sample = dc::backup::verify_backup_sample(*store_, bucket, host_, sample_options);
    ASSERT_TRUE(sample.ok());
    EXPECT_EQ(sample.value().corrupt, 1);

    set_asset(song, AssetKind::audio, AssetState::deleted);
    dc::backup::CleanOptions clean_options;
    clean_options.object = &access;
    clean_options.remove_files = false;
    auto cleaned = dc::backup::clean_backup(*store_, bucket, host_, dc::backup::RetentionPolicy{0, 0, 0, 0},
                                            std::numeric_limits<s64>::max() / 2, clean_options);
    ASSERT_TRUE(cleaned.ok()) << cleaned.error().message;
    EXPECT_EQ(cleaned.value().removed, 1);
    EXPECT_TRUE(s3.objects.contains("media/music/song.flac"));
}
#endif

INSTANTIATE_TEST_SUITE_P(Backends, AssetBackup, dc::assets::test::all_backends(), dc::assets::test::backend_name);

}  // namespace
