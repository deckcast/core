// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/assets/hash.hpp>
#include <deckcast/assets/paths.hpp>
#include <deckcast/assets/scan.hpp>
#include <deckcast/assets/store.hpp>
#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <string>
#include <vector>

#include "assets_test_util.hpp"

using dc::s64;

namespace {

using dc::ErrorCode;
using namespace dc::assets;  // NOLINT(google-build-using-namespace): the test uses many names.
using dc::assets::test::add_host;
using dc::assets::test::add_storage;
using dc::assets::test::TempFolder;
using dc::assets::test::write_file;

/// Runs the scan and verify tests on each back end.
class Scan : public dc::assets::test::BackendTest {
protected:
    /// Opens the store and makes one host with one online NAS mount.
    void SetUp() override {
        BackendTest::SetUp();
        if (IsSkipped() || HasFatalFailure()) {
            return;
        }
        store_ = open_store();
        ASSERT_TRUE(store_);
        host_ = add_host(*store_, "Ingest");
        nas_ = add_storage(*store_, "NAS");
        ASSERT_TRUE(store_->prepare_root(nas_, root_.path()).ok());
        ASSERT_TRUE(store_->set_mount(Mount{host_, nas_, root_.utf8()}).ok());
        ASSERT_TRUE(store_->check_mounts(host_).ok());
    }

    /// Scans the NAS and fails the test when the scan fails.
    ScanReport scan(const ScanOptions& options = {}) {
        auto report = scan_storage(*store_, nas_, host_, options);
        EXPECT_TRUE(report.ok()) << (report.ok() ? "" : report.error().message);
        return report.ok() ? report.value() : ScanReport{};
    }

    /// Gives the replica at a path of the NAS. Fails the test when it does not exist.
    Replica replica_at(const std::string& rel_path) {
        auto found = store_->find_replica(nas_, rel_path);
        EXPECT_TRUE(found.ok() && found.value()) << rel_path;
        return found.ok() && found.value() ? *found.value() : Replica{};
    }

    /// Gives the options of a scan that registers new files, with or without hashes.
    static ScanOptions registering(bool hash) {
        ScanOptions options;
        options.register_new = true;
        options.hash = hash;
        return options;
    }

