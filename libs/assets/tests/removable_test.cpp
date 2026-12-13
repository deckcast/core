// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/assets/identity.hpp>
#include <deckcast/assets/removable.hpp>
#include <deckcast/assets/store.hpp>

#include <gtest/gtest.h>

#include <filesystem>
#include <string>
#include <vector>

#include "assets_test_util.hpp"

namespace {

using dc::ErrorCode;
using namespace dc::assets;  // NOLINT(google-build-using-namespace): the test uses many names.
using dc::assets::test::add_file;
using dc::assets::test::add_host;
using dc::assets::test::add_replica;
using dc::assets::test::add_storage;
using dc::assets::test::TempFolder;
using dc::assets::test::write_file;

/// Runs the tests of removable drives, on each back end. A folder in the temporary folder is the
/// mount point of a drive. To remove the drive, the test moves the folder away; to connect it again at
/// a new drive letter, the test moves it to a different mount point.
class Removable : public dc::assets::test::BackendTest {
protected:
    /// Opens the store, and makes a host with a fixed music disk and a USB stick with one track.
    void SetUp() override {
        BackendTest::SetUp();
        if (IsSkipped() || HasFatalFailure()) {
            return;
        }
        store_ = open_store();
        ASSERT_TRUE(store_);
        host_ = add_host(*store_, "Floor laptop");
        local_ = add_storage(*store_, "Music", StorageKind::local, purpose_library, 100, host_);
        ASSERT_TRUE(store_->prepare_root(local_, local_root_.path()).ok());
        ASSERT_TRUE(store_->set_mount(Mount{host_, local_, local_root_.utf8()}).ok());

        stick_ = add_storage(*store_, "DJ stick", StorageKind::removable, purpose_library, 50);
        e_drive_ = mounts_.path() / "E";
        std::filesystem::create_directories(e_drive_);
        ASSERT_TRUE(store_->prepare_root(stick_, e_drive_).ok());
        write_file(e_drive_, "Sets/opener.flac", "audio");
        ASSERT_TRUE(store_->set_mount(Mount{host_, stick_, dc::path_to_utf8(e_drive_)}).ok());
        ASSERT_TRUE(store_->check_mounts(host_).ok());
        track_ = add_file(*store_, "Opener");
        add_replica(*store_, track_, stick_, "Sets/opener.flac");
    }

    /// Gives the state of the mount of the host for a storage.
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

