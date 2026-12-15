// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The banks of the E-mu E4 samplers (EOS), as the E4 volumes keep them (type "E4B0", see fs::EmuE4Volume), and the
/// banks and samples of E-mu Emulator X (type "E5B0": .exb banks and .ebl sample files). No public description of
/// these formats exists: the layout comes from a black-box study of library banks that the requester owns. No
/// program source was read.
///
/// A bank is an IFF file: "FORM", the size (32-bit big-endian), "E4B0", then a "TOC1" chunk and the item chunks. The
/// TOC has one entry of 32 bytes for each item: the chunk type, the chunk size and the offset of the chunk in the file
/// (32-bit big-endian), the item number (16-bit big-endian) and the name (16 bytes). The chunk types are "E4P1" (a
/// preset), "E3S1" (a sample) and "E4Ma" (the multimap).
///
/// An "E3S1" chunk starts with the item number and the name, then 32-bit little-endian fields: the byte offsets of the
/// first and the last sample of the left and the right channel, of the loop start and the loop end of each channel,
/// the sample rate, and 16-bit flags (bit 0: the loop is on). The offsets count from the start of the chunk data. The
/// samples are 16-bit little-endian: all of the left channel, then all of the right channel. A mono sample has no right
/// channel (its offsets are 0).
///
/// An Emulator X file has the same FORM, with "E5B0" and a "TOC2" chunk of 78-byte entries: the type, the chunk size
/// minus 2, the offset, the number and a name of 32 UTF-16LE characters. The chunks have no pad byte. A bank (.exb)
/// has "E5P1" presets, "E5SL" sample links and an "EMSl" chunk that the TOC does not list. A sample link has the
/// number of a sample; the sample is the file "<bank>SL<number, 3 digits>.ebl" in the "SamplePool" folder next to the
/// bank. A sample file (.ebl) has one "E5S1" chunk: the number, 4 bytes, the name (32 UTF-16LE characters), 4 bytes,
/// then the same eight offset fields and the rate as "E3S1", a 32-bit field whose bit 16 is the loop, and a byte at
/// chunk data offset 116 that is 1 for mono and 3 for stereo. A mono sample has other values in its right channel
/// fields.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/formats/pcm.hpp>

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::formats {

/// The kinds of the items of a bank.
enum class EmuItemKind {
    preset,       ///< "E4P1" or "E5P1".
    sample,       ///< "E3S1" or "E5S1": a sample with its data.
    sample_link,  ///< "E5SL": the number of a sample in the sample pool of an Emulator X bank.
    other,        ///< Another chunk, for example the multimap.
};

/// Gives the kind of an item from its chunk type.
[[nodiscard]] EmuItemKind emu_item_kind(std::string_view type) noexcept;

/// One item of the TOC of a bank.
struct EmuBankItem {
    std::string type;  ///< The chunk type: "E4P1", "E3S1", "E4Ma", "E5P1", "E5SL", "E5S1" or another one.
    u32 number{0};     ///< The item number (the preset or sample number in the bank).
    std::string name;  ///< The name, without the padding.
    u64 offset{0};     ///< The offset of the chunk (its type) in the file.
    u32 size{0};       ///< The bytes of the chunk data.
};

/// The TOC of a bank.
struct EmuBank {
    u64 form_size{0};                ///< The bytes of the file that the FORM header gives (size + 8).
    bool emulator_x{false};          ///< True for an Emulator X file ("E5B0"), false for an E4 bank ("E4B0").
    std::vector<EmuBankItem> items;  ///< The items, in the order of the TOC.
};

/// The facts of a sample.
struct EmuSampleInfo {
    u32 sample_rate{0};  ///< The sample rate in Hz.
    u16 channels{1};     ///< 1 or 2.
    u64 frames{0};       ///< The frames.
    bool loop{false};    ///< The loop is on.
    u64 loop_start{0};   ///< The first frame of the loop.
    u64 loop_end{0};     ///< The last frame of the loop.
};

/// Reads the TOC of an E4 or Emulator X file. The bytes can be only the start of the file: the TOC must be in them.
/// It fails with parse when the file is not an E4 or Emulator X file or its TOC is damaged.
[[nodiscard]] Result<EmuBank> read_emu_bank(std::span<const u8> bytes);

/// Gives the facts of a sample item ("E3S1" or "E5S1"). The chunk must be in bytes.
[[nodiscard]] Result<EmuSampleInfo> emu_sample_info(std::span<const u8> bytes, const EmuBankItem& item);

/// Decodes the samples of a sample item ("E3S1" or "E5S1") to PCM. The chunk must be in bytes.
[[nodiscard]] Result<PcmAudio> decode_emu_sample(std::span<const u8> bytes, const EmuBankItem& item);

}  // namespace dc::formats
