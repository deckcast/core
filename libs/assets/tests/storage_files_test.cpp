// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/assets/storage_files.hpp>
#include <deckcast/assets/store.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "assets_test_util.hpp"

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

/// Runs the tests of the files that are not assets on a disk storage, on each back end.
class StorageFiles : public dc::assets::test::BackendTest {};

/// Writes, lists, reads and removes files below the root of a mount, and checks the failures.
TEST_P(StorageFiles, DiskStorage) {
    auto store = open_store();
    ASSERT_TRUE(store);
    const auto host = add_host(*store, "Keep");
    const auto backup = add_storage(*store, "Backup drive", StorageKind::removable, purpose_backup, 10);
    const auto other = add_storage(*store, "Not mounted", StorageKind::removable, purpose_backup, 10);
    TempFolder root;
    TempFolder local;
    ASSERT_TRUE(store->prepare_root(backup, root.path()).ok());
    ASSERT_TRUE(store->set_mount(Mount{host, backup, root.utf8()}).ok());
    write_file(local.path(), "archive.bin", "database archive");

    auto put = put_storage_file(*store, host, backup, "deckcast-backup/db/a.dcbak", local.path() / "archive.bin");
    ASSERT_TRUE(put.ok()) << put.error().message;
    EXPECT_EQ(put.value(), 16);
    EXPECT_EQ(read_text(root.path() / "deckcast-backup" / "db" / "a.dcbak"), "database archive");
    ASSERT_TRUE(
        put_storage_file(*store, host, backup, "deckcast-backup/db/b.dcbak", local.path() / "archive.bin").ok());
    ASSERT_TRUE(
        put_storage_file(*store, host, backup, "deckcast-backup/settings/keep.json", local.path() / "archive.bin")
            .ok());
    write_file(root.path(), "deckcast-backup/db/c.dcbak.deckcast-part", "part");

    auto listed = list_storage_files(*store, host, backup, "deckcast-backup/db");
    ASSERT_TRUE(listed.ok()) << listed.error().message;
    ASSERT_EQ(listed.value().size(), 2U);
    EXPECT_EQ(listed.value()[0].rel_path, "deckcast-backup/db/a.dcbak");
    EXPECT_EQ(listed.value()[0].size, 16);
    EXPECT_GT(listed.value()[0].modified_ms, 0);
    EXPECT_EQ(listed.value()[1].rel_path, "deckcast-backup/db/b.dcbak");
    // All files: the marker is not given.
    EXPECT_EQ(list_storage_files(*store, host, backup, "").value().size(), 3U);
    EXPECT_TRUE(list_storage_files(*store, host, backup, "none").value().empty());

    auto got = get_storage_file(*store, host, backup, "deckcast-backup/db/b.dcbak", local.path() / "x" / "b.bin");
    ASSERT_TRUE(got.ok()) << got.error().message;
    EXPECT_EQ(read_text(local.path() / "x" / "b.bin"), "database archive");
    EXPECT_EQ(get_storage_file(*store, host, backup, "none.bin", local.path() / "n.bin").error().code,
              ErrorCode::not_found);

    ASSERT_TRUE(remove_storage_file(*store, host, backup, "deckcast-backup/db/a.dcbak").ok());
    EXPECT_FALSE(std::filesystem::exists(root.path() / "deckcast-backup" / "db" / "a.dcbak"));
    EXPECT_TRUE(remove_storage_file(*store, host, backup, "deckcast-backup/db/a.dcbak").ok());

    // A stopped copy leaves no file.
    std::atomic<bool> cancel{true};
    CopyOptions options;
    options.cancel = &cancel;
    EXPECT_EQ(put_storage_file(*store, host, backup, "stopped.bin", local.path() / "archive.bin", nullptr, options)
                  .error()
                  .code,
              ErrorCode::conflict);
    EXPECT_FALSE(std::filesystem::exists(root.path() / "stopped.bin"));
    EXPECT_FALSE(std::filesystem::exists(root.path() / "stopped.bin.deckcast-part"));

    EXPECT_EQ(put_storage_file(*store, host, backup, "../out.bin", local.path() / "archive.bin").error().code,
              ErrorCode::invalid_argument);
    EXPECT_EQ(put_storage_file(*store, host, other, "a.bin", local.path() / "archive.bin").error().code,
              ErrorCode::not_found);
    EXPECT_EQ(put_storage_file(*store, host, backup, "a.bin", local.path() / "none.bin").error().code,
              ErrorCode::not_found);
    EXPECT_EQ(put_storage_file(*store, host, 9999, "a.bin", local.path() / "archive.bin").error().code,
              ErrorCode::not_found);
}

INSTANTIATE_TEST_SUITE_P(Backends, StorageFiles, dc::assets::test::all_backends(), dc::assets::test::backend_name);

}  // namespace
