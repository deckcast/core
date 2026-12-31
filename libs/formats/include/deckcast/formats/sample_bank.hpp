// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// One interface for the sample banks of samplers and drum machines: E-mu E4 and Emulator X banks, the disks of the
/// E-mu SP-12, and the next sampler formats. A program lists the samples of any bank, shows their facts and decodes
/// one sample to PCM through the same calls, for example for a preview or a WAV export.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/formats/pcm.hpp>

#include <span>
#include <string>

namespace dc::formats {

/// The facts of a sample.
struct SampleInfo {
    u32 sample_rate{0};  ///< The sample rate in Hz.
    u16 channels{1};     ///< 1 or 2.
    u64 frames{0};       ///< The frames.
    bool loop{false};    ///< The loop is on.
    u64 loop_start{0};   ///< The first frame of the loop.
    u64 loop_end{0};     ///< The last frame of the loop.
    u8 root_key{60};     ///< The MIDI key that plays the sample at its own pitch and rate (60 is middle C).
};

/// One sample of a bank.
struct BankSample {
    u32 number{0};     ///< The number of the sample in the bank, as the instrument shows it.
    std::string name;  ///< The name, or a name that the reader makes (for example "Sound 3").
    SampleInfo info;   ///< The facts of the sample.
};

/// A bank of samples. Each reader of a sampler format gives its bank through this interface.
class SampleBank {
public:
    /// Releases the bank.
    virtual ~SampleBank() = default;

    /// Gives the name of the format, for example "E-mu SP-12 disk".
    [[nodiscard]] virtual std::string format_name() const = 0;

    /// Gives the samples, in the order of the bank.
    [[nodiscard]] virtual std::span<const BankSample> samples() const noexcept = 0;

    /// Decodes sample index (an index into samples()) to PCM. The values are as stored: no fade and no other change.
    /// An index out of range gives ErrorCode::invalid_argument.
    [[nodiscard]] virtual Result<PcmAudio> decode(usize index) const = 0;

protected:
    /// Makes the bank.
    SampleBank() = default;
    /// Copies the bank.
    SampleBank(const SampleBank&) = default;
    /// Moves the bank.
    SampleBank(SampleBank&&) noexcept = default;
    /// Copies the bank.
    SampleBank& operator=(const SampleBank&) = default;
    /// Moves the bank.
    SampleBank& operator=(SampleBank&&) noexcept = default;
};

}  // namespace dc::formats
