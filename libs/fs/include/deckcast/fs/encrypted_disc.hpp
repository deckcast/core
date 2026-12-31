// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The readers of game discs whose files are encrypted: Wii, Wii U and PlayStation 3. They need the keys of the user
/// (disc_keys.hpp). The readers try each key and check the result, so the order of the keys has no effect:
///
/// - Wii: the common key, or the title key of the partition. The hash of the first data block tells if a key is right.
/// - Wii U: the key of the disc and the common key. The signatures of the partition table and of the file tables tell
/// if
///   a key is right.
/// - PlayStation 3: the key of the disc. The first bytes of the program EBOOT.BIN tell if a key is right.
///
/// The readers fail with unsupported when a build has no OpenSSL.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/disc_keys.hpp>
#include <deckcast/fs/volume.hpp>

#include <memory>
#include <span>
#include <string>
#include <vector>

namespace dc::fs {

/// The partitions of a disc as the folders of one volume. Each partition has its own file system.
class PartitionedVolume final : public Volume {
public:
    /// Makes an empty volume.
    PartitionedVolume() { root_.folder = true; }

    /// Adds a partition. A name that the volume already has gets a number.
    /// @param name The name of the folder.
    /// @param source The data of the partition, which volume can use. It can be nullptr.
    /// @param volume The file system.
    void add(std::string name, std::unique_ptr<BlockSource> source, std::unique_ptr<Volume> volume);
    /// Counts a partition that no key opens.
    void add_locked() noexcept { ++locked_; }

    /// Gives the number of partitions in the volume.
    [[nodiscard]] usize size() const noexcept { return parts_.size(); }
    /// Gives the number of partitions that no key opens.
    [[nodiscard]] usize locked() const noexcept { return locked_; }

    /// Lists the partitions, or a folder of a partition.
    [[nodiscard]] Result<std::vector<Entry>> list(const Entry& folder) override;
    /// Reads bytes of a file of a partition.
    [[nodiscard]] Result<usize> read(const Entry& file, u64 offset, std::span<u8> out) override;

protected:
    /// The case of ASCII letters is not significant.
    [[nodiscard]] bool names_match(std::string_view entry_name, std::string_view path_part) const override;

private:
    /// One partition.
    struct Part {
        std::string name;
        std::unique_ptr<BlockSource> source;
        std::unique_ptr<Volume> volume;
    };
    /// Gives the partition of an entry and changes the entry to that of the partition. The root and an entry of another
    /// volume give nullptr.
    Part* part_of(Entry& entry);

    std::vector<Part> parts_;
    usize locked_{0};
};

/// Opens the partitions of a Wii disc that the keys decrypt. A disc without a partition that opens gives an empty
/// volume whose locked() is not 0. It fails with parse for a source that is not a Wii disc.
/// @param source The disc. It must live longer than the volume.
/// @param keys The keys of the user.
[[nodiscard]] Result<std::unique_ptr<PartitionedVolume>> open_wii_disc(BlockSource& source,
                                                                       std::span<const DiscKey> keys);

/// Tells if a source starts with the text of a Wii U disc ("WUP-").
[[nodiscard]] bool has_wii_u_disc(BlockSource& source);

/// Opens the partitions of a Wii U disc that the keys decrypt. Without the key of the disc, the number of partitions is
/// not known, and locked() is 1. It fails with parse for a source that is not a Wii U disc.
/// @param source The disc. It must live longer than the volume.
/// @param keys The keys of the user.
[[nodiscard]] Result<std::unique_ptr<PartitionedVolume>> open_wii_u_disc(BlockSource& source,
                                                                         std::span<const DiscKey> keys);

/// What open_ps3_disc() found.
enum class Ps3Disc : u8 {
    other,      ///< Not a PlayStation 3 disc.
    plain,      ///< A PlayStation 3 disc that is not encrypted, for example an image that a program decrypted.
    decrypted,  ///< An encrypted disc, and a key opens it.
    locked,     ///< An encrypted disc, and no key opens it.
};

/// Finds the encrypted parts of a PlayStation 3 disc and puts a source that decrypts them in the place of source. For a
/// locked disc, the new source gives unsupported for the encrypted parts, so that a program does not extract encrypted
/// bytes as files. Another disc keeps its source.
/// @param source The disc in blocks of 2048 bytes. It stays valid for all results.
/// @param keys The keys of the user.
[[nodiscard]] Ps3Disc open_ps3_disc(std::unique_ptr<BlockSource>& source, std::span<const DiscKey> keys);

}  // namespace dc::fs
