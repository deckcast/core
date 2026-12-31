// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A reader and a writer of the sample files of the Akai S900, S950, S1000, S1100, S2000, S2800, S3000 and S3200
/// samplers (roadmap of Dub, milestone 5, step 9). The layout comes from a black-box study of the public Akai factory
/// library disks on the Internet Archive. No program source was read. The files come from an Akai floppy (fs/akai.hpp).
///
/// An S900 sample file has a header of 60 bytes, then the data in 12-bit values:
/// - Bytes 0 to 9: the name in ASCII.
/// - Bytes 10h to 13h: the number of samples n. Bytes 14h and 15h: the sample rate in Hz. Bytes 16h and 17h: the
///   pitch in 1/16 semitone (960 is C3, MIDI key 60).
/// - Byte 1Ah: the play mode: "O" one shot, "L" loop, "A" alternating loop.
/// - Bytes 1Ch to 1Fh: the end point. Bytes 24h to 27h: the loop length. The loop starts at end − length.
/// - The data has 3n/2 bytes. With h = n/2: sample i (i < h) is byte 2i+1 then the high half of byte 2i; sample h+i
///   is byte 2h+i then the low half of byte 2i. Each value is a 12-bit two's complement value.
///
/// An S1000 sample file has a header of 150 bytes, then the data in 16-bit values (least significant byte first):
/// - Byte 0: 3. Byte 2: the root key (MIDI key). Bytes 3 to 14: the name in the Akai code.
/// - Byte 16: the number of loops. Bytes 26 to 29: the number of samples. Bytes 30 to 33 and 34 to 37: the play start
///   and the play end.
/// - Bytes 38 to 49: the first loop: its end point (bytes 38 to 41) and its length (bytes 44 to 47).
/// - Bytes 138 and 139: the sample rate in Hz.
///
/// An S3000 sample file (type F3h on an S3000 disk) has the S1000 header, then 42 more header bytes: the data starts
/// at byte 192.
///
/// All the values are least significant byte first.
///
/// The writer fills the other header bytes with the values that the samples of the factory disks share.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/formats/sample_bank.hpp>

#include <span>
#include <string>
#include <vector>

namespace dc::formats {

/// The header bytes of an S900 and of an S1000 sample file.
inline constexpr usize kS900SampleHeader = 60;
inline constexpr usize kS1000SampleHeader = 150;
/// The header bytes of an S3000 sample file.
inline constexpr usize kS3000SampleHeader = 192;

/// The sampler family of an Akai sample file.
enum class AkaiSampleFamily {
    s900,   ///< S900 and S950: 12-bit data.
    s1000,  ///< S1000 and S1100: 16-bit data after a header of 150 bytes.
    s3000,  ///< S2000, S2800, S3000 and S3200: 16-bit data after a header of 192 bytes.
};

/// One Akai sample file, as a bank of one sample.
class AkaiSample final : public SampleBank {
public:
    /// Gives "Akai S900 sample", "Akai S1000 sample" or "Akai S3000 sample".
    [[nodiscard]] std::string format_name() const override;
    /// Gives the one sample.
    [[nodiscard]] std::span<const BankSample> samples() const noexcept override { return {&sample_, 1}; }
    /// Decodes all the stored samples to mono PCM.
    [[nodiscard]] Result<PcmAudio> decode(usize index) const override;

    /// Gives the family.
    [[nodiscard]] AkaiSampleFamily family() const noexcept { return family_; }
    /// Gives the root key (MIDI key, 60 is C3).
    [[nodiscard]] u8 root_key() const noexcept { return sample_.info.root_key; }

private:
    /// Lets open_akai_sample fill the sample.
    friend Result<AkaiSample> open_akai_sample(std::vector<u8> data, AkaiSampleFamily family);

    std::vector<u8> data_;                             ///< The bytes of the file.
    AkaiSampleFamily family_{AkaiSampleFamily::s900};  ///< The family.
    BankSample sample_;                                ///< The bank facts.
};

/// Opens an Akai sample file of a family. It fails with parse for a file that is too short for its header or its
/// sample count, or an S1000 or S3000 file that does not start with 3.
[[nodiscard]] Result<AkaiSample> open_akai_sample(std::vector<u8> data, AkaiSampleFamily family);

/// Makes an Akai sample file of mono audio. sample gives the name, the root key and the loop; the rate and the length
/// come from the audio. The name gets capitals and only the characters that the sampler has (see akai_text.hpp), at
/// most 10 for S900 and 12 for the others. S900 data has 12 bits and an even count of samples, so one sample of
/// silence can follow the last one. When the loop of an S1000 or S3000 sample ends on the last frame, the first frame
/// of the loop follows it, because the loops of these samplers end before the last sample. It fails with
/// invalid_argument for audio that is not mono or has no frames, a rate above 65535 Hz, or a loop outside the audio.
[[nodiscard]] Result<std::vector<u8>> encode_akai_sample(const PcmAudio& audio, const BankSample& sample,
                                                         AkaiSampleFamily family);

}  // namespace dc::formats