    std::unique_ptr<AssetStore> store_;  ///< The store.
    HostId host_{0};                     ///< The host.
    StorageId nas_{0};                   ///< The NAS.
    TempFolder root_;                    ///< The root of the NAS.
};

/// A scan lists new files, and with register_new makes an asset, an original file and a replica
/// for each. The marker is not a file of the storage.
TEST_P(Scan, NewFiles) {
    write_file(root_.path(), "Music/Song.flac", "flac data");
    write_file(root_.path(), "Video/Clip.mp4", "mp4");
    auto listed = scan();
    EXPECT_EQ(listed.files, 2);
    EXPECT_EQ(listed.new_files, (std::vector<std::string>{"Music/Song.flac", "Video/Clip.mp4"}));
    EXPECT_EQ(listed.registered, 0);

    auto registered = scan(registering(true));
    EXPECT_EQ(registered.registered, 2);
    EXPECT_TRUE(registered.new_files.empty());
    const Replica song = replica_at("Music/Song.flac");
    EXPECT_EQ(song.state, ReplicaState::present);
    EXPECT_EQ(song.size, 9);
    EXPECT_GT(song.verified_ms, 0);
    auto file = store_->find_file(song.file);
    ASSERT_TRUE(file.ok() && file.value());
    EXPECT_EQ(file.value()->media_type, "audio/flac");
    EXPECT_TRUE(is_blake3_text(file.value()->content_hash));
    auto asset = store_->find_asset(file.value()->asset);
    ASSERT_TRUE(asset.ok() && asset.value());
    EXPECT_EQ(asset.value()->title, "Song");
    EXPECT_EQ(asset.value()->kind, AssetKind::audio);
    const Replica clip = replica_at("Video/Clip.mp4");
    auto clip_file = store_->find_file(clip.file);
    ASSERT_TRUE(clip_file.ok() && clip_file.value());
    auto clip_asset = store_->find_asset(clip_file.value()->asset);
    ASSERT_TRUE(clip_asset.ok() && clip_asset.value());
    EXPECT_EQ(clip_asset.value()->kind, AssetKind::video);

    auto again = scan(registering(true));
    EXPECT_EQ(again.unchanged, 2);
    EXPECT_EQ(again.registered, 0);
    auto count = store_->asset_count();
    ASSERT_TRUE(count.ok());
    EXPECT_EQ(count.value(), 2);
}

/// A different size makes a replica changed. With hashes, the same content makes it present again
/// and different content makes it corrupt. A file that goes is missing, and comes back present.
TEST_P(Scan, ChangedCorruptMissing) {
    write_file(root_.path(), "a.wav", "original");
    scan(registering(true));
    const auto path = root_.path() / "a.wav";
    const auto old_time = std::filesystem::last_write_time(path);

    write_file(root_.path(), "a.wav", "changed content");
    auto changed = scan();
    EXPECT_EQ(changed.changed, 1);
    EXPECT_EQ(replica_at("a.wav").state, ReplicaState::changed);

    ScanOptions hashed;
    hashed.hash = true;
    auto corrupt = scan(hashed);
    EXPECT_EQ(corrupt.corrupt, 1);
    EXPECT_EQ(replica_at("a.wav").state, ReplicaState::corrupt);

    write_file(root_.path(), "a.wav", "original");
    auto restored = scan(hashed);
    EXPECT_EQ(restored.restored, 1);
    EXPECT_EQ(replica_at("a.wav").state, ReplicaState::present);

    std::filesystem::last_write_time(path, old_time);
    scan(hashed);
    const Replica before = replica_at("a.wav");
    std::filesystem::remove(path);
    auto missing = scan();
    EXPECT_EQ(missing.missing, 1);
    EXPECT_EQ(replica_at("a.wav").state, ReplicaState::missing);

    write_file(root_.path(), "a.wav", "original");
    std::filesystem::last_write_time(path, old_time);
    auto back = scan();
    EXPECT_EQ(back.restored, 1);
    const Replica after = replica_at("a.wav");
    EXPECT_EQ(after.state, ReplicaState::present);
    EXPECT_EQ(after.size, before.size);
}

/// A missing replica and a new file with the same size and hash is a rename: the replica moves.
TEST_P(Scan, Move) {
    write_file(root_.path(), "Old/Name.flac", "same content");
    write_file(root_.path(), "Other.flac", "other content");
    scan(registering(true));
    const Replica before = replica_at("Old/Name.flac");
    std::filesystem::create_directories(root_.path() / "New");
    std::filesystem::rename(root_.path() / "Old" / "Name.flac", root_.path() / "New" / "Name.flac");
    auto moved = scan(registering(false));
    EXPECT_EQ(moved.moved, 1);
    EXPECT_EQ(moved.missing, 0);
    EXPECT_EQ(moved.registered, 0);
    const Replica after = replica_at("New/Name.flac");
    EXPECT_EQ(after.id, before.id);
    EXPECT_EQ(after.state, ReplicaState::present);
    auto old = store_->find_replica(nas_, "Old/Name.flac");
    ASSERT_TRUE(old.ok());
    EXPECT_FALSE(old.value());
}

/// A mount with no marker is offline: the scan gives an error and changes nothing.
TEST_P(Scan, OfflineChangesNothing) {
    write_file(root_.path(), "a.flac");
    scan(registering(false));
    std::filesystem::remove(root_.path() / "a.flac");
    std::filesystem::remove(root_.path() / std::string(marker_file_name));
    auto offline = scan_storage(*store_, nas_, host_);
    ASSERT_FALSE(offline.ok());
    EXPECT_EQ(offline.error().code, ErrorCode::io);
    EXPECT_EQ(replica_at("a.flac").state, ReplicaState::present);

    auto verified = verify_storage(*store_, nas_, host_);
    ASSERT_FALSE(verified.ok());
    EXPECT_EQ(verified.error().code, ErrorCode::io);

    const HostId other = add_host(*store_, "Other");
    auto no_mount = scan_storage(*store_, nas_, other);
    ASSERT_FALSE(no_mount.ok());
    EXPECT_EQ(no_mount.error().code, ErrorCode::not_found);
}

/// Part files older than the limit go. Newer part files and names that start with ".deckcast" stay
/// and are not new files. A read-only storage keeps its part files.
TEST_P(Scan, PartFiles) {
    write_file(root_.path(), "old.flac.deckcast-part");
    write_file(root_.path(), "new.flac.deckcast-part");
    write_file(root_.path(), ".deckcast-cache/index.json");
    const auto old_path = root_.path() / "old.flac.deckcast-part";
    std::filesystem::last_write_time(old_path, std::filesystem::last_write_time(old_path) - std::chrono::hours(2));
    auto storage = store_->find_storage(nas_);
    ASSERT_TRUE(storage.ok() && storage.value());
    Storage read_only = *storage.value();
    read_only.read_only = true;
    ASSERT_TRUE(store_->update_storage(read_only).ok());
    auto kept = scan();
    EXPECT_EQ(kept.part_files_removed, 0);
    EXPECT_TRUE(std::filesystem::exists(old_path));

    ASSERT_TRUE(store_->update_storage(*storage.value()).ok());
    auto report = scan();
    EXPECT_EQ(report.files, 0);
    EXPECT_TRUE(report.new_files.empty());
    EXPECT_EQ(report.part_files_removed, 1);
    EXPECT_FALSE(std::filesystem::exists(old_path));
    EXPECT_TRUE(std::filesystem::exists(root_.path() / "new.flac.deckcast-part"));
}

/// The scan warns about names that Windows cannot open, and names that differ only in case.
TEST_P(Scan, Warnings) {
#if !defined(_WIN32)
    // Windows cannot make this file: "con" is a device name there.
    write_file(root_.path(), "con.flac");
#endif
    write_file(root_.path(), "Song.flac");
    write_file(root_.path(), "song.flac");
    const bool case_counts = !std::filesystem::equivalent(root_.path() / "Song.flac", root_.path() / "song.flac");
    auto report = scan();
    auto has = [&](const std::string& part) {
        for (const auto& w : report.warnings) {
            if (w.find(part) != std::string::npos) {
                return true;
            }
        }
        return false;
    };
#if !defined(_WIN32)
    EXPECT_TRUE(has("con.flac"));
#endif
    EXPECT_EQ(has("differ only in case"), case_counts);
}

/// A progress callback that gives false stops the write step after the first batch.
TEST_P(Scan, Cancel) {
    for (int i = 0; i < 5; ++i) {
        write_file(root_.path(), "f" + std::to_string(i) + ".flac");
    }
    ScanOptions options = registering(false);
    options.batch_rows = 2;
    int calls = 0;
    options.progress = [&](s64, s64 total) {
        ++calls;
        return total == 0;
    };
    auto report = scan(options);
    EXPECT_TRUE(report.cancelled);
    EXPECT_EQ(calls, 1);
    auto count = store_->asset_count();
    ASSERT_TRUE(count.ok());
    EXPECT_EQ(count.value(), 2);
}

/// verify_storage() sets the hash of a file that has none, finds corrupt and missing replicas, and
/// verify_replica() checks one replica.
TEST_P(Scan, Verify) {
    write_file(root_.path(), "a.flac", "aaaa");
    write_file(root_.path(), "b.flac", "bbbb");
    write_file(root_.path(), "c.flac", "cccc");
    scan(registering(false));
    auto first = verify_storage(*store_, nas_, host_);
    ASSERT_TRUE(first.ok()) << first.error().message;
    EXPECT_EQ(first.value().checked, 3);
    EXPECT_EQ(first.value().ok, 3);
    EXPECT_EQ(first.value().filled, 3);
    const Replica a = replica_at("a.flac");
    EXPECT_GT(a.verified_ms, 0);
    auto a_file = store_->find_file(a.file);
    ASSERT_TRUE(a_file.ok() && a_file.value());
    EXPECT_TRUE(is_blake3_text(a_file.value()->content_hash));

    write_file(root_.path(), "b.flac", "BBBB");
    std::filesystem::remove(root_.path() / "c.flac");
    auto second = verify_storage(*store_, nas_, host_);
    ASSERT_TRUE(second.ok()) << second.error().message;
    EXPECT_EQ(second.value().ok, 1);
    EXPECT_EQ(second.value().corrupt, 1);
    EXPECT_EQ(second.value().missing, 1);
    EXPECT_EQ(replica_at("b.flac").state, ReplicaState::corrupt);
    EXPECT_EQ(replica_at("c.flac").state, ReplicaState::missing);

    write_file(root_.path(), "b.flac", "bbbb");
    auto one = verify_replica(*store_, replica_at("b.flac").id, host_);
    ASSERT_TRUE(one.ok()) << one.error().message;
    EXPECT_EQ(one.value(), ReplicaState::present);

    VerifyOptions recent;
    recent.older_than_ms = 1;
    auto none = verify_storage(*store_, nas_, host_, recent);
    ASSERT_TRUE(none.ok());
    EXPECT_EQ(none.value().checked, 0);
}

INSTANTIATE_TEST_SUITE_P(Backends, Scan, dc::assets::test::all_backends(), dc::assets::test::backend_name);

/// The kind and MIME type come from the extension, case ignored.
TEST(KindOfPath, Extensions) {
    EXPECT_EQ(kind_of_path("a/b.FLAC"), (std::pair{AssetKind::audio, std::string("audio/flac")}));
    EXPECT_EQ(kind_of_path("clip.mov").first, AssetKind::video);
    EXPECT_EQ(kind_of_path("logo.png").first, AssetKind::image);
    EXPECT_EQ(kind_of_path("lower-third/index.html").first, AssetKind::graphics);
    EXPECT_EQ(kind_of_path("script.pdf").first, AssetKind::document);
    EXPECT_EQ(kind_of_path("captions.en.vtt").first, AssetKind::data);
    EXPECT_EQ(kind_of_path("noext"), (std::pair{AssetKind::other, std::string("application/octet-stream")}));
    EXPECT_EQ(kind_of_path(".hidden").first, AssetKind::other);
}

}  // namespace
