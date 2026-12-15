// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The SysEx dumps of synthesizers and samplers from several makers, and the MIDI Sample Dump Standard.
///
/// The layouts come from the MIDI 1.0 specification (the manufacturer IDs and the Sample Dump Standard) and the MIDI
/// implementation charts in the owner's manuals of the instruments:
///
/// - Yamaha (43h) bulk dumps: F0h 43h, 0nh (n is the MIDI channel), the format number, the byte count (two 7-bit
///   bytes, high byte first), the data, a checksum and F7h. The checksum makes the sum of the data bytes and the
///   checksum a multiple of 128. Format 00h is one DX7 voice (155 bytes, the name in bytes 145 to 154), format 09h is
///   32 DX7 voices (4096 bytes; 128 bytes for each voice, the name in bytes 118 to 127), format 03h is one voice of
///   the 4-operator synthesizers (DX21, DX27, DX100, TX81Z, DX11; 93 bytes, the name in bytes 77 to 86) and format 04h
///   is 32 voices of them (4096 bytes; 128 bytes for each voice, the name in bytes 57 to 66).
/// - Roland (41h) data set messages (DT1, command 12h): F0h 41h, the device ID, the model ID (one byte, or more bytes
///   that start with 00h), 12h, the address, the data, a checksum and F7h. The checksum makes the sum of the address,
///   the data and the checksum a multiple of 128. The reader checks the checksum and keeps the address. In the 4-byte
///   address maps (for example of the JUNO-D and the MC-909), a block at an address xx yy 00 00 that starts with 12
///   characters of text is the common block of a patch, a performance or a rhythm set, and the 12 characters are its
///   name.
/// - Korg (42h) messages: F0h 42h, 3nh (n is the MIDI channel), the model ID, the function and the data. Each group
///   of 8 MIDI bytes holds 7 bytes of data, and the first byte of the group holds bit 7 of the other 7. The reader
///   names the model and the function. For the TRITON (50h; also the TRITON Studio and Rack), TRITON Le (63h), KARMA
///   (5Dh), Trinity (3Bh), MS2000 and microKORG (58h) and Z1 (46h), the MIDI implementation of each model gives the
///   bytes between the function and the data, the size of a program (4Ch, 40h) and a combination (4Dh, 49h), and the
///   name at the start of each (16 characters, 12 on the MS2000): a bank dump gives one item for each program or
///   combination. For another model, when the data starts with text (4 to 16 characters), the text is the name, to
///   two spaces.
/// - The MIDI Sample Dump Standard (universal non-real-time, 7Eh): a dump header (subID 01h) with the sample number,
///   the bits of each sample, the sample period in nanoseconds, the length and the loop, then data packets (subID 02h)
///   of 120 bytes with a checksum (the XOR of the bytes from 7Eh to the end of the data). Each sample takes
///   (bits + 6) / 7 bytes, the most significant bits first and the value left-justified, with 0 as the lowest value.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/formats/pcm.hpp>

#include <span>
#include <string>
#include <vector>

namespace dc::formats {

/// Gives the name of a MIDI manufacturer ID (one byte, or 00h and two bytes as 00xxyyh), for example "Yamaha", or an
/// empty string for an ID that is not in the table.
[[nodiscard]] const char* sysex_maker_name(u32 manufacturer) noexcept;

/// One patch (a voice, a program, a preset or a sample) or one message of a SysEx file.
struct SysexItem {
    usize message{0};        ///< The index of the message in the file.
    std::string maker;       ///< The maker, for example "Yamaha".
    std::string model;       ///< The instrument or the kind of dump, for example "DX7" or "Sample Dump Standard".
    std::string kind;        ///< What the item is, for example "voice", "data set" or "sample".
    u32 number{0};           ///< The number of the item in its bank or dump, from 0.
    std::string name;        ///< The name of the patch, without the spaces at the end, or empty.
    bool checksum_ok{true};  ///< The checksum of the message agrees (true when the message has no checksum).
    u32 address{0};          ///< The Roland address of a data set message (each byte holds 7 bits), or 0.
};

/// Reads the patches and messages of a SysEx file: the voices of Yamaha bulk dumps, the data set messages of Roland,
/// the messages of Korg, the presets of E-mu (see read_emu_presets()) and the headers of Sample Dump Standard dumps.
/// A Sample Dump Standard header gives an item of the maker "MIDI". A message of another maker gives one item with
/// the maker name only. It fails as split_sysex() does.
[[nodiscard]] Result<std::vector<SysexItem>> read_sysex_items(std::span<const u8> file);

/// The facts of a sample of a Sample Dump Standard dump.
struct SdsSample {
    u32 number{0};         ///< The sample number.
    u32 bits{0};           ///< The bits of each sample: 8 to 28.
    u32 period_ns{0};      ///< The sample period in nanoseconds.
    u32 frames{0};         ///< The length in samples (words).
    u32 loop_start{0};     ///< The first sample of the loop.
    u32 loop_end{0};       ///< The last sample of the loop.
    u8 loop_type{0x7F};    ///< 00h forward, 01h back and forth, 7Fh no loop.
    usize packets{0};      ///< The data packets that follow the header.
    usize bad_packets{0};  ///< The data packets with a bad checksum.
    PcmAudio audio;        ///< The samples (one channel). A missing packet reads as silence.

    /// Gives the sample rate in Hz, rounded.
    [[nodiscard]] u32 sample_rate() const noexcept {
        return period_ns == 0 ? 0 : static_cast<u32>((1000000000ULL + period_ns / 2) / period_ns);
    }
};

/// Decodes each Sample Dump Standard dump of a SysEx file (a header and its data packets). It fails as split_sysex()
/// does, and with parse for a header with fewer than 8 or more than 28 bits.
[[nodiscard]] Result<std::vector<SdsSample>> read_sds_samples(std::span<const u8> file);

/// Writes audio (the first channel) as a Sample Dump Standard dump: a header and data packets, with the given bits
/// (8 to 28), sample number and channel. A loop is left out.
[[nodiscard]] Result<std::vector<u8>> write_sds_sample(const PcmAudio& audio, u32 bits, u32 number, u8 channel = 0);

}  // namespace dc::formats
