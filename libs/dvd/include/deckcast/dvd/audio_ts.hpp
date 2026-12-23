// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The AUDIO_TS folder of a DVD-Audio disc (Dub milestone 8, step 7): the simple audio manager (AUDIO_PP.IFO), the
/// audio manager (AUDIO_TS.IFO), and for each group an audio title set (ATS_NN_0.IFO) with its audio objects
/// (ATS_NN_M.AOB) of LPCM audio, and the .BUP copies. The layout follows the clean-room note
/// dub/clean-room/dvda-format.md of the project files, which comes from the public "Unofficial DVD-Audio
/// Specification" pages. The writer makes no menu, no still pictures, no MLP and no CPPM. Fields that the note marks
/// as unsure get the values that the note observed.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace dc::dvd {

/// The order of the samples of a surround format in the LPCM packs. No written source gives it, so the writer has two
/// orders. Each order puts two samples of each channel of a block together: the high 16 bits of the channels for the
/// first sample, then for the second sample, then for 24 bits the low bytes in the same order.
enum class DvdAudioSampleOrder : u8 {
    /// The order that dvda-author writes (seen in its output files, a black-box study): the later channels first, in
    /// blocks that depend on the channel count and the sample size only (16 bits: 3 channels [2][0 1], 4 [2 3][0 1],
    /// 5 [3 4][0 1 2], 6 [3 4 5][0 1 2]; 24 bits: the same, but 6 channels [2 3 4 5][0 1]). It is for 3 to 6
    /// channels with both groups at one rate and one size; other formats use channel_groups.
    dvda_author,
    /// The order of the figures of the Toshiba patent DE69926693T2: group 1, then group 2; at half rate, frames 0 and 1
    /// of group 1, frames 0 and 2 of group 2, then frames 2 and 3 of group 1.
    channel_groups,
};

