// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The sound disks of the E-mu SP-12 drum machine (roadmap of Dub, milestone 5, step 9). The SP-12 writes its sample
/// memory to a Commodore 1541 floppy, which is kept as a D64 image. No public description of this format exists: the
/// layout comes from a black-box study of SP-12 disk images that the requester supplied, and the requester checked the
/// decoded sounds by ear. No program source was read.
///
/// The layout:
/// - The SP-12 does not use the 1541 file system. The data starts on track 1 and skips track 18. On each track the
///   order of the sectors is: sector 0, then each 12th sector (tracks 1 to 17) or each 11th sector (track 19 and
///   after); when that sector is already used, the next free sector. The sectors in this order make one byte stream.
/// - The first 1280 bytes of the stream are the RAM of the SP-12. At byte 0x161 there are 8 pairs of 16-bit
///   little-endian values: the start and the length of each user sound, in samples. At byte 0x189 there is the end of
///   the used memory of bank 0 and at byte 0x18B the end of the used memory of bank 1, in samples. From byte 0x27F
///   there is one record of 10 bytes for each sound. Bit 0 of its second byte gives the bank (1: bank 1, 0: bank 0),
///   and its last 2 bytes are FDh FFh.
/// - In each bank the sounds follow each other: the start plus the length of a sound is the start of another sound.
///   The memory after the last sound and before the end of the used memory can hold an old sound.
/// - The sample data starts at stream byte 1280. Each 3 bytes hold 2 samples of 12 bits: byte 0 and byte 1 are the high
///   8 bits of the two samples, the low 4 bits of byte 2 are the low bits of the first sample, and the high 4 bits of
///   byte 2 are the low bits of the second sample. The value 800h is the centre (offset binary).
/// - Bank 1 starts at sample 6 of the data. Bank 0 starts 6 samples after (end of bank 1 / 256 + 2) * 256.
/// - The sample rate is 26040 Hz (the SP-12 specification).
///
/// The reader gives the sounds as they are stored. It does not add a fade where a sound stops abruptly.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/formats/sample_bank.hpp>

#include <span>
#include <vector>

namespace dc::formats {

/// The bytes of a D64 image of 35 tracks (683 sectors). A longer image (with error bytes) is also read.
inline constexpr usize kSp12DiskBytes = 174848;
/// The sample rate of the SP-12 in Hz.
inline constexpr u32 kSp12SampleRate = 26040;

/// The place of one sound in the sample memory.
struct Sp12Sound {
    u8 bank{0};     ///< 0 or 1.
    u32 start{0};   ///< The first sample in the bank.
    u32 length{0};  ///< The samples.
    u64 offset{0};  ///< The first sample in the decoded sample data of the whole disk.
};

/// An SP-12 disk as a SampleBank. Each sound with samples is one sample of the bank, with the name "Sound N".
class Sp12Disk final : public SampleBank {
public:
    /// Gives "E-mu SP-12 disk".
    [[nodiscard]] std::string format_name() const override;
    /// Gives the sounds that have samples.
    [[nodiscard]] std::span<const BankSample> samples() const noexcept override { return samples_; }
    /// Decodes a sound to mono PCM at 26040 Hz.
    [[nodiscard]] Result<PcmAudio> decode(usize index) const override;

    /// Gives the place of each sound of samples().
    [[nodiscard]] std::span<const Sp12Sound> sounds() const noexcept { return sounds_; }
    /// Gives the 12-bit values of a sound as they are stored (0 to 4095, 2048 is the centre).
    [[nodiscard]] Result<std::vector<u16>> raw(usize index) const;

private:
    /// Lets open_sp12_disk fill the disk.
    friend Result<Sp12Disk> open_sp12_disk(std::span<const u8> image);

    std::vector<u8> stream_;           ///< The sectors in the order of the SP-12.
    std::vector<Sp12Sound> sounds_;    ///< The place of each sound.
    std::vector<BankSample> samples_;  ///< The facts of each sound.
};

/// Puts the sectors of a D64 image in the order of the SP-12 (see the file comment). It fails with parse when the image
/// is shorter than kSp12DiskBytes.
[[nodiscard]] Result<std::vector<u8>> sp12_stream(std::span<const u8> image);

/// Opens the sounds of an SP-12 D64 image. It fails with parse when the image is too short, a record does not end in
/// FDh FFh, or a sound goes past the end of the used memory of its bank or past the end of the disk (then the image is
/// not an SP-12 disk).
[[nodiscard]] Result<Sp12Disk> open_sp12_disk(std::span<const u8> image);

/// Tells if a D64 image is an SP-12 disk: open_sp12_disk accepts it and it has one sound or more.
[[nodiscard]] bool has_sp12_disk(std::span<const u8> image);

}  // namespace dc::formats
