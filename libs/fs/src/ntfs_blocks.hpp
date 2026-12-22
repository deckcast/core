// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The parts of the NTFS on-disk format that the writer (ntfs.cpp), the reader (ntfs_reader.cpp) and the resize
/// (ntfs_resize.cpp) share: the update sequence array of a record or an index block, and the run list of a
/// non-resident attribute.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/ntfs_reader.hpp>

#include <optional>
#include <span>
#include <vector>

namespace dc::fs::detail {

/// The bytes of one stride of the update sequence array: the last two bytes of each stride go to the array.
constexpr usize kNtfsStride = 512;

/// One run of clusters to write in a run list. A run without an LCN is sparse.
struct NtfsRunSpec {
    std::optional<u64> lcn;  ///< The first cluster, or none for a sparse run.
    u64 length{0};           ///< The clusters.
};

/// Puts the update sequence array in a record or an INDX block: the last two bytes of each 512-byte stride go to
/// the array, and the update sequence number takes their place.
void protect_ntfs_block(std::span<u8> block, usize usa_offset, u16 usn) noexcept;

/// Checks the signature of a record or an index block and puts back the bytes of its update sequence array at the
/// end of each 512-byte stride.
[[nodiscard]] Result<void> apply_ntfs_fixups(std::span<u8> block, const char* magic);

/// Tells if the first page of $LogFile (at least 512 bytes) says that the volume was closed: all FFh (a log that the
/// system starts again at the next mount), or a restart page ("RSTR") whose restart area has no client in use or the
/// clean flag. The update sequence array of a restart page is applied in place.
[[nodiscard]] bool ntfs_log_page_clean(std::span<u8> page);

/// Makes a run list: for each run, a header byte with the bytes of the length (low nibble) and of the signed LCN
/// change (high nibble), then the values. It ends with a 0 byte.
[[nodiscard]] std::vector<u8> encode_ntfs_runs(std::span<const NtfsRunSpec> runs);

/// Gives the run specs of runs, for a run list.
[[nodiscard]] std::vector<NtfsRunSpec> specs_of(const std::vector<NtfsRun>& runs);

/// Gives the clusters of runs, with those of the sparse runs.
[[nodiscard]] u64 clusters_of(const std::vector<NtfsRun>& runs) noexcept;

/// Adds runs after other runs, and joins the first new run with the last old run when they follow each other.
void append_runs(std::vector<NtfsRun>& runs, const std::vector<NtfsRun>& more);

/// Reads a run list of a non-resident attribute that starts at start_vcn, on a volume of clusters. It fails with
/// parse for a header, a length or a run outside the volume that is not valid. valid_start then gets the runs before
/// the damage.
[[nodiscard]] Result<std::vector<NtfsRun>> decode_ntfs_runs(std::span<const u8> bytes, u64 start_vcn, u64 clusters,
                                                            u32 cluster_bytes,
                                                            std::vector<NtfsRun>* valid_start = nullptr);

}  // namespace dc::fs::detail
