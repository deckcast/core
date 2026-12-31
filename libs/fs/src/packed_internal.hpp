// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The parts of the compressed image readers and writers that are in more than one source file.

#include "byte_source.hpp"
#include "image_io.hpp"

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/packed_image.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <vector>

namespace dc::fs::detail {

/// A source of a compressed image with its facts.
class PackedByteSource : public ByteSource {
public:
    /// Makes a source of size bytes with the facts of the image.
    PackedByteSource(u64 size, PackedInfo info) : ByteSource(size, 512), info_(std::move(info)) { info_.size = size; }
    /// Gives the facts of the image.
    [[nodiscard]] const PackedInfo& info() const noexcept { return info_; }

protected:
    /// Changes the size of the image and of the facts.
    void set_size(u64 size) noexcept {
        set_byte_size(size);
        info_.size = size;
    }
    /// Changes the facts.
    PackedInfo& mutable_info() noexcept { return info_; }

private:
    PackedInfo info_;
};

/// How a block of a block table is stored.
enum class BlockKind : u8 {
    zero,     ///< No data: zeros.
    plain,    ///< The bytes as they are.
    deflate,  ///< A raw deflate stream.
    zlib,     ///< A zlib stream, or a raw deflate stream (the reader looks at the header).
    lz4,      ///< An LZ4 block.
    lzo,      ///< An LZO1X stream.
    bzip2,    ///< A bzip2 stream.
};

/// One block of a block table: where its stored bytes are in the data, and how they are stored.
struct TableBlock {
    u64 offset{0};                    ///< The offset in the data (the files, one after the other).
    u32 stored{0};                    ///< The stored bytes.
    BlockKind kind{BlockKind::zero};  ///< The storage.
};

/// A part of the data in one file: the data of a block table can be in more than one file (ISZ segments).
struct DataPart {
    u64 start{0};   ///< The offset in the data.
    u64 length{0};  ///< The bytes.
    usize file{0};  ///< The file.
    u64 offset{0};  ///< The offset in the file.
};

/// Gives a source of the blocks of a table.
/// @param files The files that hold the data.
/// @param parts Where each file is in the data, in order.
/// @param blocks The blocks. All blocks have the same expanded size.
/// @param block_bytes The expanded size of a block.
/// @param size The bytes of the image.
/// @param format The format, for PackedInfo.
[[nodiscard]] std::unique_ptr<PackedByteSource> make_table_source(std::vector<std::unique_ptr<RandomFile>> files,
                                                                  std::vector<DataPart> parts,
                                                                  std::vector<TableBlock> blocks, u32 block_bytes,
                                                                  u64 size, PackedFormat format);
/// Gives a source of the blocks of a table in one file, where the offsets of the blocks are offsets in the file. A
/// block outside the file gives parse.
[[nodiscard]] Result<std::unique_ptr<PackedByteSource>> table_of_one_file(std::unique_ptr<RandomFile> file,
                                                                          std::vector<TableBlock> blocks,
                                                                          u32 block_bytes, u64 size,
                                                                          PackedFormat format);

/// Gives the format of an image container of a Nintendo console (GCZ, WBFS, CISO, WUX, WIA or RVZ) from its header, or
/// unknown.
[[nodiscard]] PackedFormat detect_game_container(const std::filesystem::path& file);
/// Opens a container of a format that detect_game_container() gives.
[[nodiscard]] Result<std::unique_ptr<PackedByteSource>> open_game_container(std::unique_ptr<RandomFile> file,
                                                                            PackedFormat format);

/// Opens a gzip file: all members, one after the other.
[[nodiscard]] Result<std::unique_ptr<PackedByteSource>> open_gzip(std::unique_ptr<RandomFile> file);
/// Opens a bzip2 file: all streams, one after the other.
[[nodiscard]] Result<std::unique_ptr<PackedByteSource>> open_bzip2(std::unique_ptr<RandomFile> file);
/// Opens the largest file of a ZIP archive.
[[nodiscard]] Result<std::unique_ptr<PackedByteSource>> open_zip(std::unique_ptr<RandomFile> file);

/// Writes a gzip file.
[[nodiscard]] Result<void> write_gzip(OutputFile& out, BlockSource& source, const PackOptions& options,
                                      const std::function<void(f64)>& progress, const std::atomic<bool>* cancel);
/// Writes a bzip2 file.
[[nodiscard]] Result<void> write_bzip2(OutputFile& out, BlockSource& source, const PackOptions& options,
                                       const std::function<void(f64)>& progress, const std::atomic<bool>* cancel);
/// Writes a ZIP archive with one file.
[[nodiscard]] Result<void> write_zip(OutputFile& out, BlockSource& source, const PackOptions& options,
                                     const std::function<void(f64)>& progress, const std::atomic<bool>* cancel);

/// Gives the bytes of a source that hold image data: the blocks, without the zeros after the end of a compressed or
/// virtual image of this library.
[[nodiscard]] u64 source_bytes(const BlockSource& source) noexcept;

}  // namespace dc::fs::detail
