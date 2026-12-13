// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/formats/wav.hpp>
#include <deckcast/library/guest_drive.hpp>
#include <deckcast/library/library.hpp>
#include <deckcast/tags/tags.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

#include "library_test_util.hpp"

using dc::usize;
using dc::library::catalog_guest_drive;
using dc::library::GuestScanOptions;
using dc::library::test::open_memory;

namespace {

/// A folder that stands for a USB drive of a guest, removed with its contents when the test ends.
class GuestDrive {
public:
    /// Makes the folder with a unique name.
    explicit GuestDrive(const std::string& name)
        : root_(std::filesystem::temp_directory_path() / ("dc_library_guest_" + name)) {
        std::error_code ec;
        std::filesystem::remove_all(root_, ec);
        std::filesystem::create_directories(root_);
    }

    /// Removes the folder.
    ~GuestDrive() {
        std::error_code ec;
        std::filesystem::remove_all(root_, ec);
    }

    GuestDrive(const GuestDrive&) = delete;
    GuestDrive& operator=(const GuestDrive&) = delete;

    /// Gives the root of the drive.
    [[nodiscard]] const std::filesystem::path& root() const noexcept { return root_; }

    /// Writes a short WAV file with a title and a tempo, and gives its path.
    std::filesystem::path add_song(const std::string& rel_path, const std::string& title, double bpm) const {
        const auto file = root_ / rel_path;
        std::filesystem::create_directories(file.parent_path());
        dc::formats::PcmAudio audio;
        audio.sample_rate = 44100;
        audio.channels = 2;
        audio.samples.assign(4410 * 2, 0.25F);
        EXPECT_TRUE(dc::formats::write_wav(file, audio, dc::formats::SampleFormat::int16).ok());
        dc::tags::TrackTags tags;
        tags.title = title;
        tags.artist = "Guest";
        tags.bpm = bpm;
        tags.key = "8A";
        EXPECT_TRUE(dc::tags::write_tags(file, tags).ok());
        return file;
    }

    /// Writes a file with text.
    void add_text(const std::string& rel_path, const std::string& text = "x") const {
        const auto file = root_ / rel_path;
        std::filesystem::create_directories(file.parent_path());
        std::ofstream(file, std::ios::binary) << text;
    }

private:
    std::filesystem::path root_;
};

}  // namespace

/// The catalog has the audio files with their tags, and not the hidden, system and other files.
TEST(GuestDrive, CatalogsAudioFiles) {
    const GuestDrive drive("catalog");
    drive.add_song("Birthday request.wav", "Happy Song", 124.0);
    drive.add_song("Album/02 Second.wav", "Second", 126.0);
    drive.add_song(".Trashes/old.wav", "Deleted", 100.0);
    drive.add_song("System Volume Information/x.wav", "System", 100.0);
    drive.add_text("._Birthday request.wav", "resource fork");
    drive.add_text("notes.txt");

    auto catalog = catalog_guest_drive(drive.root());
    ASSERT_TRUE(catalog.ok()) << catalog.error().message;
    const auto& files = catalog.value().files;
    ASSERT_EQ(files.size(), 2U);
    EXPECT_EQ(files[0].rel_path, "Album/02 Second.wav");
    EXPECT_EQ(files[1].rel_path, "Birthday request.wav");
    EXPECT_EQ(files[1].title, "Happy Song");
    EXPECT_EQ(files[1].artist, "Guest");
    EXPECT_EQ(files[1].key, "8A");
    ASSERT_TRUE(files[1].bpm);
    EXPECT_DOUBLE_EQ(*files[1].bpm, 124.0);
    EXPECT_EQ(files[1].length_ms, 100);
    EXPECT_EQ(files[1].sample_rate, 44100);
    EXPECT_TRUE(files[1].tags_read);
    EXPECT_TRUE(files[1].error.empty());
    EXPECT_GT(files[1].size, 0);
    EXPECT_FALSE(catalog.value().truncated);
}

/// A file that has the name of an audio file but is not audio is in the catalog with an error and no
/// length, and the title is the file name.
TEST(GuestDrive, KeepsBadFileWithError) {
    const GuestDrive drive("bad");
    drive.add_text("broken.mp3", "not audio");
    auto catalog = catalog_guest_drive(drive.root());
    ASSERT_TRUE(catalog.ok());
    ASSERT_EQ(catalog.value().files.size(), 1U);
    EXPECT_EQ(catalog.value().files[0].title, "broken");
    EXPECT_FALSE(catalog.value().files[0].error.empty());
    EXPECT_EQ(catalog.value().files[0].length_ms, 0);
}

