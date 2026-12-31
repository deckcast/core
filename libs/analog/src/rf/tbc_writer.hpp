// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Writes a decoded set: .tbc, .tbc.db, .pcm and .efm. open_capture() reads it, and also the tools of ld-decode can.

#include <deckcast/base/output_files.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/db/connection.hpp>

#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "field_renderer.hpp"

namespace dc::analog::detail {

/// What a set has.
struct TbcWriterOptions {
    VideoSystem system{VideoSystem::ntsc};
    std::string decoder;      ///< The name of the program.
    std::string tape_format;  ///< The tape format, for example "VHS". Empty for a LaserDisc.
    bool sound{true};         ///< Write the analogue sound.
    bool digital{false};      ///< Write the digital track.
    bool overwrite{false};    ///< Replace files that exist.
};

/// Writes the fields of a set in order.
class TbcWriter {
public:
    /// Makes the files.
    /// @param base     The path without an extension.
    /// @param options  What the set has.
    /// @param outputs  Gets the files. The caller commits them after finish().
    [[nodiscard]] static Result<std::unique_ptr<TbcWriter>> create(const std::filesystem::path& base,
                                                                   const TbcWriterOptions& options,
                                                                   OutputFiles& outputs);

    /// Adds a field.
    /// @param field    The field.
    /// @param sound    The samples of the sound, left and right.
    /// @param digital  The T-values of the digital track.
    [[nodiscard]] Result<void> write(const RenderedField& field, std::span<const s16> sound,
                                     std::span<const u8> digital);

    /// Completes the metadata and closes the files.
    [[nodiscard]] Result<void> finish();

private:
    /// Keeps the settings.
    explicit TbcWriter(TbcWriterOptions options) : options_(std::move(options)) {}

    /// Makes the tables and the row of the capture.
    [[nodiscard]] Result<void> start_metadata(const std::filesystem::path& file);

    TbcWriterOptions options_;
    std::ofstream video_;
    std::ofstream colour_;
    std::ofstream sound_;
    std::ofstream digital_;
    std::unique_ptr<db::Connection> db_;
    std::unique_ptr<db::Statement> add_field_;
    std::unique_ptr<db::Statement> add_codes_;
    std::unique_ptr<db::Statement> add_dropout_;
    std::optional<db::Transaction> transaction_;
    std::vector<u8> bytes_;
    s64 fields_{0};
};

}  // namespace dc::analog::detail
