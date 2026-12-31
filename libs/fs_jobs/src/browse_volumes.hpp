// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Internal: the volumes that the image browser makes from archives and from the sampler files of a disk.

#include <deckcast/base/types.hpp>
#include <deckcast/formats/sample_bank.hpp>
#include <deckcast/fs/archive.hpp>
#include <deckcast/fs/disc_image.hpp>
#include <deckcast/fs/volume.hpp>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace dc::fs_jobs::detail {

/// The bytes of one read of a file during an extract.
inline constexpr usize kExtractChunk = usize{1} << 20;

/// The largest Ensoniq file that the browser opens as an instrument (an ASR SCSI disk can hold large files).
inline constexpr u64 kMaxInstrumentBytes = 64ULL << 20U;

/// Reads the next part of a split Ensoniq file: the name, the type and the multi-file index of the part. It gives
/// nothing when no part is found.
using EnsoniqPartReader = std::function<std::optional<std::vector<u8>>(const std::string& name, u8 type, u8 part)>;

/// Moves an open volume of any file system to the heap, as the one volume of a browser.
template <class V>
std::unique_ptr<fs::Volume> own(V&& volume) {
    return std::make_unique<std::remove_cvref_t<V>>(std::forward<V>(volume));
}

/// Splits a path such as "/PHOTOS/2026" into its parts. Empty parts and "." are left out.
[[nodiscard]] std::vector<std::string> split_path(std::string_view path);

/// Makes a volume of the files and folders of an archive. A Macintosh file with a resource fork also gets a hidden
/// AppleDouble twin ("._name").
[[nodiscard]] std::unique_ptr<fs::Volume> make_archive_volume(std::unique_ptr<fs::Archive> archive);

/// Wraps a volume of a CD-ROM XA disc. A file with Form 2 or interleaved sectors reads as a RIFF file of raw sectors
/// from the image, and a CD-DA file as a WAV file. The other entries are the entries of the volume. The image must live
/// longer than the volume.
[[nodiscard]] std::unique_ptr<fs::Volume> make_raw_file_volume(std::unique_ptr<fs::Volume> volume,
                                                               fs::DiscImage& image);

/// Opens an instrument file of an Ensoniq volume as a sample bank, or gives nullptr for any other file. It reads the
/// next parts of a split instrument with next_part.
[[nodiscard]] std::unique_ptr<formats::SampleBank> open_ensoniq_bank(fs::Volume& volume, const fs::Entry& file,
                                                                     const EnsoniqPartReader& next_part);

/// Opens a sample file of an Akai volume as a bank of one sample, or gives nullptr for any other file.
[[nodiscard]] std::unique_ptr<formats::SampleBank> open_akai_bank(fs::Volume& volume, const fs::Entry& file);

/// Opens a voice file (.VC) of a Fairlight CMI volume as a bank of one sample, or gives nullptr for any other file.
[[nodiscard]] std::unique_ptr<formats::SampleBank> open_cmi_bank(fs::Volume& volume, const fs::Entry& file);

}  // namespace dc::fs_jobs::detail
