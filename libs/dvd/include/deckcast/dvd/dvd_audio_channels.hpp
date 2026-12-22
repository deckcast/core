// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The channel groups of DVD-Audio surround (Dub milestone 8, step 7): the 21 channel assignments, the rules for the
/// format of each group, and the tables for the mix to stereo. The facts come from the DVD-Audio book of core
/// (docs/books/dvd-audio.md, sections 3.4 and 3.7), which comes from written descriptions only.

#include <deckcast/base/types.hpp>

#include <array>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace dc::dvd {

/// A speaker of a DVD-Audio channel assignment.
enum class Speaker : u8 {
    left,            ///< L: front left.
    right,           ///< R: front right.
    centre,          ///< C: centre.
    lfe,             ///< LFE: low-frequency effects.
    surround,        ///< S: one surround channel.
    left_surround,   ///< Ls: left surround.
    right_surround,  ///< Rs: right surround.
};

/// One channel assignment: its code and the speakers of each group, in the order of the book.
struct ChannelAssignment {
    u8 code{0};                   ///< The code, 0 to 20 (byte 10 of the private header, bits 4–0).
    std::vector<Speaker> group1;  ///< The speakers of group 1.
    std::vector<Speaker> group2;  ///< The speakers of group 2 (empty for codes 0 and 1).
};

/// Gives the 21 channel assignments, by code.
[[nodiscard]] const std::vector<ChannelAssignment>& channel_assignments();

/// Gives the assignment of a code, or no value for a code above 20.
[[nodiscard]] std::optional<ChannelAssignment> channel_assignment(u8 code);

/// Finds the code of the speakers of two groups (in the order of the book), or no value when no code has them.
[[nodiscard]] std::optional<u8> find_channel_assignment(std::span<const Speaker> group1,
                                                        std::span<const Speaker> group2);

/// Gives the short name of a speaker: "L", "R", "C", "LFE", "S", "Ls" or "Rs".
[[nodiscard]] const char* speaker_name(Speaker speaker) noexcept;

/// The format of the two groups of a surround stream.
struct ChannelGroupFormat {
    u32 rate1{48'000};  ///< The sample rate of group 1.
    u32 bits1{24};      ///< The sample size of group 1: 16, 20 or 24.
    u32 rate2{48'000};  ///< The sample rate of group 2 (unused without group 2).
    u32 bits2{24};      ///< The sample size of group 2 (unused without group 2).
};

/// Tells if the group formats follow the rules of the book for an assignment: group 2 has the rate of group 1 (or
/// half of 88.2 or 96 kHz), no group 2 at 176.4 or 192 kHz, and the bits of group 2 are the bits of group 1 or fewer.
/// It also checks the 9.6 Mbit/s limit of LPCM.
[[nodiscard]] bool is_valid_channel_groups(const ChannelAssignment& assignment,
                                           const ChannelGroupFormat& format) noexcept;

/// Gives the bits per second of LPCM with the assignment and the group formats.
[[nodiscard]] u64 lpcm_bit_rate(const ChannelAssignment& assignment, const ChannelGroupFormat& format) noexcept;

/// The largest LPCM rate of a DVD-Audio stream, in bits per second.
inline constexpr u64 kMaxLpcmBitRate = 9'600'000;

/// The level of one channel in each output of a mix to stereo. An empty value is off.
struct MixLevel {
    std::optional<f64> left_db;   ///< The level in the left output, in dB (0 or less).
    std::optional<f64> right_db;  ///< The level in the right output, in dB (0 or less).
    bool left_invert{false};      ///< Inverts the phase of the channel in the left output.
    bool right_invert{false};     ///< Inverts the phase of the channel in the right output.
};

/// A mix to stereo: the levels of L, R, C, Ls, Rs and LFE, in this order. S uses the levels of Ls.
using MixTable = std::array<MixLevel, 6>;

/// Gives the mix table of the example of the book: L and R at −6 dB, C at −9 dB, Ls and Rs at −12 dB, LFE at −15 dB.
[[nodiscard]] MixTable default_mix_table();

/// Makes the 18 bytes of a mix table (section 3.7 of the book): the phase bits, then a pair of coefficient bytes for
/// each channel (n gives −0.2 × n dB, FFh is off), then 4 reserved bytes. A level is rounded to 0.2 dB and limited to
/// −50.8 dB. The order of the phase bits is not sure in the book; the writer uses bit 15 − (2 × channel + output).
[[nodiscard]] std::array<u8, 18> encode_mix_table(const MixTable& table);

}  // namespace dc::dvd
