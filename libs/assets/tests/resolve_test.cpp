// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/assets/paths.hpp>
#include <deckcast/assets/store.hpp>
#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <vector>

#include "assets_test_util.hpp"

using dc::usize;

namespace {

using dc::ErrorCode;
using namespace dc::assets;  // NOLINT(google-build-using-namespace): the test uses many names.
using dc::assets::test::add_file;
using dc::assets::test::add_host;
using dc::assets::test::add_replica;
using dc::assets::test::add_storage;
using dc::assets::test::TempFolder;
using dc::assets::test::write_file;

/// Runs the resolve tests on each back end.
class Resolve : public dc::assets::test::BackendTest {
protected:
    /// Opens the store and makes one host with three online mounts: a NAS (priority 10), an archive
    /// (priority 50) and a local cache that the host owns (priority 100).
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
        auto checks = store_->check_mounts(host_);
        ASSERT_TRUE(checks.ok()) << checks.error().message;
    }

    /// Gives the storage of the resolved replica of a file, or 0 when none is readable.
    StorageId resolved_storage(FileId file, const ResolveOptions& options = {}) {
        auto resolved = store_->resolve(file, host_, options);
        return resolved.ok() ? resolved.value().storage : 0;
    }

    std::unique_ptr<AssetStore> store_;  ///< The store.
    HostId host_{0};                     ///< The host.
    StorageId nas_{0};                   ///< The NAS.
    StorageId archive_{0};               ///< The archive.
    StorageId cache_{0};                 ///< The cache of the host.
    TempFolder nas_root_;                ///< The root of the NAS.
    TempFolder archive_root_;            ///< The root of the archive.
    TempFolder cache_root_;              ///< The root of the cache.
};

/// The path is the mount root joined with the relative path.
TEST_P(Resolve, Path) {
    const FileId file = add_file(*store_, "Song");
    const ReplicaId replica = add_replica(*store_, file, nas_, "Music/Song.flac");
    auto resolved = store_->resolve(file, host_);
    ASSERT_TRUE(resolved.ok()) << resolved.error().message;
    EXPECT_EQ(resolved.value().replica, replica);
    EXPECT_EQ(resolved.value().storage, nas_);
    EXPECT_EQ(resolved.value().path, join_root(nas_root_.utf8(), "Music/Song.flac"));
}

/// The owned cache comes first, then the lower priority.
TEST_P(Resolve, Order) {
    const FileId file = add_file(*store_, "Song");
    add_replica(*store_, file, archive_, "a.flac");
    EXPECT_EQ(resolved_storage(file), archive_);
    add_replica(*store_, file, nas_, "a.flac");
    EXPECT_EQ(resolved_storage(file), nas_);
    add_replica(*store_, file, cache_, "a.flac");
    EXPECT_EQ(resolved_storage(file), cache_);
}

/// Only present and changed replicas are readable.
TEST_P(Resolve, States) {
    const FileId file = add_file(*store_, "Song");
    const ReplicaId on_cache = add_replica(*store_, file, cache_, "a.flac", ReplicaState::pending);
    add_replica(*store_, file, nas_, "a.flac", ReplicaState::missing);
    auto none = store_->resolve(file, host_);
    ASSERT_FALSE(none.ok());
    EXPECT_EQ(none.error().code, ErrorCode::not_found);
    ASSERT_TRUE(store_->set_replica_state(on_cache, ReplicaState::changed).ok());
    EXPECT_EQ(resolved_storage(file), cache_);
    ASSERT_TRUE(store_->set_replica_state(on_cache, ReplicaState::corrupt).ok());
    EXPECT_EQ(resolved_storage(file), 0);
}

/// An offline mount is not a source. A disabled mount is not a source. An unknown mount is a
/// source only when the caller permits it.
TEST_P(Resolve, MountStates) {
    const FileId file = add_file(*store_, "Song");
    add_replica(*store_, file, nas_, "a.flac");
    add_replica(*store_, file, archive_, "a.flac");
    // The NAS goes offline: the folder no longer has the marker.
    std::filesystem::remove(nas_root_.path() / std::string(marker_file_name));
    ASSERT_TRUE(store_->check_mounts(host_).ok());
    EXPECT_EQ(resolved_storage(file), archive_);

    ASSERT_TRUE(store_->set_mount(Mount{host_, archive_, archive_root_.utf8(), false}).ok());
    EXPECT_EQ(resolved_storage(file), 0);

    ASSERT_TRUE(store_->set_mount(Mount{host_, archive_, archive_root_.utf8() + "/moved"}).ok());
    EXPECT_EQ(resolved_storage(file), 0);
    ResolveOptions unknown_ok;
    unknown_ok.allow_unknown = true;
    EXPECT_EQ(resolved_storage(file, unknown_ok), archive_);
}

/// A host with no mount of the storage cannot resolve its replicas.
TEST_P(Resolve, OtherHost) {
    const FileId file = add_file(*store_, "Song");
    add_replica(*store_, file, cache_, "a.flac");
    const HostId other = add_host(*store_, "Engine 2");
    auto resolved = store_->resolve(file, other);
    ASSERT_FALSE(resolved.ok());
    EXPECT_EQ(resolved.error().code, ErrorCode::not_found);
    auto sources = store_->sources(file);
    ASSERT_TRUE(sources.ok());
    ASSERT_EQ(sources.value().size(), 1U);
    EXPECT_EQ(sources.value()[0].storage, cache_);
}

/// Verify::exists skips a replica whose file is not there.
TEST_P(Resolve, VerifyExists) {
    const FileId file = add_file(*store_, "Song");
    add_replica(*store_, file, cache_, "a.flac");
    add_replica(*store_, file, nas_, "a.flac");
    write_file(nas_root_.path(), "a.flac");
    ResolveOptions verify;
    verify.verify = Verify::exists;
    EXPECT_EQ(resolved_storage(file), cache_);
    EXPECT_EQ(resolved_storage(file, verify), nas_);
    write_file(cache_root_.path(), "a.flac");
    EXPECT_EQ(resolved_storage(file, verify), cache_);
}

/// resolve_many() gives the same results as resolve(), in the order of the request, over many chunks.
TEST_P(Resolve, Many) {
    std::vector<FileId> files;
    for (int i = 0; i < 250; ++i) {
        const FileId file = add_file(*store_, "Song " + std::to_string(i));
        files.push_back(file);
        if (i % 3 != 0) {
            add_replica(*store_, file, nas_, "Music/" + std::to_string(i) + ".flac");
        }
        if (i % 5 == 0) {
            add_replica(*store_, file, cache_, "Cache/" + std::to_string(i) + ".flac");
        }
    }
    files.push_back(999999);
    auto many = store_->resolve_many(files, host_);
    ASSERT_TRUE(many.ok()) << many.error().message;
    ASSERT_EQ(many.value().size(), files.size());
    for (usize i = 0; i < files.size(); ++i) {
        auto one = store_->resolve(files[i], host_);
        ASSERT_EQ(one.ok(), many.value()[i].has_value()) << i;
        if (one.ok()) {
            EXPECT_EQ(one.value(), *many.value()[i]) << i;
        }
    }
    auto empty = store_->resolve_many({}, host_);
    ASSERT_TRUE(empty.ok());
    EXPECT_TRUE(empty.value().empty());
}

INSTANTIATE_TEST_SUITE_P(Backends, Resolve, dc::assets::test::all_backends(), dc::assets::test::backend_name);

}  // namespace
