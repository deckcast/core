// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A builder for ISO 9660 volumes with the Joliet extension. It writes a data disc, an ISO file or
/// one session of a multisession disc through a BlockSink. It keeps the date of each file and
/// folder, and writes each field of the VolumeHeader. Files of 4 GiB and more get more than one
/// extent at level 3.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_sink.hpp>
#include <deckcast/fs/iso9660.hpp>
#include <deckcast/fs/volume_header.hpp>

#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs {

/// Reads bytes of a file from a byte offset into out. The builder calls it from offset 0 to the end
/// of the file, in order, and asks for exactly out.size() bytes each time.
using FileReader = std::function<Result<void>(u64 offset, std::span<u8> out)>;

/// Gives a FileReader for a file on disk. The file is opened at the first read.
[[nodiscard]] FileReader file_reader(const std::filesystem::path& file);

/// Gives a FileReader for bytes in memory. The reader keeps the bytes.
[[nodiscard]] FileReader bytes_reader(std::vector<u8> bytes);

/// Options for IsoBuilder::build.
struct IsoBuildOptions {
    VolumeHeader header;   ///< The identifiers and the dates of the volume.
    s32 level{3};          ///< The ISO 9660 interchange level: 1 (8.3 names), 2 (31 characters) or 3 (as 2, and
                           ///< files in more than one extent).
    bool joliet{true};     ///< Also write a Joliet tree with the full Unicode names, up to 64 characters.
    u64 session_start{0};  ///< The first block of the session on the disc. The extents are absolute.
    u64 max_extent_bytes{0xFFFFF800};  ///< The largest extent. A multiple of 2048. The tests use small values.
};

/// The result of a build.
struct IsoBuildResult {
    u64 blocks{0};   ///< The number of blocks that the build wrote, from the session start.
    u64 files{0};    ///< The number of files.
    u64 folders{0};  ///< The number of folders, without the root.
};

/// Collects files and folders, then writes them as one ISO 9660 volume.
class IsoBuilder {
public:
    /// Makes a builder with an empty root folder.
    IsoBuilder();

    /// Adds a folder from a path such as "/PHOTOS/2026". The parent folders are added when they are
    /// not there, with the same date. A second add of a folder changes its date and its hidden flag.
    Result<void> add_folder(std::string_view path, const DateTime& modified, bool hidden = false);

    /// Adds a file from a path such as "/PHOTOS/IMG_0412.JPG", with its size, its date and a reader
    /// for its data. The parent folders are added when they are not there.
    Result<void> add_file(std::string_view path, u64 size, const DateTime& modified, FileReader read,
                          bool hidden = false);

    /// Writes the volume to the sink, from block 0 of the sink. Block 0 of the sink is block
    /// options.session_start of the disc.
    [[nodiscard]] Result<IsoBuildResult> build(BlockSink& sink, const IsoBuildOptions& options);

    /// Gives the ISO 9660 name of a file or a folder name at a level, without the version and
    /// without a fix for names that are the same. Exposed for the tests.
    [[nodiscard]] static std::string iso_name(std::string_view name, bool folder, s32 level);

private:
    /// One file or folder of the tree.
    struct Node {
        std::string name;             ///< The name in UTF-8.
        bool folder{false};           ///< True for a folder.
        bool hidden{false};           ///< The hidden flag.
        DateTime modified;            ///< The date of the entry.
        u64 size{0};                  ///< The size of a file in bytes.
        FileReader read;              ///< The data of a file.
        usize parent{0};              ///< The index of the parent folder.
        std::vector<usize> children;  ///< The indexes of the entries of a folder.
    };

    /// Finds or adds the folders of a path and gives the index of the last folder and the last name.
    Result<std::pair<usize, std::string>> parent_of(std::string_view path, const DateTime& modified);

    std::vector<Node> nodes_;
};

}  // namespace dc::fs
