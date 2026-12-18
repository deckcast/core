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
#include <deckcast/formats/sample_bank.hpp>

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

/// The facts of a sample (the same facts as for each sample bank).
using EmuSampleInfo = SampleInfo;

/// Reads the TOC of an E4 or Emulator X file. The bytes can be only the start of the file: the TOC must be in them.
/// It fails with parse when the file is not an E4 or Emulator X file or its TOC is damaged.
[[nodiscard]] Result<EmuBank> read_emu_bank(std::span<const u8> bytes);

/// Gives the facts of a sample item ("E3S1" or "E5S1"). The chunk must be in bytes.
[[nodiscard]] Result<EmuSampleInfo> emu_sample_info(std::span<const u8> bytes, const EmuBankItem& item);

/// Decodes the samples of a sample item ("E3S1" or "E5S1") to PCM. The chunk must be in bytes.
[[nodiscard]] Result<PcmAudio> decode_emu_sample(std::span<const u8> bytes, const EmuBankItem& item);

/// An E4 bank or an Emulator X sample file as a SampleBank: its sample items ("E3S1" or "E5S1"). The presets and the
/// sample links of an Emulator X bank are not samples of the file, so they are not listed.
class EmuSampleBank final : public SampleBank {
public:
    /// Gives "E-mu E4 bank" or "E-mu Emulator X file".
    [[nodiscard]] std::string format_name() const override;
    /// Gives the sample items that have good facts.
    [[nodiscard]] std::span<const BankSample> samples() const noexcept override { return samples_; }
    /// Decodes a sample item.
    [[nodiscard]] Result<PcmAudio> decode(usize index) const override;

    /// Gives the TOC of the file.
    [[nodiscard]] const EmuBank& bank() const noexcept { return bank_; }

private:
    /// Lets open_emu_sample_bank fill the bank.
    friend Result<EmuSampleBank> open_emu_sample_bank(std::vector<u8> bytes);

    std::vector<u8> bytes_;            ///< The whole file.
    EmuBank bank_;                     ///< The TOC.
    std::vector<usize> items_;         ///< The index in bank_.items of each sample.
    std::vector<BankSample> samples_;  ///< The samples.
};

/// Opens a whole E4 bank or Emulator X file as a SampleBank. A sample item whose facts are damaged is left out.
/// It fails like read_emu_bank.
[[nodiscard]] Result<EmuSampleBank> open_emu_sample_bank(std::vector<u8> bytes);

}  // namespace dc::formats
