// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/assets/identity.hpp>

#include <gtest/gtest.h>

#include <fstream>
#include <set>

#include "assets_test_util.hpp"

namespace {

using dc::ErrorCode;
using dc::assets::IdentityPlaces;
using dc::assets::test::TempFolder;

/// A new UUID has version 4, variant 10, and is different each time.
TEST(Uuid, Make) {
    std::set<std::string> seen;
    for (int i = 0; i < 1000; ++i) {
        const std::string uuid = dc::assets::make_uuid();
        ASSERT_TRUE(dc::assets::is_valid_uuid(uuid)) << uuid;
        EXPECT_EQ(uuid[14], '4');
        EXPECT_TRUE(uuid[19] == '8' || uuid[19] == '9' || uuid[19] == 'a' || uuid[19] == 'b');
        seen.insert(uuid);
    }
    EXPECT_EQ(seen.size(), 1000U);
}

/// is_valid_uuid() checks the length, the hyphens and the digits.
TEST(Uuid, Valid) {
    EXPECT_TRUE(dc::assets::is_valid_uuid("6F1C2D3E-4A5B-4C6D-8E9F-0A1B2C3D4E5F"));
    EXPECT_FALSE(dc::assets::is_valid_uuid("6f1c2d3e-4a5b-4c6d-8e9f-0a1b2c3d4e5"));
    EXPECT_FALSE(dc::assets::is_valid_uuid("6f1c2d3e4a5b-4c6d-8e9f-0a1b2c3d4e5f0"));
    EXPECT_FALSE(dc::assets::is_valid_uuid("6f1c2d3e-4a5b-4c6d-8e9f-0a1b2c3d4e5g"));
}

/// Gives places in a folder, with no environment variable.
IdentityPlaces places_in(const TempFolder& folder) {
    IdentityPlaces places;
    places.use_environment = false;
    places.system_file = folder.path() / "system" / "host.json";
    places.user_file = folder.path() / "user" / "host.json";
    return places;
}

/// The first call writes a new identity to the user file. The next call reads the same identity.
TEST(HostIdentity, CreatedOnce) {
    const TempFolder folder;
    const auto places = places_in(folder);
    auto first = dc::assets::load_host_identity(places);
    ASSERT_TRUE(first.ok()) << first.error().message;
    EXPECT_TRUE(first.value().created);
    EXPECT_EQ(first.value().file, places.user_file);
    EXPECT_FALSE(first.value().name.empty());
    auto second = dc::assets::load_host_identity(places);
    ASSERT_TRUE(second.ok()) << second.error().message;
    EXPECT_FALSE(second.value().created);
    EXPECT_EQ(second.value().uuid, first.value().uuid);
}

/// The file for all users comes before the file of the user.
TEST(HostIdentity, SystemFileFirst) {
    const TempFolder folder;
    const auto places = places_in(folder);
    const std::string uuid = dc::assets::make_uuid();
    ASSERT_TRUE(dc::assets::save_host_identity(places.system_file, uuid, "Engine 1").ok());
    ASSERT_TRUE(dc::assets::save_host_identity(places.user_file, dc::assets::make_uuid(), "Other").ok());
    auto identity = dc::assets::load_host_identity(places);
    ASSERT_TRUE(identity.ok()) << identity.error().message;
    EXPECT_EQ(identity.value().uuid, uuid);
    EXPECT_EQ(identity.value().name, "Engine 1");
}

/// A file that exists but is not correct gives an error, and no new identity.
TEST(HostIdentity, BadFile) {
    const TempFolder folder;
    const auto places = places_in(folder);
    std::filesystem::create_directories(places.user_file.parent_path());
    std::ofstream(places.user_file) << R"({"format": 1, "id": "not-a-uuid"})";
    auto identity = dc::assets::load_host_identity(places);
    ASSERT_FALSE(identity.ok());
    EXPECT_EQ(identity.error().code, ErrorCode::parse);
}

/// save_host_identity() refuses a text that is not a UUID.
TEST(HostIdentity, SaveChecksUuid) {
    const TempFolder folder;
    EXPECT_FALSE(dc::assets::save_host_identity(folder.path() / "host.json", "x", "Host").ok());
}

/// A marker is written once. The same storage keeps it, and a different storage gives conflict.
TEST(Marker, WriteAndRead) {
    const TempFolder folder;
    auto missing = dc::assets::read_marker(folder.path());
    ASSERT_FALSE(missing.ok());
    EXPECT_EQ(missing.error().code, ErrorCode::not_found);

    const std::string uuid = dc::assets::make_uuid();
    ASSERT_TRUE(dc::assets::write_marker(folder.path(), uuid, "NAS media").ok());
    auto marker = dc::assets::read_marker(folder.path());
    ASSERT_TRUE(marker.ok()) << marker.error().message;
    EXPECT_EQ(marker.value().storage_uuid, uuid);
    EXPECT_EQ(marker.value().name, "NAS media");
    EXPECT_GT(marker.value().created_ms, 0);

    EXPECT_TRUE(dc::assets::write_marker(folder.path(), uuid, "NAS media").ok());
    auto other = dc::assets::write_marker(folder.path(), dc::assets::make_uuid(), "Other");
    ASSERT_FALSE(other.ok());
    EXPECT_EQ(other.error().code, ErrorCode::conflict);
}

/// A missing root gives not_found, and a damaged marker gives parse.
TEST(Marker, Errors) {
    const TempFolder folder;
    EXPECT_EQ(dc::assets::write_marker(folder.path() / "missing", dc::assets::make_uuid(), "x").error().code,
              ErrorCode::not_found);
    std::ofstream(folder.path() / std::string(dc::assets::marker_file_name)) << "{not json";
    auto marker = dc::assets::read_marker(folder.path());
    ASSERT_FALSE(marker.ok());
    EXPECT_EQ(marker.error().code, ErrorCode::parse);
}

}  // namespace
