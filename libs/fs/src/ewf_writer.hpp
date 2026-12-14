// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The segment writer of EWF images: it writes the file headers, the metadata sections, the chunks in groups with
/// their tables, and the end sections, and it starts a new segment file when one is full. write_ewf() and
/// write_logical() use it.

#include "ewf_internal.hpp"

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/ewf.hpp>

#include <array>
#include <filesystem>
#include <fstream>
#include <span>
#include <string_view>
#include <vector>

namespace dc::fs::ewf {

/// What the segment writer writes.
struct WriterSetup {
    int version{1};                                    ///< 1 (E01, L01) or 2 (Ex01).
    bool logical{false};                               ///< Logical evidence (L01).
    EwfCompression compression{EwfCompression::fast};  ///< The compression of the chunks.
    u64 segment_bytes{1500ULL << 20U};                 ///< The largest segment file.
    EwfMedia media{EwfMedia::fixed};                   ///< The media type.
    bool physical{true};                               ///< The physical drive flag.
    EwfCase info;                                      ///< The case facts.
    std::vector<EwfErrorRange> errors;                 ///< The sectors that could not be read.
    u32 bytes_per_sector{512};                         ///< The bytes of a sector.
    u32 sectors_per_chunk{64};                         ///< The sectors of a chunk.
    u64 sectors{0};                                    ///< The sectors of the media.
    u64 chunks{0};                                     ///< The chunks that will be written.
};

/// Writes the segment files of one image. Call start(), then add_chunk() for each chunk in order, then finish().
/// When the writer is destroyed before finish() ends, it removes its temporary files.
class Writer {
public:
    /// Keeps the setup. stem is the path of the image without an extension.
    Writer(const std::filesystem::path& stem, const WriterSetup& setup);
    /// Removes the temporary files of a write that did not end.
    ~Writer();
    Writer(const Writer&) = delete;
    Writer& operator=(const Writer&) = delete;

    /// Opens the first segment file and writes its metadata sections.
    [[nodiscard]] Result<void> start();
    /// Writes one chunk: the full chunk size, or less for the last chunk.
    [[nodiscard]] Result<void> add_chunk(std::span<const u8> data);
    /// Writes the end sections (the ltree text of logical evidence when it is not empty, the digests) and renames
    /// the files. Gives the segment files.
    [[nodiscard]] Result<std::vector<std::filesystem::path>> finish(const std::array<u8, 16>& md5,
                                                                    const std::array<u8, 20>& sha1,
                                                                    std::span<const u8> ltree);

private:
    /// The place of one chunk in the open group.
    struct Entry {
        u64 offset{0};           ///< The offset in the segment file.
        u32 size{0};             ///< The stored bytes.
        bool compressed{false};  ///< zlib data.
    };

    /// Gives the path of segment file number.
    [[nodiscard]] std::filesystem::path segment_path(usize number) const;
    /// Opens the next segment file.
    [[nodiscard]] Result<void> open_segment();
    /// Starts a group of chunks.
    [[nodiscard]] Result<void> open_group();
    /// Ends the group of chunks with its tables.
    [[nodiscard]] Result<void> close_group();
    /// Writes bytes at the end of the segment file.
    [[nodiscard]] Result<void> put(std::span<const u8> bytes);
    /// Writes bytes at an earlier offset.
    [[nodiscard]] Result<void> patch(u64 at, std::span<const u8> bytes);
    /// Writes a version 1 section.
    [[nodiscard]] Result<void> section1(std::string_view type, std::span<const u8> data);
    /// Writes a version 2 section.
    [[nodiscard]] Result<void> section2(u32 type, std::span<const u8> data);
    /// Writes a version 2 descriptor after its data.
    [[nodiscard]] Result<void> descriptor2(u32 type, u64 data_bytes, u32 padding);
    /// Makes a version 1 descriptor. self makes the descriptor of a next or done section, which points to itself.
    [[nodiscard]] static std::array<u8, kDescriptor1Bytes> descriptor1(std::string_view type, u64 at, u64 data_bytes,
                                                                       bool self);
    /// Gives the version 1 volume section data.
    [[nodiscard]] std::vector<u8> volume_data() const;
    /// Gives the version 1 header2 section data.
    [[nodiscard]] Result<std::vector<u8>> header2_data() const;
    /// Gives the version 1 header section data.
    [[nodiscard]] Result<std::vector<u8>> header_data() const;
    /// Gives a version 2 serialized object with one "main" object.
    [[nodiscard]] static Result<std::vector<u8>> object_data(std::string_view tags, std::string_view values);

    WriterSetup setup_;
    std::filesystem::path first_;
    std::vector<std::filesystem::path> finals_;
    std::vector<std::filesystem::path> temps_;
    std::ofstream out_;
    u64 offset_{0};
    u64 previous_{0};
    usize segment_{0};
    bool group_open_{false};
    u64 group_start_{0};
    u64 group_first_{0};
    u64 chunks_written_{0};
    std::vector<Entry> entries_;
    std::array<u8, 16> set_id_{};
    s64 acquired_{0};
    s64 system_{0};
    bool done_{false};
};

}  // namespace dc::fs::ewf
