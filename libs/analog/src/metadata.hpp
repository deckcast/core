// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The metadata of a .tbc file: the common form of the .tbc.db (SQLite) and .tbc.json files.

#include <deckcast/analog/capture.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/db/connection.hpp>

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace dc::analog::detail {

/// The facts of one field.
struct FieldRecord {
    bool first{true};      ///< The first field of a frame.
    u32 sound_frames{0};   ///< The sample frames of the analogue sound.
    u32 digital_bytes{0};  ///< The bytes of the digital track.
    FieldCodes codes{};    ///< The codes of lines 16 to 18.
};

/// One dropout of a field. line is from 0.
struct FieldDropout {
    u32 field{0};
    u32 line{0};
    u32 start{0};
    u32 end{0};
};

/// The metadata of a .tbc file.
struct TbcMetadata {
    CaptureInfo info;                    ///< The facts, without lines and frames.
    u32 field_lines{0};                  ///< The lines of a stored field.
    f64 black{0.0};                      ///< The 16-bit value of black.
    f64 white{65535.0};                  ///< The 16-bit value of white.
    SoundFormat sound;                   ///< The format of the .pcm file. A rate of 0 means that the set has no sound.
    std::vector<FieldRecord> fields;     ///< The fields, in the order of the file.
    std::vector<FieldDropout> dropouts;  ///< The dropouts, in the order of the fields.
};

/// Reads a .tbc.db file.
[[nodiscard]] Result<TbcMetadata> read_tbc_database(const std::filesystem::path& file);

/// Reads a .tbc.json file. The file can have hundreds of thousands of fields, so the reader keeps only one field of
/// the JSON tree at a time.
[[nodiscard]] Result<TbcMetadata> read_tbc_json(const std::filesystem::path& file);

/// Opens a metadata database for reading only.
[[nodiscard]] Result<std::unique_ptr<db::Connection>> open_metadata(const std::filesystem::path& file);

}  // namespace dc::analog::detail
