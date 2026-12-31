// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A reader of the Opera file system of 3DO discs. All numbers are big-endian and the blocks have 2048 bytes.
///
/// Block 0 has the volume label: the record type 1, five sync bytes 5Ah, the record version, the comment, the label,
/// the ID, the block size and the block count, then the root folder with up to 8 copies ("avatars") of it. A folder is
/// a chain of blocks. Each block has a header of 20 bytes (the next block, the block before, flags, the end of the used
/// bytes and the first entry) and entries of 68 bytes plus 4 bytes for each avatar. A file is contiguous, and each
/// avatar is a full copy of its data. The reader uses the first avatar.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/record_volume.hpp>

#include <string>

namespace dc::fs {

/// The facts of an Opera volume.
struct OperaInfo {
    std::string label;    ///< The volume label, usually "CD-ROM".
    std::string comment;  ///< The volume comment.
    u32 id{0};            ///< The unique ID of the volume.
    u32 blocks{0};        ///< The number of blocks of the volume.
    bool damaged{false};  ///< The reader left out a damaged folder or entry.
};

/// The facts that Opera keeps for an entry.
struct OperaFile {
    std::string type;  ///< The type of 4 characters, for example "*dir", "*lbl" or "cel ".
    u32 unique_id{0};  ///< The unique ID of the entry.
    u32 copies{1};     ///< The number of copies (avatars) of the data.
};

/// An open Opera volume. The source must live longer than the volume.
class OperaVolume final : public RecordVolume<OperaFile> {
public:
    /// Gives the facts of the volume.
    [[nodiscard]] const OperaInfo& info() const noexcept { return info_; }

private:
    /// Lets open_opera fill the volume.
    friend Result<OperaVolume> open_opera(BlockSource& source);

    /// Keeps the source.
    explicit OperaVolume(BlockSource& source) noexcept : RecordVolume(source) {}

    /// Reads the entries of the folder that starts at a block and adds them to the folder with the ID.
    [[nodiscard]] Result<void> read_folder(u32 first_block, u64 folder);

    OperaInfo info_;
};

/// Tells if a source starts with an Opera volume label.
[[nodiscard]] bool has_opera(BlockSource& source);

/// Opens the Opera volume of a source and reads all its folders. It fails with parse for a source without a valid
/// volume label and with the errors of the source.
[[nodiscard]] Result<OperaVolume> open_opera(BlockSource& source);

}  // namespace dc::fs
