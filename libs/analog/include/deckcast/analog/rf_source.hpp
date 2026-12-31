// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The raw captures of the radio signal of a LaserDisc or a tape. A capture is one channel of samples at a high rate,
/// for example 40 million samples in a second. open_rf_source() reads the packed files of the Domesday Duplicator
/// (.lds), FLAC files (.ldf, .flac) and files with plain samples (.s16, .u16, .s8, .u8).

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <filesystem>
#include <memory>
#include <span>

namespace dc::analog {

/// A raw capture that is open. One thread at a time can use it.
class RfSource {
public:
    /// Closes the file.
    virtual ~RfSource() = default;
    RfSource(const RfSource&) = delete;
    RfSource& operator=(const RfSource&) = delete;

    /// Gives the samples in a second.
    [[nodiscard]] f64 sample_rate() const noexcept { return rate_; }
    /// Gives the number of samples, or 0 when the file does not tell it.
    [[nodiscard]] u64 samples() const noexcept { return samples_; }

    /// Reads the next samples, from -1 to 1.
    /// @param out  Gets the samples. Only the last block of the file is not full.
    /// It gives the number of samples. It fails with io, and with parse for a damaged file.
    [[nodiscard]] virtual Result<usize> read(std::span<f32> out) = 0;

    /// Moves to a sample. It fails with io.
    [[nodiscard]] virtual Result<void> seek(u64 sample) = 0;

protected:
    /// Makes the base of a source.
    RfSource(f64 rate, u64 samples) noexcept : rate_(rate), samples_(samples) {}

private:
    f64 rate_;
    u64 samples_;
};

/// The sample rate of the Domesday Duplicator, and the rate that open_rf_source() uses when the file does not tell it.
inline constexpr f64 kUsualRfRate = 40.0e6;

/// Tells if the name of a file is the name of a raw capture of a disc or a tape. A .flac file can also be music, so it
/// gives false for it. open_rf_source() reads it.
[[nodiscard]] bool is_rf_file(const std::filesystem::path& file);

/// Opens a raw capture.
/// @param file         The file. Its extension gives the form of the samples.
/// @param sample_rate  The samples in a second, or 0 to use the rate of the file. FLAC has no rates in the MHz range,
/// so
///                     a capture of 40 MHz has the rate 40000 in its header. A rate below 1 MHz is thus in kHz.
/// It fails with not_found, with unsupported for an unknown extension or more than one channel, and with parse.
[[nodiscard]] Result<std::unique_ptr<RfSource>> open_rf_source(const std::filesystem::path& file,
                                                               f64 sample_rate = 0.0);

}  // namespace dc::analog