    std::unique_ptr<AssetStore> store_;
    TempFolder local_root_;
    TempFolder mounts_;
    std::filesystem::path e_drive_;
    HostId host_{0};
    StorageId local_{0};
    StorageId stick_{0};
    FileId track_{0};
};

/// The DJ removes the stick, then connects it again at a new drive letter: the track goes offline,
/// then comes back at the new root. The replica stays present the whole time.
TEST_P(Removable, RemoveAndReconnectAtNewLetter) {
    auto before = store_->resolve(track_, host_);
    ASSERT_TRUE(before.ok()) << before.error().message;
    EXPECT_EQ(before.value().storage, stick_);

    const auto parked = mounts_.path() / "parked";
    std::filesystem::rename(e_drive_, parked);  // The stick is removed.
    auto offline = detach_drive(*store_, host_, e_drive_);
    ASSERT_TRUE(offline.ok()) << offline.error().message;
    ASSERT_EQ(offline.value(), std::vector<StorageId>{stick_});
    EXPECT_EQ(state_of(stick_), MountState::offline);
    EXPECT_EQ(state_of(local_), MountState::online);
    auto gone = store_->resolve(track_, host_);
    ASSERT_FALSE(gone.ok());
    EXPECT_EQ(gone.error().code, ErrorCode::not_found);
    auto replicas = store_->replicas(track_);
    ASSERT_TRUE(replicas.ok());
    ASSERT_EQ(replicas.value().size(), 1U);
    EXPECT_EQ(replicas.value()[0].state, ReplicaState::present);

    const auto f_drive = mounts_.path() / "F";
    std::filesystem::rename(parked, f_drive);  // The stick comes back as F:.
    auto attached = attach_drive(*store_, host_, f_drive);
    ASSERT_TRUE(attached.ok()) << attached.error().message;
    ASSERT_EQ(attached.value().size(), 1U);
    const auto& a = attached.value()[0];
    EXPECT_EQ(a.storage, stick_);
    EXPECT_TRUE(a.moved);
    EXPECT_FALSE(a.added);
    EXPECT_EQ(a.old_root, dc::path_to_utf8(e_drive_));
    EXPECT_EQ(a.root, dc::path_to_utf8(f_drive));
    EXPECT_EQ(state_of(stick_), MountState::online);
    auto back = store_->resolve(track_, host_);
    ASSERT_TRUE(back.ok()) << back.error().message;
    EXPECT_EQ(back.value().path, f_drive / "Sets" / "opener.flac");
}

/// Connecting the same drive at the same root makes the mount online and does not move it.
TEST_P(Removable, ReconnectAtSameRoot) {
    ASSERT_TRUE(detach_drive(*store_, host_, e_drive_).ok());
    auto attached = attach_drive(*store_, host_, e_drive_);
    ASSERT_TRUE(attached.ok());
    ASSERT_EQ(attached.value().size(), 1U);
    EXPECT_FALSE(attached.value()[0].moved);
    EXPECT_EQ(state_of(stick_), MountState::online);
}

/// A storage in a folder of the drive is found at depth 1, and not at depth 0.
TEST_P(Removable, FindsStorageInFolder) {
    TempFolder drive;
    const auto music = drive.path() / "Music";
    std::filesystem::create_directories(music);
    const StorageId card = add_storage(*store_, "SD card", StorageKind::removable);
    ASSERT_TRUE(store_->prepare_root(card, music).ok());
    std::filesystem::create_directories(drive.path() / "System Volume Information");

    AttachOptions shallow;
    shallow.max_depth = 0;
    auto none = attach_drive(*store_, host_, drive.path(), shallow);
    ASSERT_TRUE(none.ok());
    EXPECT_TRUE(none.value().empty());

    auto attached = attach_drive(*store_, host_, drive.path());
    ASSERT_TRUE(attached.ok()) << attached.error().message;
    ASSERT_EQ(attached.value().size(), 1U);
    EXPECT_EQ(attached.value()[0].storage, card);
    EXPECT_EQ(attached.value()[0].root, dc::path_to_utf8(music));
    EXPECT_EQ(state_of(card), MountState::online);

    // Removing the drive makes the mount below its root offline.
    auto offline = detach_drive(*store_, host_, drive.path());
    ASSERT_TRUE(offline.ok());
    EXPECT_EQ(offline.value(), std::vector<StorageId>{card});
}

/// A drive that a different DeckCast computer prepared becomes a new removable storage, if permitted.
TEST_P(Removable, AddsUnknownStorage) {
    TempFolder drive;
    const std::string uuid = make_uuid();
    ASSERT_TRUE(write_marker(drive.path(), uuid, "Friend's stick").ok());

    AttachOptions no_add;
    no_add.add_unknown = false;
    auto skipped = attach_drive(*store_, host_, drive.path(), no_add);
    ASSERT_TRUE(skipped.ok());
    EXPECT_TRUE(skipped.value().empty());

    auto attached = attach_drive(*store_, host_, drive.path());
    ASSERT_TRUE(attached.ok()) << attached.error().message;
    ASSERT_EQ(attached.value().size(), 1U);
    EXPECT_TRUE(attached.value()[0].added);
    auto storage = store_->find_storage(attached.value()[0].storage);
    ASSERT_TRUE(storage.ok() && storage.value());
    EXPECT_EQ(storage.value()->uuid, uuid);
    EXPECT_EQ(storage.value()->name, "Friend's stick");
    EXPECT_EQ(storage.value()->kind, StorageKind::removable);
    EXPECT_EQ(state_of(storage.value()->id), MountState::online);
}

/// A drive with no marker is a guest drive: nothing changes.
TEST_P(Removable, GuestDriveHasNoStorage) {
    TempFolder drive;
    write_file(drive.path(), "song.mp3", "audio");
    auto attached = attach_drive(*store_, host_, drive.path());
    ASSERT_TRUE(attached.ok());
    EXPECT_TRUE(attached.value().empty());
    auto storages = store_->storages();
    ASSERT_TRUE(storages.ok());
    EXPECT_EQ(storages.value().size(), 2U);
}

/// A disabled mount stays disabled, and a missing drive root gives not_found.
TEST_P(Removable, DisabledMountAndMissingRoot) {
    ASSERT_TRUE(store_->set_mount(Mount{host_, stick_, dc::path_to_utf8(e_drive_), false}).ok());
    auto attached = attach_drive(*store_, host_, e_drive_);
    ASSERT_TRUE(attached.ok());
    ASSERT_EQ(attached.value().size(), 1U);
    EXPECT_TRUE(attached.value()[0].disabled);
    auto offline = detach_drive(*store_, host_, e_drive_);
    ASSERT_TRUE(offline.ok());
    EXPECT_TRUE(offline.value().empty());

    auto missing = attach_drive(*store_, host_, mounts_.path() / "Z");
    ASSERT_FALSE(missing.ok());
    EXPECT_EQ(missing.error().code, ErrorCode::not_found);
}

INSTANTIATE_TEST_SUITE_P(Backends, Removable, dc::assets::test::all_backends(), dc::assets::test::backend_name);

/// A root holds a path only at a separator.
TEST(RootContains, Separators) {
    EXPECT_TRUE(root_contains("/media/dj/STICK", "/media/dj/STICK"));
    EXPECT_TRUE(root_contains("/media/dj/STICK/", "/media/dj/STICK/Music"));
    EXPECT_FALSE(root_contains("/media/dj/STICK", "/media/dj/STICK2"));
    EXPECT_TRUE(root_contains("/", "/media"));
    EXPECT_FALSE(root_contains("", "/media"));
    EXPECT_TRUE(root_contains("E:\\", "E:\\Music"));
    EXPECT_TRUE(root_contains("E:\\", "E:/Music"));
}

}  // namespace
