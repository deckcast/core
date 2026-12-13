// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Guest drives: a person in the audience gives the DJ a USB drive with a song on it. The program
/// shows the audio files of the drive at once with catalog_guest_drive(). The DJ picks the songs to
/// keep, and the program takes a copy of each one before the drive goes back:
///
/// - In memory, to play now: dc::read_file_bytes() and dc::audio::open_memory_reader().
/// - In a temporary folder, for this session: take_guest_file() with guest_session_folder().
/// - In the library: import_guest_file(), which copies the file to a library folder and adds the track.
///
/// After the copies, no file is open on the drive and the drive can be removed. The program only
/// reads the drive, so a removal without "eject" does not damage the files of the guest.
/// The functions are for a worker thread. Not for the audio thread.

#include <deckcast/base/file_bytes.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/library/library.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace dc::library {

/// The settings of catalog_guest_drive().
struct GuestScanOptions {
    int max_depth{8};       ///< The deepest folder level below the root to search.
    usize max_files{5000};  ///< The most audio files to give. The scan stops after this number.
    bool read_tags{true};   ///< When false, the scan gives only names and sizes (the fastest).
    /// When set, makes the acoustic fingerprint of each file, for example with
    /// dc::analysis::fingerprint_file(). An empty result means no fingerprint.
    std::function<std::vector<u32>(const std::filesystem::path&)> fingerprint;
    const std::atomic<bool>* cancel{nullptr};               ///< When it becomes true, the scan stops.
    std::function<void(usize found, usize read)> progress;  ///< Called after each file, when set.
};

/// One audio file on a guest drive.
struct GuestFile {
    std::filesystem::path path;  ///< The file on the drive.
    std::string rel_path;        ///< The path below the root of the drive, in UTF-8 with "/".
    s64 size{0};                 ///< The size in bytes.
    s64 mtime{0};                ///< The modification time, in seconds since 1970.

    std::string title;             ///< The title from the tags, or the file name without its extension.
    std::string artist;            ///< The artist.
    std::string album;             ///< The album.
    std::string genre;             ///< The genre.
    std::string key;               ///< The key from the tags, for example "8A".
    std::string isrc;              ///< The ISRC from the tags, or empty.
    std::optional<f64> bpm;        ///< The tempo from the tags.
    s64 length_ms{0};              ///< The length in milliseconds.
    int bitrate_kbps{0};           ///< The bit rate.
    int sample_rate{0};            ///< The sample rate in Hz.
    int channels{0};               ///< The number of channels.
    bool tags_read{false};         ///< True when the tags were read.
    std::vector<u32> fingerprint;  ///< The acoustic fingerprint items, when GuestScanOptions::fingerprint is set.
    std::string error;             ///< Why the tags could not be read, or empty.
};

/// The audio files of a guest drive, in the order of their relative paths.
struct GuestCatalog {
    std::vector<GuestFile> files;  ///< The audio files.
    bool truncated{false};         ///< True when the drive has more than max_files audio files.
    bool cancelled{false};         ///< True when the cancel flag stopped the scan.
};

/// Finds the audio files below the root of a drive and reads their tags and audio properties. Hidden
/// and system folders (".Trashes", "System Volume Information", "$RECYCLE.BIN") and macOS "._" files
/// are skipped. A file whose tags cannot be read is still in the catalog, with the error. A root that
/// does not exist gives ErrorCode::not_found.
[[nodiscard]] Result<GuestCatalog> catalog_guest_drive(const std::filesystem::path& root,
                                                       const GuestScanOptions& options = {});

/// Gives the folder for the guest files of this program session, in the temporary folder of the
/// system: "<temp>/DeckCast/guest/<session>". The function does not make the folder.
[[nodiscard]] std::filesystem::path guest_session_folder(std::string_view session);

/// The settings of take_guest_file().
struct TakeOptions {
    bool verify{true};  ///< When true, the copy is read again and compared with the bytes of the source.
    const std::atomic<bool>* cancel{nullptr};           ///< When it becomes true, the copy stops.
    std::function<void(u64 done, u64 total)> progress;  ///< Called while the source is read, when set.
};

/// A copy of a guest file.
struct TakenFile {
    std::filesystem::path copy;  ///< The new file.
    SharedBytes bytes;           ///< The bytes of the file, to play from memory at once.
};

/// Copies a file of a guest drive into a folder. The folder is made when it does not exist. When the
/// folder has a file with the same name, the copy gets a number: "Song (2).mp3". The copy is written
/// to a ".part" file and renamed at the end, so a removed drive never leaves a part of a file with the
/// name of a song. A read that fails gives ErrorCode::io and removes the part file.
[[nodiscard]] Result<TakenFile> take_guest_file(const GuestFile& file, const std::filesystem::path& folder,
                                                const TakeOptions& options = {});

/// A guest file in the library.
struct ImportedFile {
    TakenFile taken;   ///< The copy in the library folder.
    TrackId track{0};  ///< The track of the copy.
};

/// Copies a guest file into a library folder (take_guest_file()) and adds the copy to the library
/// (Library::scan_file()). The track refers to the copy, never to the drive of the guest.
[[nodiscard]] Result<ImportedFile> import_guest_file(Library& library, const GuestFile& file,
                                                     const std::filesystem::path& folder,
                                                     const TakeOptions& options = {});

}  // namespace dc::library
