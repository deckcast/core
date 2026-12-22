// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Read SACD disc images (Scarlet Book): the master TOC, the disc text, the stereo and multi-channel areas, their
/// tracks and text, and the audio frames of a track as DSD or as DST frames.
///
/// The reader is written from the documents of the format, not from the code of other readers (see
/// docs/modules/fs.md). It reads images whose audio is not encrypted, with 2048, 2054 or 2064 bytes in each stored
/// sector.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/formats/dsd.hpp>
#include <deckcast/fs/block_source.hpp>

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs {

/// The number of SACD frames in one second.
inline constexpr u32 kSacdFramesPerSecond = 75;

/// The bytes of one channel in one SACD frame of DSD64.
inline constexpr u32 kSacdFrameBytes = 4704;

/// A genre entry: the table (0 none, 1 general, 2 Japanese) and the index in the table.
struct SacdGenre {
    u8 table{0};   ///< The genre table.
    u16 index{0};  ///< The index or the code in the table. In the general table, 1 to 29.
};

/// The text of an album or a disc.
struct SacdText {
    std::string title;      ///< The title.
    std::string artist;     ///< The artist.
    std::string publisher;  ///< The publisher.
    std::string copyright;  ///< The copyright.
};

/// The text items of a track. The phonetic items are not kept.
struct SacdTrackText {
    std::string title;          ///< Item 1: the title.
    std::string performer;      ///< Item 2: the performer.
    std::string songwriter;     ///< Item 3: the songwriter.
    std::string composer;       ///< Item 4: the composer.
    std::string arranger;       ///< Item 5: the arranger.
    std::string message;        ///< Item 6: the message of the content provider.
    std::string extra_message;  ///< Item 7: an extra message.
    std::string copyright;      ///< Item 8: the copyright. Discs of version 2 only.
};

/// A track of an area. Times are in SACD frames (1/75 s) from the start of the area.
struct SacdTrack {
    u32 number{0};             ///< The track number in the area, from 1.
    u32 start_frame{0};        ///< The first frame of the track.
    u32 frames{0};             ///< The length of the track in frames.
    u32 start_lsn{0};          ///< The sector that holds the start of the track. A seek hint only.
    u32 sectors{0};            ///< The number of sectors of the track.
    std::vector<u32> indexes;  ///< The frames where index 2, 3 and so on start.
    std::string isrc;          ///< The ISRC, 12 characters, or empty.
    SacdGenre genre;           ///< The genre.
    SacdTrackText text;        ///< The text of the first text channel, in UTF-8 for the Latin character sets.
};

/// The frame format of an area.
enum class SacdFrameFormat : u8 {
    dst = 0,          ///< DST-coded frames of variable size.
    dsd_3_in_14 = 2,  ///< Plain DSD, three stereo frames in 14 sectors.
    dsd_3_in_16 = 3,  ///< Plain DSD, three stereo frames in 16 sectors.
};

/// An audio area: the stereo area or the multi-channel area.
struct SacdArea {
    bool multichannel{false};  ///< True for the MULCHTOC area.
    u32 toc_lsn{0};            ///< The first sector of the area TOC (TOC-1).
    u32 toc_sectors{0};        ///< The size of the area TOC in sectors.
    u32 max_byte_rate{0};      ///< The highest byte rate of the audio, in bytes each second.
    u32 sample_rate{0};        ///< The DSD rate: 2822400.
    SacdFrameFormat format{SacdFrameFormat::dsd_3_in_14};  ///< The frame format.
    u32 channels{0};                                       ///< The number of channels: 2, 5 or 6.
    u8 speaker_config{0};                                  ///< 0 stereo, 3 five channels, 4 5.1.
    u32 play_frames{0};                                    ///< The total play time in frames.
    u32 track_offset{0};                                   ///< The tracks on earlier discs of the album set.
    u32 first_lsn{0};                                      ///< The first audio sector.
    u32 last_lsn{0};                                       ///< The last audio sector, inclusive.
    u8 charset{0};                                         ///< The character set of the area and track text (1 to 7).
    std::string description;                               ///< The area description.
    std::string copyright;                                 ///< The area copyright.
    std::vector<SacdTrack> tracks;                         ///< The tracks, in order.
    u32 access_step{0};                                    ///< The frames between the entries of the access list.
    std::vector<u32> access_lsns;  ///< The sector where each frame n × access_step starts. DST areas only.

    /// Gives the number of bytes in one plain DSD frame: channels × 4704.
    [[nodiscard]] u32 frame_bytes() const noexcept { return channels * kSacdFrameBytes; }
};

/// The facts of an SACD image, from its master TOC and area TOCs.
struct SacdDisc {
    u32 stored_sector_size{2048};           ///< The size of a sector in the image: 2048, 2054 or 2064.
    u8 version_major{0};                    ///< The format version, major (1 or 2).
    u8 version_minor{0};                    ///< The format version, minor (20).
    u16 set_size{0};                        ///< The number of discs in the album.
    u16 sequence{0};                        ///< The number of this disc in the album, from 1.
    std::string album_catalog;              ///< The album catalogue number, without the padding.
    std::string disc_catalog;               ///< The disc catalogue number, without the padding.
    std::array<SacdGenre, 4> album_genres;  ///< The album genres.
    std::array<SacdGenre, 4> disc_genres;   ///< The disc genres.
    bool hybrid{false};                     ///< True when the disc has a CD layer.
    u16 year{0};                            ///< The disc date: year, or 0.
    u8 month{0};                            ///< The disc date: month, or 0.
    u8 day{0};                              ///< The disc date: day, or 0.
    u8 charset{0};                          ///< The character set of the disc text.
    std::string language;                   ///< The language of the first text channel, for example "en".
    SacdText album;                         ///< The album text of the first text channel.
    SacdText disc;                          ///< The disc text of the first text channel.
    std::optional<SacdArea> stereo;         ///< The stereo area, when there is one.
    std::optional<SacdArea> multichannel;   ///< The multi-channel area, when there is one.
};

/// One audio frame of an area, as the image holds it.
struct SacdFrame {
    u32 time{0};            ///< The frame number from the start of the area.
    bool dst{false};        ///< True for a DST frame.
    std::vector<u8> bytes;  ///< Plain DSD: channels × 4704 bytes, interleaved. DST: the coded frame.
};

/// Reads the master TOC and the area TOCs of an SACD image. Gives ErrorCode::parse when the image is not an SACD
/// image, and ErrorCode::unsupported for a version or a sample rate that the reader does not know.
[[nodiscard]] Result<SacdDisc> read_sacd(BlockSource& source);

/// Reads the frames of an area from frame first, up to count frames, in time order. The selection uses the time
/// codes in the audio sectors, so it is exact.
[[nodiscard]] Result<std::vector<SacdFrame>> read_sacd_frames(BlockSource& source, const SacdDisc& disc,
                                                              const SacdArea& area, u32 first, u32 count);

/// Reads a track of a plain DSD area as DSD audio. A DST frame that holds plain DSD is accepted. A DST-coded frame
/// gives ErrorCode::unsupported: use read_sacd_frames for the DST frames.
[[nodiscard]] Result<formats::DsdAudio> read_sacd_track(BlockSource& source, const SacdDisc& disc, const SacdArea& area,
                                                        const SacdTrack& track);

/// Converts SACD text to UTF-8. Character sets 0, 1, 2 and 7 are ISO 646 or ISO 8859-1. The other character sets
/// (Japanese, Korean and Chinese) are given back without a change.
[[nodiscard]] std::string sacd_text_to_utf8(std::string_view text, u8 charset);

}  // namespace dc::fs