/// The PCM format of a DVD-Audio group.
struct DvdAudioFormat {
    u32 sample_rate{48'000};  ///< 44100, 48000, 88200, 96000, 176400 or 192000.
    u32 bits{24};             ///< 16 or 24.
    u32 channels{2};          ///< 1 or 2, or all the channels of the two groups of a surround format.
    /// The channel assignment code (0 to 20) of a surround format, or no value for mono (0) or stereo (1). The samples
    /// of a sample frame follow the speakers of the assignment: group 1, then group 2 (see dvd_audio_channels.hpp).
    std::optional<u8> assignment{};
    /// The rate of group 2: 0 for the rate of group 1, or half of 88.2 or 96 kHz. At half rate, the writer takes the
    /// group 2 samples of the even sample frames only, so the caller must filter group 2 first.
    u32 sample_rate2{0};
    u32 bits2{0};  ///< The sample size of group 2: 0 for the size of group 1, or 16 when group 1 has 24 bits.
    /// The order of the surround samples in the packs. The streams do not record it, so read_aob_lpcm() must be told.
    DvdAudioSampleOrder sample_order{DvdAudioSampleOrder::dvda_author};

    /// Compares all fields.
    friend bool operator==(const DvdAudioFormat&, const DvdAudioFormat&) = default;
};

/// Tells if the writer can write a format: a DVD-Audio rate, 16 or 24 bits, and 1 or 2 channels; or, with an
/// assignment, the channels of the assignment and the group rules of is_valid_channel_groups() with 16 or 24 bits.
[[nodiscard]] bool is_valid_dvd_audio_format(const DvdAudioFormat& format) noexcept;

/// Gives the samples of each channel in one LPCM frame: 40 at 44.1 or 48 kHz, 80 at 88.2 or 96 kHz, 160 at 176.4
/// or 192 kHz.
[[nodiscard]] u32 dvd_audio_frame_samples(u32 sample_rate) noexcept;

/// Gives the bytes of one LPCM frame of a format.
[[nodiscard]] u32 dvd_audio_frame_bytes(const DvdAudioFormat& format) noexcept;

/// Gives the LPCM bytes of one second of a format.
[[nodiscard]] u64 dvd_audio_bytes_per_second(const DvdAudioFormat& format) noexcept;

/// Gives the code of a sample rate in the LPCM header and the IFO files (0 48 kHz, 1 96 kHz, 2 192 kHz, 8 44.1 kHz,
/// 9 88.2 kHz, 10 176.4 kHz), or 15 for another rate.
[[nodiscard]] u8 dvd_audio_rate_code(u32 sample_rate) noexcept;

/// One track of a group: the samples of each channel and a title (the title is for the caller; the AUDIO_TS files
/// hold no text).
struct DvdAudioTrack {
    u64 samples{0};     ///< The samples of each channel.
    std::string title;  ///< The title.
};

/// One group of the disc (1 to 9): one audio title set with one title, whose tracks play without gaps.
struct DvdAudioGroup {
    DvdAudioFormat format;              ///< The format of all tracks.
    std::vector<DvdAudioTrack> tracks;  ///< The tracks, 1 to 99.
};

/// Reads the next samples of a track, interleaved by channel (at the rate of group 1 for a surround format), as signed
/// values in the range of the bits of the format. The writer reads each track from its start to its end, in order.
/// out.size() is a whole number of sample frames.
using DvdAudioReadFn = std::function<Result<void>(usize group, usize track, std::span<s32> out)>;

/// Tells the progress: the samples done and the total, over all tracks.
using DvdAudioProgressFn = std::function<void(u64 done, u64 total)>;

/// One file of the AUDIO_TS folder, in disc order.
struct AudioTsFile {
    std::string name;  ///< The file name, for example "ATS_01_1.AOB".
    u64 sectors{0};    ///< The size in 2048-byte sectors.
};

/// Where a track is.
struct AudioTsTrack {
    u64 first_pts{0};     ///< The PTS of the first sample (90 kHz). Each title starts at 585.
    u64 length_pts{0};    ///< The length in PTS ticks.
    u64 first_sector{0};  ///< The first sector, relative to the first AOB file of its title set.
    u64 last_sector{0};   ///< The last sector, relative to the first AOB file of its title set.
};

/// What write_audio_ts() wrote.
struct AudioTsReport {
    std::vector<AudioTsFile> files;                 ///< The files, in the order that they must have on the disc.
    std::vector<std::vector<AudioTsTrack>> tracks;  ///< The tracks of each group.
    u64 sectors{0};                                 ///< All sectors of the folder.
};

/// The first PTS of each title.
inline constexpr u64 kDvdAudioFirstPts = 585;
/// The most sectors of one AOB file (1,073,709,056 bytes).
inline constexpr u64 kAobMaxSectors = 524'272;

/// Writes the AUDIO_TS folder of the groups into folder (which is made). first_sector is the absolute sector on the
/// disc of AUDIO_PP.IFO; the files must follow it on the disc, contiguous and in the order of the report, because
/// AUDIO_PP.IFO holds absolute sectors. It fails with invalid_argument for no groups, more than 9 groups, a group with
/// no tracks or more than 99, a track with no samples or a format that is not valid, with conflict when cancel becomes
/// true, and with the error of read or of a file.
[[nodiscard]] Result<AudioTsReport> write_audio_ts(const std::filesystem::path& folder,
                                                   const std::vector<DvdAudioGroup>& groups, const DvdAudioReadFn& read,
                                                   u64 first_sector = 0, const DvdAudioProgressFn& progress = {},
                                                   const std::atomic<bool>* cancel = nullptr);

/// Writes AUDIO_PP.IFO of a folder again for a new first_sector (the absolute sector of AUDIO_PP.IFO on the disc),
/// with the groups and the report of write_audio_ts(). The disc image uses it when it knows where the folder goes. The
/// other files do not change. It fails with invalid_argument when the report has another number of groups, and with
/// io when the file cannot be written.
[[nodiscard]] Result<void> write_audio_pp(const std::filesystem::path& folder, const std::vector<DvdAudioGroup>& groups,
                                          const AudioTsReport& report, u64 first_sector);

/// The LPCM audio of an AOB file, read back.
struct AobAudio {
    DvdAudioFormat format;     ///< The format of the first LPCM pack.
    std::vector<s32> samples;  ///< The samples, interleaved by channel. A half-rate group 2 sample comes twice.
    u64 first_pts{0};          ///< The PTS of the first pack.
};

/// Reads the LPCM packs of the AOB bytes (one or more files joined) and decodes the samples, with the sample order
/// of a surround stream (the format of the result has it). It fails with invalid_argument for bytes that are not
/// 2048-byte packs, and with unsupported for MLP or a format that changes.
[[nodiscard]] Result<AobAudio> read_aob_lpcm(std::span<const u8> bytes,
                                             DvdAudioSampleOrder order = DvdAudioSampleOrder::dvda_author);

}  // namespace dc::dvd
