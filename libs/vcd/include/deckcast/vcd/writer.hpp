// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The writer of a Video CD or of a Super Video CD. DiscWriter::plan() opens the MPEG files, checks them and gives each
/// part of the disc its place. write() then writes the raw 2352-byte sectors of the full disc in order, as a BIN file
/// or for a CD writer. cue_sheet() gives the CUE sheet of the BIN file.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_sink.hpp>
#include <deckcast/fs/iso_builder.hpp>
#include <deckcast/vcd/disc.hpp>
#include <deckcast/vcd/mpeg_stream.hpp>
#include <deckcast/vcd/tables.hpp>

#include <array>
#include <atomic>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::vcd {

/// A file of the data track that is not a part of the Video CD format, such as the CD-i program or a file of the user.
struct DataFile {
    std::string path;     ///< The path on the disc, such as "/CDI/CDI_VCD.APP".
    u64 size{0};          ///< The size in bytes.
    fs::FileReader read;  ///< The data.
};

/// Gets the progress: the units done and the units in all.
using Progress = std::function<void(u64 done, u64 total)>;

/// Options for DiscWriter::plan().
struct PlanOptions {
    std::vector<DataFile> files;               ///< More files for the data track.
    fs::DateTime date;                         ///< The date of the volume and of its files. Not set: now.
    bool any_stream{false};                    ///< Also accept MPEG files that do not agree with the format. Some
                                               ///< players can play them. The problems are then warnings.
    const std::atomic<bool>* cancel{nullptr};  ///< When it becomes true, the plan stops.
    Progress progress;                         ///< Gets the bytes of the MPEG files that are read.
};

/// The place of an MPEG track.
struct TrackPlace {
    u8 number{2};              ///< The track number on the disc, from 2.
    u32 pregap{0};             ///< The sector of INDEX 00.
    u32 sector{0};             ///< The sector of INDEX 01 and of the file.
    u32 front{0};              ///< The empty sectors of the file before the stream.
    u32 packs{0};              ///< The packs of the stream.
    u32 sectors{0};            ///< The sectors of the file.
    std::vector<u32> entries;  ///< The sectors of the entries, without the start of the track.
};

/// The place of a segment item.
struct SegmentPlace {
    u32 first{0};     ///< The index of its first segment.
    u32 segments{0};  ///< The number of segments.
    u32 sector{0};    ///< Its first sector.
    u32 packs{0};     ///< The packs of the stream.
};

/// Plans and writes one disc.
class DiscWriter {
public:
    /// Checks the disc, reads the MPEG files and places all parts. It fails when the disc has an error.
    [[nodiscard]] static Result<DiscWriter> plan(Disc disc, const PlanOptions& options = {});

    /// Gives the disc.
    [[nodiscard]] const Disc& disc() const noexcept { return disc_; }
    /// Gives the places of the tracks.
    [[nodiscard]] const std::vector<TrackPlace>& tracks() const noexcept { return tracks_; }
    /// Gives the places of the segment items.
    [[nodiscard]] const std::vector<SegmentPlace>& segments() const noexcept { return segments_; }
    /// Gives the size of track 1 in sectors.
    [[nodiscard]] u32 data_sectors() const noexcept { return data_sectors_; }
    /// Gives the size of the disc in sectors, with the empty sectors at its end.
    [[nodiscard]] u32 sectors() const noexcept { return sectors_; }
    /// Gives the warnings of the disc and of its MPEG files.
    [[nodiscard]] const std::vector<Problem>& problems() const noexcept { return problems_; }

    /// Writes all sectors of the disc to a sink with 2352-byte blocks, from block 0. progress gets sectors.
    Result<void> write(fs::BlockSink& raw, const Progress& progress = {}, const std::atomic<bool>* cancel = nullptr);

    /// Gives the CUE sheet for a BIN file of the disc.
    [[nodiscard]] std::string cue_sheet(std::string_view bin_name) const;

private:
    /// A file of the data track with its place.
    struct PlacedFile {
        DataFile file;  ///< The file.
        u32 sector{0};  ///< Its first sector.
        u8 xa_file{0};  ///< The XA file number.
        /// Gives the number of its sectors.
        [[nodiscard]] u32 sectors() const noexcept;
    };

    /// Opens the MPEG files of the tracks and of the segment items.
    Result<void> open_streams(const PlanOptions& options);
    /// Adds the problems of a stream. It gives true when the stream can be used.
    bool accept(const StreamFacts& facts, StreamUse use, const std::string& name, bool any_stream);
    /// Gives each part of the disc its place.
    Result<void> place(const PlanOptions& options);
    /// Places the tracks after the data track, and finds the sectors of the entries.
    void place_tracks();
    /// Makes INFO, ENTRIES and the tables of a Super Video CD, whose bytes need the places of the tracks.
    void make_tables();
    /// Adds a file to the data track.
    void add_file(std::string path, std::vector<u8> bytes, u32 sector, u8 xa_file = 0);
    /// Makes the volume descriptors and the folders.
    Result<void> make_volume(const PlanOptions& options);

    Disc disc_;
    std::vector<PackFile> track_files_;
    std::vector<PackFile> segment_files_;
    std::vector<TrackPlace> tracks_;
    std::vector<SegmentPlace> segments_;
    std::vector<PlacedFile> files_;
    std::vector<EntryPlace> entries_;
    ControlTables control_;
    ControlTables extended_;
    std::vector<u8> volume_;
    std::vector<u64> volume_ends_;
    std::vector<Problem> problems_;
    u32 data_sectors_{0};
    u32 sectors_{0};
};

/// Gives the 12 position bytes of a scan information block (Super Video CD): the access points before and after the
/// picture, and the access points 10 seconds before and after it. index is the access point of the group of pictures.
/// on_point is false for a later picture of the group: its access point before is then the start of the group. A
/// position is a pack number, which is also the sector from the start of the track.
[[nodiscard]] std::array<u8, 12> scan_positions(std::span<const AccessPoint> points, usize index,
                                                bool on_point) noexcept;

}  // namespace dc::vcd
