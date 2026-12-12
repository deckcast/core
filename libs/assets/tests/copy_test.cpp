// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/assets/copy.hpp>
#include <deckcast/assets/hash.hpp>
#include <deckcast/assets/paths.hpp>
#include <deckcast/assets/scan.hpp>
#include <deckcast/assets/store.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <sstream>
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

/// Gives the content of a file.
std::string read_text(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

/// Runs the copy tests on each back end.
class Copy : public dc::assets::test::BackendTest {
protected:
    /// Opens the store and makes one host with three online mounts: a NAS (priority 10), an archive
    /// (priority 50) and a cache that the host owns.
    void SetUp() override {
        BackendTest::SetUp();
        if (IsSkipped() || HasFatalFailure()) {
            return;
        }
        store_ = open_store();
        ASSERT_TRUE(store_);
        host_ = add_host(*store_, "Engine 1");
        nas_ = add_storage(*store_, "NAS", StorageKind::network, purpose_library, 10);
        archive_ = add_storage(*store_, "Archive", StorageKind::network, purpose_archive, 50);
        cache_ = add_storage(*store_, "Cache", StorageKind::local, purpose_cache, 100, host_);
        for (auto [storage, folder] :
             {std::pair{nas_, &nas_root_}, {archive_, &archive_root_}, {cache_, &cache_root_}}) {
            ASSERT_TRUE(store_->prepare_root(storage, folder->path()).ok());
            ASSERT_TRUE(store_->set_mount(Mount{host_, storage, folder->utf8()}).ok());
        }
        ASSERT_TRUE(store_->check_mounts(host_).ok());
        options_.cache.min_free_fraction = 0;
    }

    /// Writes a file on a storage and registers it with a scan with hashes. Gives its file ID.
    FileId add_on(StorageId storage, const TempFolder& root, const std::string& rel_path, const std::string& text) {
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

    /// Adds a replica of a file that is already on a storage, as a copy outside DeckCast would.
    void add_copy(FileId file, StorageId storage, const TempFolder& root, const std::string& rel_path,
                  const std::string& text) {
        write_file(root.path(), rel_path, text);
        Replica r;
        r.file = file;
        r.storage = storage;
        r.rel_path = rel_path;
        r.size = static_cast<s64>(text.size());
        ASSERT_TRUE(store_->add_replica(r).ok());
    }

    /// Plans the copies of files to a storage, and fails the test when that fails.
    CopyPlan plan(StorageId target, const std::vector<FileId>& files, const PlanOptions& options = {}) {
        auto p = plan_copies(*store_, target, files, options);
        EXPECT_TRUE(p.ok()) << (p.ok() ? "" : p.error().message);
        return p.ok() ? p.value() : CopyPlan{};
    }

    /// Gives the replica of a file on a storage. Fails the test when it does not exist.
    Replica replica_of(FileId file, StorageId storage) {
        auto all = store_->replicas(file);
        EXPECT_TRUE(all.ok());
        for (const auto& r : all.value()) {
            if (r.storage == storage) {
                return r;
            }
        }
        ADD_FAILURE() << "No replica of the file on the storage.";
        return {};
    }

    std::unique_ptr<AssetStore> store_;  ///< The store.
    HostId host_{0};                     ///< The host.
    StorageId nas_{0};                   ///< The NAS.
    StorageId archive_{0};               ///< The archive.
    StorageId cache_{0};                 ///< The cache of the host.
    TempFolder nas_root_;                ///< The root of the NAS.
    TempFolder archive_root_;            ///< The root of the archive.
    TempFolder cache_root_;              ///< The root of the cache.
    CopyOptions options_;                ///< The copy options, with no minimum free space.
};

/// A plan to a cache uses the asset form. The copy makes the replica present, with the content and
/// the time of the source, and resolve then gives the cache.
TEST_P(Copy, PlanAndCopy) {
    const FileId file = add_on(nas_, nas_root_, "Music/Song.flac", "song data");
    auto p = plan(cache_, {file});
    ASSERT_EQ(p.jobs.size(), 1U);
    auto asset_file = store_->find_file(file);
    ASSERT_TRUE(asset_file.ok() && asset_file.value());
    auto asset = store_->find_asset(asset_file.value()->asset);
    ASSERT_TRUE(asset.ok() && asset.value());
    EXPECT_EQ(p.jobs[0].rel_path, asset.value()->uuid + "/original.flac");
    EXPECT_EQ(p.jobs[0].size, 9);
    EXPECT_EQ(replica_of(file, cache_).state, ReplicaState::pending);

    auto copied = run_copy(*store_, p.jobs[0].replica, host_, options_);
    ASSERT_TRUE(copied.ok()) << copied.error().message;
    EXPECT_EQ(copied.value().source, nas_);
    EXPECT_EQ(copied.value().bytes, 9);
    const Replica on_cache = replica_of(file, cache_);
    EXPECT_EQ(on_cache.state, ReplicaState::present);
    EXPECT_GT(on_cache.verified_ms, 0);
    EXPECT_GT(on_cache.last_used_ms, 0);
    const auto copy_path = join_root(cache_root_.utf8(), p.jobs[0].rel_path);
    EXPECT_EQ(read_text(copy_path), "song data");
    EXPECT_EQ(std::filesystem::last_write_time(copy_path),
              std::filesystem::last_write_time(nas_root_.path() / "Music" / "Song.flac"));
    EXPECT_FALSE(std::filesystem::exists(copy_path.string() + ".deckcast-part"));
    auto resolved = store_->resolve(file, host_);
    ASSERT_TRUE(resolved.ok());
    EXPECT_EQ(resolved.value().storage, cache_);

    auto again = plan(cache_, {file});
    EXPECT_TRUE(again.jobs.empty());
    EXPECT_EQ(again.present, (std::vector<FileId>{file}));
    auto twice = run_copy(*store_, p.jobs[0].replica, host_, options_);
    ASSERT_FALSE(twice.ok());
    EXPECT_EQ(twice.error().code, ErrorCode::conflict);

    // A scan of the cache finds the copy unchanged.
    auto scanned = scan_storage(*store_, cache_, host_);
    ASSERT_TRUE(scanned.ok());
    EXPECT_EQ(scanned.value().unchanged, 1);
}

/// A plan to a storage that is not a cache keeps the path of the source, unless a different file
/// uses that path. A file with no present replica has no source. Pins go on the replica.
TEST_P(Copy, PlanPaths) {
    const FileId song = add_on(nas_, nas_root_, "Music/a.flac", "aaaa");
    const FileId other = add_on(archive_, archive_root_, "Music/a.flac", "other");
    const FileId song2 = add_on(nas_, nas_root_, "Music/b.flac", "bbbb");
    PlanOptions pinned;
    pinned.pin_until_ms = 4102444800000;
    auto p = plan(archive_, {song, song2, other}, pinned);
    ASSERT_EQ(p.jobs.size(), 2U);
    EXPECT_NE(p.jobs[0].rel_path, "Music/a.flac");
    EXPECT_TRUE(p.jobs[0].rel_path.ends_with("/original.flac"));
    EXPECT_EQ(p.jobs[1].rel_path, "Music/b.flac");
    EXPECT_EQ(p.present, (std::vector<FileId>{other}));
    EXPECT_EQ(replica_of(song2, archive_).pinned_until_ms, 4102444800000);

    ASSERT_TRUE(store_->set_replica_state(replica_of(song2, nas_).id, ReplicaState::missing).ok());
    ASSERT_TRUE(store_->remove_replica(replica_of(song2, archive_).id).ok());
    auto none = plan(cache_, {song2});
    EXPECT_TRUE(none.jobs.empty());
    EXPECT_EQ(none.no_source, (std::vector<FileId>{song2}));

    auto read_only = store_->find_storage(nas_);
    ASSERT_TRUE(read_only.ok() && read_only.value());
    Storage s = *read_only.value();
    s.read_only = true;
    ASSERT_TRUE(store_->update_storage(s).ok());
    const std::vector<FileId> files{song};
    auto refused = plan_copies(*store_, nas_, files);
    ASSERT_FALSE(refused.ok());
    EXPECT_EQ(refused.error().code, ErrorCode::invalid_argument);
}

/// A source whose copy has a different hash becomes corrupt, and the copier uses the next source.
TEST_P(Copy, CorruptSource) {
    const FileId file = add_on(nas_, nas_root_, "a.wav", "good data");
    add_copy(file, archive_, archive_root_, "a.wav", "good data");
    write_file(nas_root_.path(), "a.wav", "bad! data");
    auto p = plan(cache_, {file});
    ASSERT_EQ(p.jobs.size(), 1U);
    auto copied = run_copy(*store_, p.jobs[0].replica, host_, options_);
    ASSERT_TRUE(copied.ok()) << copied.error().message;
    EXPECT_EQ(copied.value().source, archive_);
    EXPECT_EQ(copied.value().warnings.size(), 1U);
    EXPECT_EQ(replica_of(file, nas_).state, ReplicaState::corrupt);
    EXPECT_EQ(read_text(join_root(cache_root_.utf8(), p.jobs[0].rel_path)), "good data");

    // With no good source, the replica is pending again.
    write_file(archive_root_.path(), "a.wav", "bad! data");
    ASSERT_TRUE(store_->remove_replica(replica_of(file, cache_).id).ok());
    auto again = plan(cache_, {file});
    ASSERT_EQ(again.jobs.size(), 1U);
    auto failed = run_copy(*store_, again.jobs[0].replica, host_, options_);
    ASSERT_FALSE(failed.ok());
    EXPECT_EQ(failed.error().code, ErrorCode::io);
    EXPECT_EQ(replica_of(file, cache_).state, ReplicaState::pending);
}

/// A file with no hash gets the hash of its copy. A stop leaves the replica pending with no part.
TEST_P(Copy, NoHashAndCancel) {
    write_file(nas_root_.path(), "x.flac", "xxxx");
    ScanOptions no_hash;
    no_hash.register_new = true;
    ASSERT_TRUE(scan_storage(*store_, nas_, host_, no_hash).ok());
    auto replica = store_->find_replica(nas_, "x.flac");
    ASSERT_TRUE(replica.ok() && replica.value());
    const FileId file = replica.value()->file;

    auto p = plan(cache_, {file});
    ASSERT_EQ(p.jobs.size(), 1U);
    std::atomic<bool> stop{true};
    CopyOptions stopped = options_;
    stopped.cancel = &stop;
    auto cancelled = run_copy(*store_, p.jobs[0].replica, host_, stopped);
    ASSERT_FALSE(cancelled.ok());
    EXPECT_EQ(cancelled.error().code, ErrorCode::conflict);
    EXPECT_EQ(replica_of(file, cache_).state, ReplicaState::pending);
    EXPECT_FALSE(
        std::filesystem::exists(join_root(cache_root_.utf8(), p.jobs[0].rel_path).string() + ".deckcast-part"));

    auto copied = run_copy(*store_, p.jobs[0].replica, host_, options_);
    ASSERT_TRUE(copied.ok()) << copied.error().message;
    auto updated = store_->find_file(file);
    ASSERT_TRUE(updated.ok() && updated.value());
    EXPECT_TRUE(is_blake3_text(updated.value()->content_hash));
}

/// The cache removes the replica that was used least recently to keep its quota. It never removes
/// a pinned replica or the only readable copy of a file.
TEST_P(Copy, CacheQuota) {
    auto cache = store_->find_storage(cache_);
    ASSERT_TRUE(cache.ok() && cache.value());
    Storage s = *cache.value();
    s.quota_bytes = 10;
    ASSERT_TRUE(store_->update_storage(s).ok());
    const FileId one = add_on(nas_, nas_root_, "one.flac", "111111");
    const FileId two = add_on(nas_, nas_root_, "two.flac", "222222");
    const FileId three = add_on(nas_, nas_root_, "three.flac", "333333");

    auto p1 = plan(cache_, {one});
    ASSERT_TRUE(run_copy(*store_, p1.jobs.at(0).replica, host_, options_).ok());
    ASSERT_TRUE(store_->touch_replica(replica_of(one, cache_).id, 1000).ok());
    auto p2 = plan(cache_, {two});
    auto second = run_copy(*store_, p2.jobs.at(0).replica, host_, options_);
    ASSERT_TRUE(second.ok()) << second.error().message;
    EXPECT_EQ(second.value().evicted, 1);
    auto gone = store_->replicas(one);
    ASSERT_TRUE(gone.ok());
    EXPECT_EQ(gone.value().size(), 1U);
    EXPECT_FALSE(std::filesystem::exists(join_root(cache_root_.utf8(), p1.jobs[0].rel_path)));

    // Pinned: no room for three.
    ASSERT_TRUE(store_->pin_replica(replica_of(two, cache_).id, 4102444800000).ok());
    auto p3 = plan(cache_, {three});
    auto full = run_copy(*store_, p3.jobs.at(0).replica, host_, options_);
    ASSERT_FALSE(full.ok());
    EXPECT_EQ(full.error().code, ErrorCode::conflict);
    EXPECT_EQ(replica_of(three, cache_).state, ReplicaState::pending);

    // Not pinned, but the only readable copy: still no room.
    ASSERT_TRUE(store_->pin_replica(replica_of(two, cache_).id, 0).ok());
    ASSERT_TRUE(store_->set_replica_state(replica_of(two, nas_).id, ReplicaState::missing).ok());
    auto room = make_room(*store_, cache_, host_, 6, options_.cache);
    ASSERT_TRUE(room.ok()) << room.error().message;
    EXPECT_FALSE(room.value().enough);
    EXPECT_EQ(room.value().removed, 0);
    EXPECT_EQ(room.value().used_bytes, 6);
}

/// A bundle is copied as a folder, and its hash is the hash of its manifest.
TEST_P(Copy, Bundle) {
    write_file(nas_root_.path(), "Templates/Lower/index.html", "<html></html>");
    write_file(nas_root_.path(), "Templates/Lower/js/app.js", "run();");
    const auto folder = nas_root_.path() / "Templates" / "Lower";
    auto manifest = bundle_manifest(folder);
    ASSERT_TRUE(manifest.ok()) << manifest.error().message;
    auto index_hash = hash_file(folder / "index.html");
    auto js_hash = hash_file(folder / "js" / "app.js");
    ASSERT_TRUE(index_hash.ok() && js_hash.ok());
    EXPECT_EQ(manifest.value(), "index.html\t13\t" + index_hash.value() + "\njs/app.js\t6\t" + js_hash.value() + "\n");
    auto hash = bundle_hash(folder);
    ASSERT_TRUE(hash.ok());

    auto asset = store_->add_asset(Asset{0, {}, AssetKind::graphics, "Lower third", AssetState::active, 0, 0});
    ASSERT_TRUE(asset.ok());
    AssetFile file;
    file.asset = asset.value();
    file.media_type = "text/html";
    file.size = 19;
    file.content_hash = hash.value();
    file.is_bundle = true;
    auto file_id = store_->add_file(file);
    ASSERT_TRUE(file_id.ok());
    Replica on_nas;
    on_nas.file = file_id.value();
    on_nas.storage = nas_;
    on_nas.rel_path = "Templates/Lower";
    ASSERT_TRUE(store_->add_replica(on_nas).ok());

    auto p = plan(cache_, {file_id.value()});
    ASSERT_EQ(p.jobs.size(), 1U);
    EXPECT_TRUE(p.jobs[0].bundle);
    EXPECT_TRUE(p.jobs[0].rel_path.ends_with("/original"));
    auto copied = run_copy(*store_, p.jobs[0].replica, host_, options_);
    ASSERT_TRUE(copied.ok()) << copied.error().message;
    EXPECT_EQ(copied.value().bytes, 19);
    const auto copy = join_root(cache_root_.utf8(), p.jobs[0].rel_path);
    EXPECT_EQ(read_text(copy / "js" / "app.js"), "run();");
    auto copy_hash = bundle_hash(copy);
    ASSERT_TRUE(copy_hash.ok());
    EXPECT_EQ(copy_hash.value(), hash.value());
    auto verified = verify_replica(*store_, replica_of(file_id.value(), cache_).id, host_);
    ASSERT_TRUE(verified.ok()) << verified.error().message;
    EXPECT_EQ(verified.value(), ReplicaState::present);

    // A scan does not look into the bundle.
    auto scanned = scan_storage(*store_, cache_, host_);
    ASSERT_TRUE(scanned.ok());
    EXPECT_TRUE(scanned.value().new_files.empty());
}

/// run_copies() runs each job and counts the failures.
TEST_P(Copy, RunCopies) {
    const FileId a = add_on(nas_, nas_root_, "a.flac", "aaaa");
    const FileId b = add_on(nas_, nas_root_, "b.flac", "bbbb");
    auto p = plan(cache_, {a, b});
    ASSERT_EQ(p.jobs.size(), 2U);
    std::filesystem::remove(nas_root_.path() / "b.flac");
    auto report = run_copies(*store_, p.jobs, host_, options_);
    ASSERT_TRUE(report.ok());
    EXPECT_EQ(report.value().copied, 1);
    EXPECT_EQ(report.value().failed, 1);
    EXPECT_EQ(report.value().bytes, 4);
    EXPECT_EQ(report.value().errors.size(), 1U);
}

INSTANTIATE_TEST_SUITE_P(Backends, Copy, dc::assets::test::all_backends(), dc::assets::test::backend_name);

}  // namespace
