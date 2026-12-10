// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/assets/hash.hpp>
#include <deckcast/assets/ingest.hpp>
#include <deckcast/assets/store.hpp>

#include <gtest/gtest.h>

#include <filesystem>

#include "assets_test_util.hpp"

namespace {

using dc::ErrorCode;
using namespace dc::assets;  // NOLINT(google-build-using-namespace): the test uses many names.
using dc::assets::test::add_host;
using dc::assets::test::add_storage;
using dc::assets::test::TempFolder;
using dc::assets::test::write_file;

/// Runs the tests of the uploads to an ingest storage, on each back end.
class Ingest : public dc::assets::test::BackendTest {};

/// Adds a file as a new asset, and checks the rows, the file and the hash.
TEST_P(Ingest, AddsAssetFileAndReplica) {
    auto store = open_store();
    ASSERT_TRUE(store);
    const auto host = add_host(*store, "Keep");
    const auto ingest = add_storage(*store, "Drop", StorageKind::local, purpose_ingest, 10, host);
    TempFolder root;
    TempFolder local;
    ASSERT_TRUE(store->prepare_root(ingest, root.path()).ok());
    ASSERT_TRUE(store->set_mount(Mount{host, ingest, root.utf8()}).ok());
    write_file(local.path(), "upload.tmp", "news at nine");
    const auto hash = hash_file(local.path() / "upload.tmp");
    ASSERT_TRUE(hash.ok());

    IngestRequest request;
    request.rel_path = "news/0900.flac";
    request.expected_hash = hash.value();
    request.duration_ms = 60000;
    auto added = ingest_file(*store, host, ingest, local.path() / "upload.tmp", request);
    ASSERT_TRUE(added.ok()) << added.error().message;
    EXPECT_EQ(added.value().bytes, 12);
    EXPECT_EQ(added.value().content_hash, hash.value());
    EXPECT_TRUE(std::filesystem::exists(root.path() / "news" / "0900.flac"));
    EXPECT_FALSE(std::filesystem::exists(root.path() / "news" / "0900.flac.deckcast-part"));

    const auto asset = store->find_asset(added.value().asset).value();
    ASSERT_TRUE(asset);
    EXPECT_EQ(asset->title, "0900");
    EXPECT_EQ(asset->kind, AssetKind::audio);
    const auto file = store->find_file(added.value().file).value();
    ASSERT_TRUE(file);
    EXPECT_EQ(file->asset, added.value().asset);
    EXPECT_EQ(file->role, FileRole::original);
    EXPECT_EQ(file->media_type, "audio/flac");
    EXPECT_EQ(file->size, 12);
    EXPECT_EQ(file->content_hash, hash.value());
    EXPECT_EQ(file->duration_ms, 60000);
    const auto replica = store->find_replica(added.value().replica).value();
    ASSERT_TRUE(replica);
    EXPECT_EQ(replica->storage, ingest);
    EXPECT_EQ(replica->rel_path, "news/0900.flac");
    EXPECT_EQ(replica->state, ReplicaState::present);
    EXPECT_EQ(replica->size, 12);
    EXPECT_GT(replica->mtime, 0);
    EXPECT_GT(replica->verified_ms, 0);

    // A title and a kind from the request.
    request.rel_path = "promo.bin";
    request.title = "Station promo";
    request.kind = AssetKind::video;
    request.media_type = "video/mp4";
    auto second = ingest_file(*store, host, ingest, local.path() / "upload.tmp", request);
    ASSERT_TRUE(second.ok()) << second.error().message;
    EXPECT_EQ(store->find_asset(second.value().asset).value()->title, "Station promo");
    EXPECT_EQ(store->find_asset(second.value().asset).value()->kind, AssetKind::video);
    EXPECT_EQ(store->find_file(second.value().file).value()->media_type, "video/mp4");
    EXPECT_EQ(store->asset_count().value(), 2);
}

/// Checks the requests that ingest_file() refuses. A refused request adds no row and leaves no file.
TEST_P(Ingest, Refusals) {
    auto store = open_store();
    ASSERT_TRUE(store);
    const auto host = add_host(*store, "Keep");
    const auto ingest = add_storage(*store, "Drop", StorageKind::local, purpose_ingest, 10, host);
    const auto library = add_storage(*store, "Library", StorageKind::local, purpose_library, 10, host);
    TempFolder root;
    TempFolder library_root;
    TempFolder local;
    ASSERT_TRUE(store->prepare_root(ingest, root.path()).ok());
    ASSERT_TRUE(store->set_mount(Mount{host, ingest, root.utf8()}).ok());
    ASSERT_TRUE(store->prepare_root(library, library_root.path()).ok());
    ASSERT_TRUE(store->set_mount(Mount{host, library, library_root.utf8()}).ok());
    write_file(local.path(), "upload.tmp", "jingle");
    write_file(root.path(), "unknown.wav", "a file with no replica");

    IngestRequest request;
    request.rel_path = "jingle.wav";
    auto first = ingest_file(*store, host, ingest, local.path() / "upload.tmp", request);
    ASSERT_TRUE(first.ok()) << first.error().message;

    // The path of a replica, and a file that is on the storage but not registered.
    EXPECT_EQ(ingest_file(*store, host, ingest, local.path() / "upload.tmp", request).error().code,
              ErrorCode::conflict);
    request.rel_path = "unknown.wav";
    EXPECT_EQ(ingest_file(*store, host, ingest, local.path() / "upload.tmp", request).error().code,
              ErrorCode::conflict);

    // A different hash.
    request.rel_path = "other.wav";
    request.expected_hash = "blake3:" + std::string(64, '0');
    EXPECT_EQ(ingest_file(*store, host, ingest, local.path() / "upload.tmp", request).error().code, ErrorCode::parse);
    EXPECT_FALSE(std::filesystem::exists(root.path() / "other.wav"));
    request.expected_hash = "md5:00";
    EXPECT_EQ(ingest_file(*store, host, ingest, local.path() / "upload.tmp", request).error().code,
              ErrorCode::invalid_argument);
    request.expected_hash.clear();

    // A bad path, a storage that is not an ingest storage, a missing storage and a missing source.
    request.rel_path = "../out.wav";
    EXPECT_EQ(ingest_file(*store, host, ingest, local.path() / "upload.tmp", request).error().code,
              ErrorCode::invalid_argument);
    request.rel_path = "other.wav";
    EXPECT_EQ(ingest_file(*store, host, library, local.path() / "upload.tmp", request).error().code,
              ErrorCode::invalid_argument);
    EXPECT_EQ(ingest_file(*store, host, 9999, local.path() / "upload.tmp", request).error().code, ErrorCode::not_found);
    EXPECT_EQ(ingest_file(*store, host, ingest, local.path() / "none.tmp", request).error().code, ErrorCode::not_found);
    EXPECT_FALSE(std::filesystem::exists(root.path() / "other.wav"));
    EXPECT_EQ(store->asset_count().value(), 1);
}

INSTANTIATE_TEST_SUITE_P(Backends, Ingest, dc::assets::test::all_backends(), dc::assets::test::backend_name);

}  // namespace
