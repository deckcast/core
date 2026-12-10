// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/assets/content.hpp>
#include <deckcast/assets/copy.hpp>
#include <deckcast/assets/hash.hpp>
#include <deckcast/assets/identity.hpp>
#include <deckcast/assets/ingest.hpp>
#include <deckcast/assets/object.hpp>
#include <deckcast/assets/paths.hpp>
#include <deckcast/assets/scan.hpp>
#include <deckcast/assets/storage_files.hpp>
#include <deckcast/assets/store.hpp>

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "assets_test_util.hpp"
#include "fake_s3.hpp"

namespace {

using dc::ErrorCode;
using namespace dc::assets;  // NOLINT(google-build-using-namespace): the test uses many names.
using dc::assets::test::add_host;
using dc::assets::test::add_storage;
using dc::assets::test::FakeS3;
using dc::assets::test::TempFolder;
using dc::assets::test::write_file;

/// Gives the content of a file.
std::string read_text(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

/// Gives the metadata value of an object, or an empty string.
std::string meta(const dc::assets::test::FakeObject& object, const std::string& name) {
    for (const auto& [n, v] : object.metadata) {
        if (n == name) {
            return v;
        }
    }
    return {};
}

/// The part size of the tests: the minimum of the API, so that a test file of two parts is small.
constexpr std::int64_t part_bytes = std::int64_t{5} << 20U;

/// Runs the object storage tests on each back end, with an S3 service in memory.
class ObjectStorage : public dc::assets::test::BackendTest {
protected:
    /// Opens the store and makes one host with an online NAS mount, an online cache, and a mount of
    /// the object storage "Bucket" (prefix "media/") with the credential profile "media".
    void SetUp() override {
        BackendTest::SetUp();
        if (IsSkipped() || HasFatalFailure()) {
            return;
        }
        store_ = open_store();
        ASSERT_TRUE(store_);
        host_ = add_host(*store_, "Engine 1");
        nas_ = add_storage(*store_, "NAS", StorageKind::network, purpose_library, 10);
        cache_ = add_storage(*store_, "Cache", StorageKind::local, purpose_cache, 100, host_);
        bucket_ = add_storage(*store_, "Bucket", StorageKind::object, purpose_library | purpose_archive,
                              object_storage_priority);
        for (auto [storage, folder] : {std::pair{nas_, &nas_root_}, {cache_, &cache_root_}}) {
            ASSERT_TRUE(store_->prepare_root(storage, folder->path()).ok());
            ASSERT_TRUE(store_->set_mount(Mount{host_, storage, folder->utf8()}).ok());
        }
        ASSERT_TRUE(store_->check_mounts(host_).ok());
        location_.storage = bucket_;
        location_.endpoint = "http://s3.test";
        location_.bucket = "deckcast";
        location_.prefix = "media/";
        ASSERT_TRUE(store_->set_object_store(location_).ok());
        ASSERT_TRUE(store_->set_mount(Mount{host_, bucket_, "media"}).ok());
        ObjectAccessOptions options;
        options.credentials = [](std::string_view profile) -> dc::Result<dc::object::Credentials> {
            if (profile != "media") {
                return dc::fail(ErrorCode::not_found, "No keys for the profile");
            }
            return dc::object::Credentials{"id", "secret", ""};
        };
        options.s3.retry.max_attempts = 1;
        options.part_bytes = part_bytes;
        access_ = std::make_unique<ObjectAccess>(*store_, s3_, host_, options);
        copy_options_.cache.min_free_fraction = 0;
    }

    /// Writes the marker object and checks the object mounts.
    void go_online() {
        auto prepared = prepare_object_root(*store_, *access_, bucket_);
        ASSERT_TRUE(prepared.ok()) << prepared.error().message;
        auto checked = check_object_mounts(*store_, *access_);
        ASSERT_TRUE(checked.ok()) << checked.error().message;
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

    /// Plans the copy of one file to a storage and gives the job.
    CopyJob plan_one(FileId file, StorageId target) {
        auto p = plan_copies(*store_, target, std::vector<FileId>{file});
        EXPECT_TRUE(p.ok()) << (p.ok() ? "" : p.error().message);
        EXPECT_EQ(p.ok() ? p.value().jobs.size() : 0U, 1U);
        return p.ok() && !p.value().jobs.empty() ? p.value().jobs[0] : CopyJob{};
    }

    /// Gives the mount state of a storage on the host.
    MountState state_of(StorageId storage) {
        auto mounts = store_->mounts(host_);
        EXPECT_TRUE(mounts.ok());
        for (const auto& m : mounts.value()) {
            if (m.storage == storage) {
                return m.state;
            }
        }
        return MountState::unknown;
    }

    FakeS3 s3_;                             ///< The S3 service.
    std::unique_ptr<AssetStore> store_;     ///< The store.
    std::unique_ptr<ObjectAccess> access_;  ///< The object access of the host.
    HostId host_{0};                        ///< The host.
    StorageId nas_{0};                      ///< The NAS.
    StorageId cache_{0};                    ///< The cache of the host.
    StorageId bucket_{0};                   ///< The object storage.
    ObjectStore location_;                  ///< The location of the object storage.
    TempFolder nas_root_;                   ///< The root of the NAS.
    TempFolder cache_root_;                 ///< The root of the cache.
    CopyOptions copy_options_;              ///< The copy options, with no minimum free space.
};

/// The location of an object storage is kept, checked and removed with the storage.
TEST_P(ObjectStorage, Location) {
    auto found = store_->find_object_store(bucket_);
    ASSERT_TRUE(found.ok() && found.value());
    EXPECT_EQ(*found.value(), location_);
    ObjectStore changed = location_;
    changed.region = "eu-west-1";
    changed.path_style = false;
    changed.checksums = false;
    changed.conditional_writes = false;
    changed.storage_class = "STANDARD_IA";
    changed.encryption = "AES256";
    ASSERT_TRUE(store_->set_object_store(changed).ok());
    EXPECT_EQ(*store_->find_object_store(bucket_).value(), changed);

    ObjectStore bad = location_;
    bad.storage = nas_;
    EXPECT_EQ(store_->set_object_store(bad).error().code, ErrorCode::invalid_argument);
    bad = location_;
    bad.endpoint = "s3.test";
    EXPECT_EQ(store_->set_object_store(bad).error().code, ErrorCode::invalid_argument);
    bad = location_;
    bad.prefix = "media";
    EXPECT_EQ(store_->set_object_store(bad).error().code, ErrorCode::invalid_argument);
    bad.prefix = "/media/";
    EXPECT_EQ(store_->set_object_store(bad).error().code, ErrorCode::invalid_argument);
    bad = location_;
    bad.bucket.clear();
    EXPECT_EQ(store_->set_object_store(bad).error().code, ErrorCode::invalid_argument);
    EXPECT_FALSE(store_->find_object_store(nas_).value().has_value());

    ASSERT_TRUE(store_->remove_storage(bucket_).ok());
    EXPECT_FALSE(store_->find_object_store(bucket_).value().has_value());
}

/// The mount check reads the marker object: offline before it exists and when the service cannot be
/// reached, online after prepare_object_root(), mismatch for the marker of another storage. The
/// mount check of the disks does not change the object mount.
TEST_P(ObjectStorage, Mounts) {
    auto checked = check_object_mounts(*store_, *access_);
    ASSERT_TRUE(checked.ok()) << checked.error().message;
    ASSERT_EQ(checked.value().size(), 1U);
    EXPECT_EQ(checked.value()[0].state, MountState::offline);
    EXPECT_EQ(state_of(bucket_), MountState::offline);

    go_online();
    EXPECT_EQ(state_of(bucket_), MountState::online);
    ASSERT_TRUE(s3_.objects.contains("media/.deckcast-storage.json"));
    auto marker = parse_marker(s3_.objects["media/.deckcast-storage.json"].body);
    ASSERT_TRUE(marker.ok());
    EXPECT_EQ(marker.value().storage_uuid, store_->find_storage(bucket_).value()->uuid);
    EXPECT_TRUE(prepare_object_root(*store_, *access_, bucket_).ok());  // The same marker again.
    ASSERT_TRUE(store_->check_mounts(host_).ok());
    EXPECT_EQ(state_of(bucket_), MountState::online);

    // A second storage at the same place.
    const StorageId other = add_storage(*store_, "Other", StorageKind::object);
    ObjectStore same = location_;
    same.storage = other;
    ASSERT_TRUE(store_->set_object_store(same).ok());
    ASSERT_TRUE(store_->set_mount(Mount{host_, other, "media"}).ok());
    EXPECT_EQ(prepare_object_root(*store_, *access_, other).error().code, ErrorCode::conflict);
    ASSERT_TRUE(check_object_mounts(*store_, *access_).ok());
    EXPECT_EQ(state_of(other), MountState::mismatch);

    s3_.offline = true;
    ASSERT_TRUE(check_object_mounts(*store_, *access_).ok());
    EXPECT_EQ(state_of(bucket_), MountState::offline);

    // A profile with no keys is offline too, with the reason.
    ASSERT_TRUE(store_->set_mount(Mount{host_, bucket_, "unknown"}).ok());
    access_->forget();
    s3_.offline = false;
    auto no_keys = check_object_mounts(*store_, *access_);
    ASSERT_TRUE(no_keys.ok());
    EXPECT_EQ(no_keys.value()[0].state, MountState::offline);
    EXPECT_NE(no_keys.value()[0].message.find("No keys"), std::string::npos);
}

/// A copy to the object storage writes the object with its hash in the metadata, and resolve does
/// not give it. A copy back to the cache reads the object when no disk replica is readable.
TEST_P(ObjectStorage, UploadAndDownload) {
    go_online();
    const FileId file = add_on_nas("Music/Song One.flac", "song data");
    const CopyJob up = plan_one(file, bucket_);
    EXPECT_EQ(up.rel_path, "Music/Song One.flac");
    auto report = run_object_copies(*store_, *access_, std::vector<CopyJob>{up}, copy_options_);
    ASSERT_TRUE(report.ok()) << report.error().message;
    ASSERT_EQ(report.value().copied, 1) << (report.value().errors.empty() ? "" : report.value().errors[0]);
    const auto& object = s3_.objects.at("media/Music/Song One.flac");
    EXPECT_EQ(object.body, "song data");
    const auto asset_file = store_->find_file(file).value().value();
    EXPECT_EQ(meta(object, std::string(blake3_metadata)), asset_file.content_hash);
    const Replica on_bucket = replica_of(file, bucket_);
    EXPECT_EQ(on_bucket.state, ReplicaState::present);
    EXPECT_EQ(on_bucket.size, 9);
    EXPECT_EQ(on_bucket.mtime, object.modified_ms / 1000);
    EXPECT_GT(on_bucket.verified_ms, 0);

    auto resolved = store_->resolve(file, host_);
    ASSERT_TRUE(resolved.ok());
    EXPECT_EQ(resolved.value().storage, nas_);
    auto sources = store_->sources(file);
    ASSERT_TRUE(sources.ok());
    ASSERT_EQ(sources.value().size(), 2U);
    EXPECT_EQ(sources.value().back().storage, bucket_);

    // The NAS copy goes. The cache gets its copy from the object storage.
    ASSERT_TRUE(store_->set_replica_state(replica_of(file, nas_).id, ReplicaState::missing).ok());
    EXPECT_EQ(store_->resolve(file, host_).error().code, ErrorCode::not_found);
    const CopyJob down = plan_one(file, cache_);
    auto copied = run_object_copy(*store_, *access_, down.replica, copy_options_);
    ASSERT_TRUE(copied.ok()) << copied.error().message;
    EXPECT_EQ(copied.value().source, bucket_);
    EXPECT_EQ(copied.value().bytes, 9);
    const auto path = join_root(cache_root_.utf8(), down.rel_path);
    EXPECT_EQ(read_text(path), "song data");
    EXPECT_FALSE(std::filesystem::exists(path.string() + ".deckcast-part"));
    EXPECT_EQ(replica_of(file, cache_).state, ReplicaState::present);
    EXPECT_EQ(store_->resolve(file, host_).value().storage, cache_);

    // A presigned URL of the object.
    auto url = presign_replica(*store_, *access_, on_bucket.id);
    ASSERT_TRUE(url.ok()) << url.error().message;
    EXPECT_TRUE(url.value().starts_with("http://s3.test/deckcast/media/Music/Song%20One.flac?X-Amz-Algorithm="));
}

/// A source with a different hash becomes corrupt and nothing is written; an object with a
/// different hash becomes corrupt on a download; a stopped download keeps its part file.
TEST_P(ObjectStorage, CorruptAndStopped) {
    go_online();
    const FileId file = add_on_nas("a.flac", "original");
    write_file(nas_root_.path(), "a.flac", "damaged!");
    const CopyJob up = plan_one(file, bucket_);
    auto copied = run_object_copy(*store_, *access_, up.replica, copy_options_);
    ASSERT_FALSE(copied.ok());
    EXPECT_EQ(replica_of(file, nas_).state, ReplicaState::corrupt);
    EXPECT_EQ(replica_of(file, bucket_).state, ReplicaState::pending);
    EXPECT_FALSE(s3_.objects.contains("media/a.flac"));

    // The object has the right content; the disk gets it back.
    write_file(nas_root_.path(), "a.flac", "original");
    ASSERT_TRUE(store_->set_replica_state(replica_of(file, nas_).id, ReplicaState::present).ok());
    ASSERT_TRUE(run_object_copy(*store_, *access_, up.replica, copy_options_).ok());
    ASSERT_TRUE(store_->set_replica_state(replica_of(file, nas_).id, ReplicaState::missing).ok());

    // A stop after the first range keeps the part file, and the next copy continues it.
    const CopyJob down = plan_one(file, cache_);
    CopyOptions stop = copy_options_;
    stop.progress = [](std::int64_t, std::int64_t) { return false; };
    auto stopped = run_object_copy(*store_, *access_, down.replica, stop);
    ASSERT_FALSE(stopped.ok());
    EXPECT_EQ(stopped.error().code, ErrorCode::conflict);
    EXPECT_EQ(replica_of(file, cache_).state, ReplicaState::pending);
    ASSERT_TRUE(run_object_copy(*store_, *access_, down.replica, copy_options_).ok());

    // The object changes behind DeckCast: a new copy finds a different hash.
    s3_.objects["media/a.flac"].body = "changed!";
    ASSERT_TRUE(store_->remove_replica(replica_of(file, cache_).id).ok());
    const CopyJob again = plan_one(file, cache_);
    auto bad = run_object_copy(*store_, *access_, again.replica, copy_options_);
    ASSERT_FALSE(bad.ok());
    EXPECT_EQ(replica_of(file, bucket_).state, ReplicaState::corrupt);
}

/// A file larger than one part uses a multipart upload. After a stop, the next copy sends only the
/// parts that the service does not have.
TEST_P(ObjectStorage, MultipartContinues) {
    go_online();
    std::string big(static_cast<std::size_t>(part_bytes) + 1000, '\0');
    for (std::size_t i = 0; i < big.size(); ++i) {
        big[i] = static_cast<char>((i * 7919U) >> 3U);
    }
    const FileId file = add_on_nas("big.wav", big);
    const CopyJob up = plan_one(file, bucket_);
    CopyOptions stop = copy_options_;
    stop.progress = [](std::int64_t done, std::int64_t) { return done <= part_bytes; };
    auto stopped = run_object_copy(*store_, *access_, up.replica, stop);
    ASSERT_FALSE(stopped.ok());
    EXPECT_EQ(stopped.error().code, ErrorCode::conflict);
    EXPECT_EQ(s3_.part_uploads, 1);
    EXPECT_FALSE(s3_.objects.contains("media/big.wav"));

    auto copied = run_object_copy(*store_, *access_, up.replica, copy_options_);
    ASSERT_TRUE(copied.ok()) << copied.error().message;
    EXPECT_EQ(s3_.part_uploads, 2);
    const auto& object = s3_.objects.at("media/big.wav");
    EXPECT_TRUE(object.body == big);
    EXPECT_EQ(meta(object, std::string(blake3_metadata)), store_->find_file(file).value()->content_hash);
    EXPECT_EQ(replica_of(file, bucket_).state, ReplicaState::present);
}

/// The scan lists the keys: new objects become assets with the hash of their metadata, a changed
/// object becomes changed, a removed object becomes missing, and an object that comes back is
/// present again. The marker and other ".deckcast" names are skipped. An offline storage changes
/// nothing.
TEST_P(ObjectStorage, Scan) {
    go_online();
    s3_.objects["media/new/a.flac"] = {
        "aaaa", {{"deckcast-blake3", std::string(blake3_prefix) + std::string(64, 'a')}}, 1'700'000'100'000, "\"1\""};
    s3_.objects["media/new/b.wav"] = {"bb", {}, 1'700'000'100'000, "\"2\""};
    s3_.objects["media/.deckcast-other"] = {"x", {}, 1'700'000'100'000, "\"3\""};
    s3_.objects["outside/c.flac"] = {"c", {}, 1'700'000'100'000, "\"4\""};
    ScanOptions options;
    auto first = scan_object_storage(*store_, *access_, bucket_, options);
    ASSERT_TRUE(first.ok()) << first.error().message;
    EXPECT_EQ(first.value().files, 2);
    EXPECT_EQ(first.value().new_files, (std::vector<std::string>{"new/a.flac", "new/b.wav"}));
    EXPECT_EQ(first.value().registered, 0);

    options.register_new = true;
    auto second = scan_object_storage(*store_, *access_, bucket_, options);
    ASSERT_TRUE(second.ok()) << second.error().message;
    EXPECT_EQ(second.value().registered, 2);
    auto a = store_->find_replica(bucket_, "new/a.flac").value();
    ASSERT_TRUE(a.has_value());
    EXPECT_EQ(a->size, 4);
    EXPECT_EQ(a->mtime, 1'700'000'100);
    EXPECT_EQ(store_->find_file(a->file).value()->content_hash, std::string(blake3_prefix) + std::string(64, 'a'));
    auto b = store_->find_replica(bucket_, "new/b.wav").value();
    ASSERT_TRUE(b.has_value());
    EXPECT_TRUE(store_->find_file(b->file).value()->content_hash.empty());

    s3_.objects["media/new/b.wav"].body = "bbb";
    s3_.objects.erase("media/new/a.flac");
    auto third = scan_object_storage(*store_, *access_, bucket_, {});
    ASSERT_TRUE(third.ok()) << third.error().message;
    EXPECT_EQ(third.value().changed, 1);
    EXPECT_EQ(third.value().missing, 1);
    EXPECT_EQ(store_->find_replica(b->id).value()->state, ReplicaState::changed);
    EXPECT_EQ(store_->find_replica(a->id).value()->state, ReplicaState::missing);

    // With hashes, the changed object gets a hash compare; the file had none, so it is present.
    ScanOptions hashed;
    hashed.hash = true;
    s3_.objects["media/new/b.wav"].body = "bbbb";
    auto fourth = scan_object_storage(*store_, *access_, bucket_, hashed);
    ASSERT_TRUE(fourth.ok()) << fourth.error().message;
    EXPECT_EQ(fourth.value().restored, 1);
    EXPECT_EQ(store_->find_replica(b->id).value()->state, ReplicaState::present);

    // The marker goes: the scan changes nothing.
    s3_.objects.erase("media/.deckcast-storage.json");
    auto offline = scan_object_storage(*store_, *access_, bucket_, {});
    ASSERT_FALSE(offline.ok());
    EXPECT_EQ(offline.error().code, ErrorCode::io);
}

/// The clean-up stops old multipart uploads only.
TEST_P(ObjectStorage, CleanUploads) {
    go_online();
    auto client = access_->client(bucket_);
    ASSERT_TRUE(client.ok());
    ASSERT_TRUE(client.value()->create_multipart_upload("media/old.bin").ok());
    ASSERT_TRUE(client.value()->create_multipart_upload("elsewhere/old.bin").ok());
    auto none = clean_object_uploads(*store_, *access_, bucket_, s3_.clock_ms - 1000);
    ASSERT_TRUE(none.ok()) << none.error().message;
    EXPECT_EQ(none.value(), 0);
    auto stopped = clean_object_uploads(*store_, *access_, bucket_, s3_.clock_ms + 1);
    ASSERT_TRUE(stopped.ok());
    EXPECT_EQ(stopped.value(), 1);
    EXPECT_EQ(client.value()->list_multipart_uploads("media/").value().size(), 0U);
    EXPECT_EQ(client.value()->list_multipart_uploads("elsewhere/").value().size(), 1U);
    EXPECT_EQ(access_->client(nas_).error().code, ErrorCode::invalid_argument);
}

/// Writes, lists, reads and removes files that are not assets on the object storage: one PUT, a
/// multipart upload, a hash that is different, and a storage with no object access.
TEST_P(ObjectStorage, StorageFiles) {
    go_online();
    TempFolder local;
    write_file(local.path(), "small.bin", "archive");
    const std::string big(static_cast<std::size_t>(part_bytes + 1000), 'b');
    write_file(local.path(), "big.bin", big);
    auto put =
        put_storage_file(*store_, host_, bucket_, "backup/db/a.dcbak", local.path() / "small.bin", access_.get());
    ASSERT_TRUE(put.ok()) << put.error().message;
    EXPECT_EQ(put.value(), 7);
    ASSERT_EQ(s3_.objects.count("media/backup/db/a.dcbak"), 1U);
    EXPECT_EQ(s3_.objects["media/backup/db/a.dcbak"].body, "archive");
    EXPECT_FALSE(meta(s3_.objects["media/backup/db/a.dcbak"], std::string(blake3_metadata)).empty());
    auto multipart =
        put_storage_file(*store_, host_, bucket_, "backup/db/b.dcbak", local.path() / "big.bin", access_.get());
    ASSERT_TRUE(multipart.ok()) << multipart.error().message;
    EXPECT_EQ(s3_.objects["media/backup/db/b.dcbak"].body, big);
    ASSERT_TRUE(
        put_storage_file(*store_, host_, bucket_, "backup/settings/s.json", local.path() / "small.bin", access_.get())
            .ok());

    auto listed = list_storage_files(*store_, host_, bucket_, "backup/db", access_.get());
    ASSERT_TRUE(listed.ok()) << listed.error().message;
    ASSERT_EQ(listed.value().size(), 2U);
    EXPECT_EQ(listed.value()[0].rel_path, "backup/db/a.dcbak");
    EXPECT_EQ(listed.value()[0].size, 7);
    EXPECT_EQ(listed.value()[1].rel_path, "backup/db/b.dcbak");
    EXPECT_EQ(list_storage_files(*store_, host_, bucket_, "", access_.get()).value().size(), 3U);

    auto got =
        get_storage_file(*store_, host_, bucket_, "backup/db/b.dcbak", local.path() / "out" / "b.bin", access_.get());
    ASSERT_TRUE(got.ok()) << got.error().message;
    EXPECT_EQ(read_text(local.path() / "out" / "b.bin"), big);
    s3_.objects["media/backup/db/a.dcbak"].body = "changed";
    EXPECT_EQ(get_storage_file(*store_, host_, bucket_, "backup/db/a.dcbak", local.path() / "a.bin", access_.get())
                  .error()
                  .code,
              ErrorCode::parse);
    EXPECT_FALSE(std::filesystem::exists(local.path() / "a.bin"));
    EXPECT_EQ(
        get_storage_file(*store_, host_, bucket_, "backup/db/none", local.path() / "n.bin", access_.get()).error().code,
        ErrorCode::not_found);

    ASSERT_TRUE(remove_storage_file(*store_, host_, bucket_, "backup/db/a.dcbak", access_.get()).ok());
    EXPECT_EQ(s3_.objects.count("media/backup/db/a.dcbak"), 0U);
    EXPECT_TRUE(remove_storage_file(*store_, host_, bucket_, "backup/db/a.dcbak", access_.get()).ok());
    EXPECT_EQ(put_storage_file(*store_, host_, bucket_, "x.bin", local.path() / "small.bin").error().code,
              ErrorCode::invalid_argument);
}

/// Adds an upload on an object storage, finds it for a host without a disk replica, and reads its
/// ranges and its size.
TEST_P(ObjectStorage, IngestAndContent) {
    go_online();
    Storage bucket = *store_->find_storage(bucket_).value();
    bucket.purposes |= purpose_ingest;
    ASSERT_TRUE(store_->update_storage(bucket).ok());
    TempFolder local;
    write_file(local.path(), "upload.tmp", "uploaded content");
    IngestRequest request;
    request.rel_path = "in/clip.mp4";
    auto added = ingest_file(*store_, host_, bucket_, local.path() / "upload.tmp", request, access_.get());
    ASSERT_TRUE(added.ok()) << added.error().message;
    ASSERT_EQ(s3_.objects.count("media/in/clip.mp4"), 1U);
    EXPECT_EQ(s3_.objects["media/in/clip.mp4"].body, "uploaded content");
    const auto replica = store_->find_replica(added.value().replica).value();
    ASSERT_TRUE(replica);
    EXPECT_EQ(replica->state, ReplicaState::present);
    EXPECT_EQ(replica->size, 16);
    EXPECT_EQ(ingest_file(*store_, host_, bucket_, local.path() / "upload.tmp", request, access_.get()).error().code,
              ErrorCode::conflict);
    request.rel_path = "in/other.mp4";
    EXPECT_EQ(ingest_file(*store_, host_, bucket_, local.path() / "upload.tmp", request).error().code,
              ErrorCode::invalid_argument);

    EXPECT_EQ(find_content(*store_, added.value().file, host_).error().code, ErrorCode::not_found);
    auto content = find_content(*store_, added.value().file, host_, access_.get());
    ASSERT_TRUE(content.ok()) << content.error().message;
    EXPECT_TRUE(content.value().object);
    EXPECT_EQ(content.value().storage, bucket_);
    EXPECT_EQ(content.value().rel_path, "in/clip.mp4");
    EXPECT_EQ(content.value().size, 16);
    auto range = read_storage_range(*store_, host_, bucket_, "in/clip.mp4", 9, 100, access_.get());
    ASSERT_TRUE(range.ok()) << range.error().message;
    EXPECT_EQ(range.value(), "content");
    auto stat = stat_storage_file(*store_, host_, bucket_, "in/clip.mp4", access_.get());
    ASSERT_TRUE(stat.ok() && stat.value());
    EXPECT_EQ(stat.value()->size, 16);
    EXPECT_FALSE(stat_storage_file(*store_, host_, bucket_, "in/none.mp4", access_.get()).value());

    // A disk replica comes first.
    const auto on_nas = add_on_nas("clip.mp4", "uploaded content");
    auto disk = find_content(*store_, on_nas, host_, access_.get());
    ASSERT_TRUE(disk.ok()) << disk.error().message;
    EXPECT_FALSE(disk.value().object);
    EXPECT_EQ(disk.value().storage, nas_);
}

INSTANTIATE_TEST_SUITE_P(Backends, ObjectStorage, dc::assets::test::all_backends(), dc::assets::test::backend_name);

}  // namespace
