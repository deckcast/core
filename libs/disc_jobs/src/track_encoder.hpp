// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The encodes of a rip: one job for each track file, and one for each decoded HDCD file. They run in the background
/// while the next track rips. Only the sources of this library use it.

#include "rip_files.hpp"

#include <deckcast/base/types.hpp>
#include <deckcast/disc_jobs/album.hpp>
#include <deckcast/disc_jobs/rip_session.hpp>
#include <deckcast/media/encode_queue.hpp>

#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace dc::disc_jobs {

/// Encodes the track files of a rip. A rip with no codec has no jobs, but it can have decoded HDCD files.
class TrackEncoder {
public:
    /// Starts the encode threads.
    /// @param files        All files of the rip.
    /// @param album        The album data, for the tags. It must live longer than the encoder.
    /// @param settings     The settings of the rip. They must live longer than the encoder.
    /// @param track_total  The number of audio tracks of the disc, for the tags.
    /// @param on_encode    RipEvents::on_encode. It can be empty.
    TrackEncoder(const std::vector<FileState>& files, const AlbumMetadata& album, const RipSettings& settings,
                 int track_total, std::function<void(int, f64, bool, const std::string&)> on_encode);

    /// Queues the encode of a complete WAV file, with the HDCD tag when the file has HDCD. With hdcd_decode, it also
    /// writes the decoded 24-bit WAV file of a file with HDCD, and queues its FLAC encode.
    /// @param file  The file. A failed decode goes into its result.
    void add(FileState& file);

    /// Waits for all encodes, writes their results into the files, and removes the WAV files that nobody needs.
    /// @param files  All files of the rip.
    void finish(std::vector<FileState>& files);

private:
    using Tags = std::vector<std::pair<std::string, std::string>>;

    /// Writes the decoded file of a track with HDCD and queues its encode.
    void add_hdcd(FileState& file, Tags tags);

    /// Queues one FLAC, ALAC or lossy encode with the settings that all encodes share.
    media::JobId submit(const std::filesystem::path& wav, const std::filesystem::path& output,
                        media::EncoderOptions options);

    /// Gives why a job failed, or an empty text.
    [[nodiscard]] std::string error_of(const std::map<int, media::JobId>& jobs, int number) const;

    const AlbumMetadata& album_;
    const RipSettings& settings_;
    int track_total_;
    std::map<std::filesystem::path, int> number_of_output_;  // Does not change while the queue runs.
    std::map<int, media::JobId> track_jobs_;
    std::map<int, media::JobId> hdcd_jobs_;
    media::EncodeQueue queue_;  // The last member: its workers stop before the maps go away.
};

}  // namespace dc::disc_jobs
