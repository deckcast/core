// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Helpers for the dc_assets tests.

#include <deckcast/assets/identity.hpp>
#include <deckcast/assets/store.hpp>
#include <deckcast/base/path.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <system_error>

#include "server_env.hpp"

namespace dc::assets::test {

/// A new empty folder in the temporary folder, removed with its contents when the test ends.
class TempFolder {
public:
    /// Makes the folder with a unique name.
    TempFolder() {
        static std::atomic<int> counter{0};
        path_ = std::filesystem::temp_directory_path() /
                ("dc_assets_test_" + make_uuid().substr(0, 8) + "_" + std::to_string(counter++));
        std::filesystem::create_directories(path_);
    }

    /// Removes the folder and its contents.
    ~TempFolder() {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }

    TempFolder(const TempFolder&) = delete;
    TempFolder& operator=(const TempFolder&) = delete;

    /// Gives the path of the folder.
    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

    /// Gives the path of the folder as UTF-8, for a mount root.
    [[nodiscard]] std::string utf8() const { return path_to_utf8(path_); }

private:
    std::filesystem::path path_;
};

/// Writes a small file at a relative path below a folder, and makes the parent folders.
inline void write_file(const std::filesystem::path& root, const std::string& rel_path, const std::string& text = "x") {
    const std::filesystem::path file = root / path_from_utf8(rel_path);
    std::filesystem::create_directories(file.parent_path());
    std::ofstream out(file, std::ios::binary);
    out << text;
}

/// Gives the name of a back end for the test names.
inline std::string backend_name(const ::testing::TestParamInfo<db::Backend>& param_info) {
    switch (param_info.param) {
        case db::Backend::sqlite: return "Sqlite";
        case db::Backend::mysql: return "MySql";
        case db::Backend::postgresql: return "PostgreSql";
        case db::Backend::sqlserver: return "SqlServer";
        case db::Backend::firebird: return "Firebird";
    }
    return "Unknown";
}

/// The back ends of the store tests.
inline auto all_backends() {
    return ::testing::Values(db::Backend::sqlite, db::Backend::mysql, db::Backend::postgresql, db::Backend::sqlserver,
                             db::Backend::firebird);
}

/// Runs a test on one back end: SQLite in memory, or a test server that an environment variable
/// names (see server_env.hpp). The test is skipped when the build or the environment does not have
/// the back end. On a server, the set-up removes the asset tables, so that each test starts empty.
class BackendTest : public ::testing::TestWithParam<db::Backend> {
protected:
    /// Gets the configuration and removes the tables of an earlier run.
    void SetUp() override {
        if (GetParam() == db::Backend::sqlite) {
            return;
        }
        if (!db::has_backend(GetParam())) {
            GTEST_SKIP() << db::to_string(GetParam()) << " is not in this build.";
        }
        const auto text = db::test::environment(db::test::variable_of(GetParam()));
        if (!text) {
            GTEST_SKIP() << "Set " << db::test::variable_of(GetParam()) << " to run this test.";
        }
        config_ = db::test::parse_config(GetParam(), *text);
        auto connection = db::Connection::open(config_);
        ASSERT_TRUE(connection.ok()) << connection.error().message;
        for (const char* table :
             {"track_asset", "asset_volume_prefix", "asset_volume_member", "asset_volume", "asset_object_store",
              "asset_replica", "asset_file", "asset", "asset_mount", "asset_storage", "asset_host", "dc_schema_version",
              "dc_module_version", "dc_change"}) {
            auto dropped = connection.value()->execute(db::test::drop_sql(GetParam(), table));
            ASSERT_TRUE(dropped.ok()) << table << ": " << dropped.error().message;
        }
    }

    /// Opens the store, and fails the test when that fails. On SQLite, each call gives a new store
    /// in memory.
    [[nodiscard]] std::unique_ptr<AssetStore> open_store() const {
        auto store = AssetStore::open(config_, "test");
        EXPECT_TRUE(store.ok()) << (store.ok() ? "" : store.error().message);
        return store.ok() ? std::move(store).value() : nullptr;
    }

    db::Config config_;  ///< The configuration of the back end.
};

/// Adds a host with a new UUID, and fails the test when that fails.
inline HostId add_host(AssetStore& store, const std::string& name) {
    auto id = store.register_host(Host{0, make_uuid(), name, "engine", 0});
    EXPECT_TRUE(id.ok()) << (id.ok() ? "" : id.error().message);
    return id.ok() ? id.value() : 0;
}

/// Adds a storage, and fails the test when that fails.
inline StorageId add_storage(AssetStore& store, const std::string& name, StorageKind kind = StorageKind::network,
                             std::uint32_t purposes = purpose_library, int priority = 100,
                             std::optional<HostId> owner = {}) {
    Storage s;
    s.name = name;
    s.kind = kind;
    s.purposes = purposes;
    s.priority = priority;
    s.owner_host = owner;
    auto id = store.add_storage(s);
    EXPECT_TRUE(id.ok()) << (id.ok() ? "" : id.error().message);
    return id.ok() ? id.value() : 0;
}

/// Adds an asset with one original file, and gives the file. Fails the test when that fails.
inline FileId add_file(AssetStore& store, const std::string& title, AssetKind kind = AssetKind::audio) {
    auto asset = store.add_asset(Asset{0, {}, kind, title, AssetState::active, 0, 0});
    EXPECT_TRUE(asset.ok()) << (asset.ok() ? "" : asset.error().message);
    if (!asset.ok()) {
        return 0;
    }
    AssetFile file;
    file.asset = asset.value();
    file.media_type = "audio/flac";
    file.size = 1;
    auto id = store.add_file(file);
    EXPECT_TRUE(id.ok()) << (id.ok() ? "" : id.error().message);
    return id.ok() ? id.value() : 0;
}

/// Adds a replica, and fails the test when that fails.
inline ReplicaId add_replica(AssetStore& store, FileId file, StorageId storage, const std::string& rel_path,
                             ReplicaState state = ReplicaState::present) {
    Replica r;
    r.file = file;
    r.storage = storage;
    r.rel_path = rel_path;
    r.state = state;
    auto id = store.add_replica(r);
    EXPECT_TRUE(id.ok()) << (id.ok() ? "" : id.error().message);
    return id.ok() ? id.value() : 0;
}

}  // namespace dc::assets::test
