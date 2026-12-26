// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/assets/content.hpp>
#include <deckcast/assets/hash.hpp>
#include <deckcast/assets/ingest.hpp>
#include <deckcast/assets/storage_files.hpp>
#include <deckcast/assets/store.hpp>
#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <filesystem>
#include <optional>
#include <string>

#include "assets_test_util.hpp"

using dc::s64;

namespace {

using dc::ErrorCode;
using namespace dc::assets;  // NOLINT(google-build-using-namespace): the test uses many names.
using dc::assets::test::add_host;
using dc::assets::test::add_storage;
using dc::assets::test::TempFolder;
using dc::assets::test::write_file;

/// Writes the BLAKE3 hash in a Digest header, and reads it back from a list.
TEST(ContentRanges, DigestHeader) {
    Blake3 hash;
    hash.update(std::string_view("content"));
    const std::string text = hash.text();
    const std::string value = digest_header_value(text);
    ASSERT_TRUE(value.starts_with("blake3="));
    EXPECT_EQ(value.size(), 7U + 44U);
    EXPECT_EQ(parse_digest_header(value), text);
    EXPECT_EQ(parse_digest_header("sha-256=abc, " + value + ", md5=x"), text);
    EXPECT_EQ(parse_digest_header("BLAKE3" + value.substr(6)), text);
    EXPECT_FALSE(parse_digest_header("sha-256=abc"));
    EXPECT_FALSE(parse_digest_header("blake3=bm90IDMyIGJ5dGVz"));
    EXPECT_FALSE(parse_digest_header(""));
    EXPECT_TRUE(digest_header_value("md5:00").empty());
    EXPECT_TRUE(digest_header_value("").empty());
}

/// Runs the tests of the content of a file on a disk storage, on each back end.
class Content : public dc::assets::test::BackendTest {};

/// Finds the replica of a file for the host, reads its ranges, and reads the size of a file.
TEST_P(Content, FindAndRead) {
    auto store = open_store();
    ASSERT_TRUE(store);
    const auto host = add_host(*store, "Keep");
    const auto other = add_host(*store, "Engine");
    const auto ingest = add_storage(*store, "Drop", StorageKind::local, purpose_ingest, 10, host);
    TempFolder root;
    TempFolder local;
    ASSERT_TRUE(store->prepare_root(ingest, root.path()).ok());
    ASSERT_TRUE(store->set_mount(Mount{host, ingest, root.utf8()}).ok());
    ASSERT_TRUE(store->check_mounts(host).ok());
    write_file(local.path(), "a.tmp", "0123456789");
    IngestRequest request;
    request.rel_path = "a/b.mp3";
    auto added = ingest_file(*store, host, ingest, local.path() / "a.tmp", request);
    ASSERT_TRUE(added.ok()) << added.error().message;

    auto content = find_content(*store, added.value().file, host);
    ASSERT_TRUE(content.ok()) << content.error().message;
    EXPECT_EQ(content.value().replica, added.value().replica);
    EXPECT_EQ(content.value().storage, ingest);
    EXPECT_EQ(content.value().rel_path, "a/b.mp3");
    EXPECT_FALSE(content.value().object);
    EXPECT_EQ(content.value().size, 10);
    EXPECT_EQ(content.value().content_hash, added.value().content_hash);
    EXPECT_EQ(content.value().media_type, "audio/mpeg");
    EXPECT_EQ(find_content(*store, added.value().file, other).error().code, ErrorCode::not_found);
    EXPECT_EQ(find_content(*store, 9999, host).error().code, ErrorCode::not_found);

    EXPECT_EQ(read_storage_range(*store, host, ingest, "a/b.mp3", 0, 4).value(), "0123");
    EXPECT_EQ(read_storage_range(*store, host, ingest, "a/b.mp3", 7, 100).value(), "789");
    EXPECT_EQ(read_storage_range(*store, host, ingest, "a/b.mp3", 10, 5).value(), "");
    EXPECT_EQ(read_storage_range(*store, host, ingest, "a/b.mp3", 3, 0).value(), "");
    EXPECT_EQ(read_storage_range(*store, host, ingest, "none.mp3", 0, 4).error().code, ErrorCode::not_found);
    EXPECT_EQ(read_storage_range(*store, host, ingest, "a/b.mp3", -1, 4).error().code, ErrorCode::invalid_argument);

    auto stat = stat_storage_file(*store, host, ingest, "a/b.mp3");
    ASSERT_TRUE(stat.ok() && stat.value());
    EXPECT_EQ(stat.value()->size, 10);
    EXPECT_GT(stat.value()->modified_ms, 0);
    EXPECT_FALSE(stat_storage_file(*store, host, ingest, "none.mp3").value());
}

INSTANTIATE_TEST_SUITE_P(Backends, Content, dc::assets::test::all_backends(), dc::assets::test::backend_name);

}  // namespace
