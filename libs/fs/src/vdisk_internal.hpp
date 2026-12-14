// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The parts of the virtual disk readers and writers that are in more than one source file.

#include "byte_source.hpp"
#include "image_io.hpp"

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/virtual_disk.hpp>

#include <array>
#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace dc::fs::detail {

/// The most parents that a chain of differencing disks can have.
inline constexpr int kMaxParents = 16;

/// Where the bytes of a run of the disk are.
enum class RunKind : u8 {
    data,     ///< In a file of the disk, at a byte offset.
    zero,     ///< Zeros.
    parent,   ///< In the parent disk (zeros without a parent).
    special,  ///< The reader of the format gives them (for example a compressed cluster).
};

/// A run of bytes of the disk that are all in one place.
struct DiskRun {
    RunKind kind{RunKind::zero};  ///< Where the bytes are.
    u64 length{0};                ///< The bytes of the run, at least 1.
    usize file{0};                ///< The file, for data.
    u64 offset{0};                ///< The byte offset in the file, for data.
};

/// A virtual disk: the files of the disk, an optional parent, and the map of the format.
class DiskSource : public ByteSource {
public:
    /// Makes a disk with its facts and files.
    DiskSource(VirtualDiskInfo info, std::vector<std::unique_ptr<RandomFile>> files)
        : ByteSource(info.size, info.sector_bytes), info_(std::move(info)), files_(std::move(files)) {}

    /// Gives the facts of the disk.
    [[nodiscard]] const VirtualDiskInfo& info() const noexcept { return info_; }
    /// Keeps the parent disk, for the runs of RunKind::parent, and puts its path in the facts.
    void set_parent(std::unique_ptr<DiskSource> parent) {
        info_.parent = parent->path();
        parent_ = std::move(parent);
    }
    /// Gives the path of the first file of the disk.
    [[nodiscard]] const std::filesystem::path& path() const noexcept { return files_.front()->path(); }

protected:
    /// Reads each run of the range from where the map of the format says.
    Result<void> read_at(u64 offset, std::span<u8> out) override;

    /// Gives the run that starts at a byte offset of the disk. The run ends at the end of the disk or before.
    virtual Result<DiskRun> locate(u64 offset) = 0;
    /// Reads the bytes of a special run. The default fails.
    virtual Result<void> read_special(u64 offset, std::span<u8> out);
    /// Reads bytes of a file of the disk.
    Result<void> read_file(usize file, u64 offset, std::span<u8> out);
    /// Gives a file of the disk.
    [[nodiscard]] RandomFile& file(usize index) noexcept { return *files_[index]; }

    VirtualDiskInfo info_;  ///< The facts of the disk.

private:
    std::vector<std::unique_ptr<RandomFile>> files_;
    std::unique_ptr<DiskSource> parent_;
};

/// Opens a virtual disk of any format. depth counts the parents above the first disk.
[[nodiscard]] Result<std::unique_ptr<DiskSource>> open_disk(const std::filesystem::path& file, int depth);

/// Opens a parent disk from candidate paths, in order: the first one that exists. It fails with not_found when none
/// exists.
[[nodiscard]] Result<std::unique_ptr<DiskSource>> open_parent(const std::vector<std::filesystem::path>& candidates,
                                                              const std::filesystem::path& child, int depth);

/// Gives a path from a path that another system wrote: "\" becomes the separator, and "\\?\" goes away. A relative
/// path is taken from the folder of the child.
[[nodiscard]] std::filesystem::path foreign_path(std::string text, const std::filesystem::path& child);

/// Gives UTF-8 text from UTF-16 bytes (little-endian, or big-endian with big set), up to the first zero.
[[nodiscard]] std::string utf16_to_utf8(std::span<const u8> bytes, bool big);
/// Gives UTF-16 little-endian bytes of UTF-8 text.
[[nodiscard]] std::vector<u8> utf8_to_utf16le(const std::string& text);

/// Gives 16 random bytes, with the bits of a version 4 UUID.
[[nodiscard]] std::array<u8, 16> random_uuid();

/// Opens a VHD file.
[[nodiscard]] Result<std::unique_ptr<DiskSource>> open_vhd(std::unique_ptr<RandomFile> file, int depth);
/// Opens a VHDX file.
[[nodiscard]] Result<std::unique_ptr<DiskSource>> open_vhdx(std::unique_ptr<RandomFile> file, int depth);
/// Opens a VMDK descriptor or sparse extent.
[[nodiscard]] Result<std::unique_ptr<DiskSource>> open_vmdk(std::unique_ptr<RandomFile> file, int depth);
/// Opens a VDI file.
[[nodiscard]] Result<std::unique_ptr<DiskSource>> open_vdi(std::unique_ptr<RandomFile> file, int depth);
/// Opens a QCOW or QCOW2 file.
[[nodiscard]] Result<std::unique_ptr<DiskSource>> open_qcow(std::unique_ptr<RandomFile> file, int depth);

/// The arguments of a writer.
struct DiskWrite {
    std::filesystem::path file;                ///< The output file.
    BlockSource& source;                       ///< The sectors.
    u64 size{0};                               ///< The bytes of the disk: the source, rounded up to 512.
    const VirtualDiskOptions& options;         ///< The options.
    const std::function<void(f64)>& progress;  ///< The progress, 0 to 1.
    const std::atomic<bool>* cancel{nullptr};  ///< The cancel flag.
};

/// Reads a block of the source at a byte offset into out, with zeros after the end of the source. Gives true when the
/// block has a byte that is not zero.
[[nodiscard]] Result<bool> read_source_block(const DiskWrite& w, u64 offset, std::span<u8> out);

/// Writes a VHD file.
[[nodiscard]] Result<void> write_vhd(const DiskWrite& w);
/// Writes a VHDX file.
[[nodiscard]] Result<void> write_vhdx(const DiskWrite& w);
/// Writes a VMDK file (and its flat extent).
[[nodiscard]] Result<void> write_vmdk(const DiskWrite& w);
/// Writes a VDI file.
[[nodiscard]] Result<void> write_vdi(const DiskWrite& w);
/// Writes a QCOW2 file.
[[nodiscard]] Result<void> write_qcow2(const DiskWrite& w);

}  // namespace dc::fs::detail
