// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Shows the tracks of a disc image as files, for discs without a file system (PC Engine, PC-FX and Jaguar discs). An
/// audio track is a WAV file, a Mode 1 track is an ISO file of 2048-byte sectors, and a Mode 2 track is a file of raw
/// 2352-byte sectors. The programs that the boot sector names are files too.
///
/// raw_sector_header() and read_raw_sector_file() give the bytes of a file of raw sectors with a RIFF header. The image
/// browser also uses them for the video and sound files of CD-ROM XA discs.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/console_disc.hpp>
#include <deckcast/fs/disc_image.hpp>
#include <deckcast/fs/volume.hpp>

#include <array>
#include <span>
#include <vector>

namespace dc::fs {

/// The bytes of the RIFF header of a file of raw sectors.
inline constexpr usize kRawSectorHeaderBytes = 44;

/// Gives the 44-byte header of a WAV file with the audio sectors of a CD: 44100 Hz, 16 bits, two channels.
/// @param sectors The number of 2352-byte sectors.
[[nodiscard]] std::array<u8, kRawSectorHeaderBytes> wav_sector_header(u32 sectors) noexcept;

/// Gives the 44-byte header of a RIFF file of type "CDXA", which Windows makes when it copies a file with Form 2
/// sectors. Media programs know this type.
/// @param sectors The number of 2352-byte sectors.
/// @param file The entry of the file, with its CD-ROM XA attributes.
[[nodiscard]] std::array<u8, kRawSectorHeaderBytes> cdxa_sector_header(u32 sectors, const Entry& file) noexcept;

/// Reads bytes of a file that is a header and then raw 2352-byte sectors of an image. It gives the number of bytes that
/// it read, which is less than the size of out only at the end of the file.
/// @param image The image with the sectors.
/// @param header The header, which can be empty.
/// @param first The first sector (LBA).
/// @param sectors The number of sectors.
/// @param offset The first byte of the file to read.
/// @param out Where the bytes go.
[[nodiscard]] Result<usize> read_raw_sector_file(DiscImage& image, std::span<const u8> header, s32 first, u32 sectors,
                                                 u64 offset, std::span<u8> out);

/// The tracks of an image as the files of one folder. The image must live longer than the volume.
class TrackVolume final : public Volume {
public:
    /// Makes one file for each program of the disc and for each track.
    /// @param image The image.
    /// @param disc The facts of the disc. The tracks of a Jaguar disc after the first session hold programs, so they
    /// are files of raw sectors without a WAV header.
    TrackVolume(DiscImage& image, const ConsoleDiscInfo& disc);

    /// Gives the files of the root folder. Another folder gives invalid_argument.
    [[nodiscard]] Result<std::vector<Entry>> list(const Entry& folder) override;
    /// Reads bytes of a file. An entry of another volume gives invalid_argument.
    [[nodiscard]] Result<usize> read(const Entry& file, u64 offset, std::span<u8> out) override;

private:
    /// How the bytes of a file come from its sectors.
    enum class Kind : u8 {
        wav,   ///< A WAV header and raw sectors.
        raw,   ///< Raw sectors.
        user,  ///< The 2048 bytes of user data of each sector.
    };
    /// One file.
    struct File {
        Entry entry;
        Kind kind{Kind::raw};
        s32 first{0};
        u32 sectors{0};
    };

    /// Adds a file of sectors to the root folder.
    void add_file(std::string name, Kind kind, s32 first, u32 sectors);
    /// Reads bytes of the user data of a file of 2048-byte sectors.
    [[nodiscard]] Result<usize> read_user(const File& file, u64 offset, std::span<u8> out);

    DiscImage& image_;
    std::vector<File> files_;  ///< The files. The ID of file i is i + 1.
};

}  // namespace dc::fs