/// The limits: the number of files, the depth, the names-only mode and the cancel flag.
TEST(GuestDrive, Limits) {
    const GuestDrive drive("limits");
    drive.add_song("a.wav", "A", 120.0);
    drive.add_song("b.wav", "B", 120.0);
    drive.add_song("one/two/deep.wav", "Deep", 120.0);

    GuestScanOptions few;
    few.max_files = 2;
    auto limited = catalog_guest_drive(drive.root(), few);
    ASSERT_TRUE(limited.ok());
    EXPECT_EQ(limited.value().files.size(), 2U);
    EXPECT_TRUE(limited.value().truncated);

    GuestScanOptions shallow;
    shallow.max_depth = 1;
    shallow.read_tags = false;
    auto top = catalog_guest_drive(drive.root(), shallow);
    ASSERT_TRUE(top.ok());
    ASSERT_EQ(top.value().files.size(), 2U);
    EXPECT_FALSE(top.value().files[0].tags_read);
    EXPECT_EQ(top.value().files[0].title, "a");

    std::atomic<bool> cancel{true};
    GuestScanOptions stopped;
    stopped.cancel = &cancel;
    auto none = catalog_guest_drive(drive.root(), stopped);
    ASSERT_TRUE(none.ok());
    EXPECT_TRUE(none.value().cancelled);

    auto missing = catalog_guest_drive(drive.root() / "not-there");
    ASSERT_FALSE(missing.ok());
    EXPECT_EQ(missing.error().code, dc::ErrorCode::not_found);
}

/// The DJ keeps a song in the session folder, gives the drive back, and the copy and the bytes in
/// memory stay. A second copy with the same name gets a number.
TEST(GuestDrive, TakeFileThenGiveDriveBack) {
    const auto folder = dc::library::guest_session_folder("test-take");
    std::error_code ec;
    std::filesystem::remove_all(folder, ec);
    std::filesystem::path copy;
    {
        const GuestDrive drive("take");
        const auto song = drive.add_song("Request.wav", "Request", 128.0);
        auto catalog = catalog_guest_drive(drive.root());
        ASSERT_TRUE(catalog.ok());
        ASSERT_EQ(catalog.value().files.size(), 1U);
        auto taken = dc::library::take_guest_file(catalog.value().files[0], folder);
        ASSERT_TRUE(taken.ok()) << taken.error().message;
        copy = taken.value().copy;
        EXPECT_EQ(copy, folder / "Request.wav");
        EXPECT_EQ(taken.value().bytes->size(), std::filesystem::file_size(song));
        auto second = dc::library::take_guest_file(catalog.value().files[0], folder);
        ASSERT_TRUE(second.ok());
        EXPECT_EQ(second.value().copy, folder / "Request (2).wav");
    }  // The drive goes back to the guest.
    EXPECT_TRUE(std::filesystem::exists(copy));
    EXPECT_FALSE(std::filesystem::exists(folder / "Request.wav.part"));
    auto tags = dc::tags::read_tags(copy);
    ASSERT_TRUE(tags.ok());
    EXPECT_EQ(tags.value().title, "Request");
    std::filesystem::remove_all(folder, ec);
}

/// A drive that is removed before the copy gives an error and leaves no file.
TEST(GuestDrive, TakeFromRemovedDriveFails) {
    const auto folder = dc::library::guest_session_folder("test-removed");
    std::error_code ec;
    std::filesystem::remove_all(folder, ec);
    dc::library::GuestFile file;
    {
        const GuestDrive drive("removed");
        drive.add_song("Gone.wav", "Gone", 120.0);
        auto catalog = catalog_guest_drive(drive.root());
        ASSERT_TRUE(catalog.ok());
        file = catalog.value().files.at(0);
    }
    auto taken = dc::library::take_guest_file(file, folder);
    ASSERT_FALSE(taken.ok());
    EXPECT_EQ(taken.error().code, dc::ErrorCode::not_found);
    EXPECT_FALSE(std::filesystem::exists(folder / "Gone.wav"));
    std::filesystem::remove_all(folder, ec);
}

/// A song imported to the library is a track whose path is the copy, not the drive of the guest.
TEST(GuestDrive, ImportToLibrary) {
    auto lib = open_memory();
    ASSERT_TRUE(lib);
    const auto folder = std::filesystem::temp_directory_path() / "dc_library_guest_import_library";
    std::error_code ec;
    std::filesystem::remove_all(folder, ec);
    const GuestDrive drive("import");
    drive.add_song("Request.wav", "Request", 128.0);
    auto catalog = catalog_guest_drive(drive.root());
    ASSERT_TRUE(catalog.ok());
    auto imported = dc::library::import_guest_file(*lib, catalog.value().files.at(0), folder);
    ASSERT_TRUE(imported.ok()) << imported.error().message;
    auto track = lib->find_track(imported.value().track);
    ASSERT_TRUE(track.ok() && track.value());
    EXPECT_EQ(track.value()->path, folder / "Request.wav");
    EXPECT_EQ(track.value()->title, "Request");
    ASSERT_TRUE(track.value()->bpm);
    EXPECT_DOUBLE_EQ(*track.value()->bpm, 128.0);
    std::filesystem::remove_all(folder, ec);
}
