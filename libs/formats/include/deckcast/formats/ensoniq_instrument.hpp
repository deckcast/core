// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The instrument files of the Ensoniq EPS, EPS-16 Plus and ASR samplers (roadmap of Dub, milestone 5, step 9), and
/// the EFE file (the Giebler file image of one Ensoniq file). No public description of the instrument layout exists:
/// the layout comes from a black-box study of public disk images (the EPS and EPS-16 Plus disks on the Internet
/// Archive, where the same disk is also kept as separate EFE files to compare). No program source was read. The
/// fs::EnsoniqVolume reader gives the files of a disk.
///
/// The EFE file: a header of 512 bytes, then the blocks of the file. The header starts with CR LF and
/// "Eps File:", then the 12-character name at byte 18 and a type text. Byte 49 is 1Ah, byte 50 is the file type of the
/// directory (3 is an instrument), and bytes 52 and 53 are the size in blocks (most significant byte first).
///
/// The instrument file is a sequence of 16-bit words (most significant byte first). Most parameters use the high byte
/// of a word. The file is a heap of objects. Each object starts with its size: the high byte of word 0 is bits 0 to 7
/// and bits 4 to 15 of word 1 are bits 8 to 19, in units of 8 words. Words 5 to 16 of an object hold its name (one
/// character in the high byte of each word).
/// - The instrument object starts the file. Its size is the size of the whole instrument. The next object starts at
///   word 328.
/// - A layer object has 112 words. A wavesample object has a header of 144 words. A wavesample object that has sample
///   data keeps the samples after its header, one signed 16-bit value in each word (the EPS uses the high 13 bits).
///   A wavesample object of 144 words uses the samples of another wavesample.
/// - In the header of a wavesample, four signed 32-bit values (one byte in the high byte of each word) at words 120,
///   124, 128 and 132 give the sample start, the sample end, the loop start and the loop end. Each value / 512 is a
///   sample index in the data of the object (the low 9 bits are a fraction). The sample end is the last sample.
/// - The high byte of word 119 is the loop mode: 0 plays the sample without a loop; the study saw 2 and 3 on looped
///   samples. The loop points of a sample without a loop can hold any value.
/// - The high byte of word 85 is the root key, and words 137 and 138 are the lowest and the highest key.
/// - Word 136 gives the sample rate: 625000 × 256 / word (the high byte is the integer part of the divisor, the low
///   byte its fraction; 1400h is 31250 Hz). The value 0100h is 44100 Hz and a value below 0100h is 48000 Hz. These
///   rates agree with the pitch of the tonal samples of the study and their root keys.
///
/// - The instrument object holds tables of 2 words for each child. The high bytes of the two words are the place of the
///   child in units of 8 words. The layers start at word 50 and the wavesamples, from number 1, at word 68.
/// - A layer has the number of the wavesample of each key at words 24 to 111: keys 21 to 108.
///
/// The writer makes one layer. It fills the settings that it does not know (the envelopes, the filters and the output)
/// with the values that most wavesamples with the name "UNNAMED WS" have, the name of a new sample.
///
/// The reader gives each wavesample that has sample data, from its sample start to its sample end, with its loop when
/// its loop mode is not 0 and the loop start comes before the loop end. A WAV loop is always a forward loop. The values
/// are as stored.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/formats/sample_bank.hpp>

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::formats {

/// The bytes of the header of an EFE file.
inline constexpr usize kEfeHeaderBytes = 512;
/// The file type of an instrument in an Ensoniq directory.
inline constexpr u8 kEnsoniqInstrumentType = 3;

/// One Ensoniq file from an EFE file.
struct EfeFile {
    u8 type{0};            ///< The file type of the directory (3 for an instrument).
    std::string name;      ///< The name, without the spaces at the end.
    u16 blocks{0};         ///< The size in 512-byte blocks.
    std::vector<u8> data;  ///< The bytes of the file (the blocks after the header).
};

/// Reads an EFE file. It fails with parse when the header is not an EFE header or the file is shorter than its size.
[[nodiscard]] Result<EfeFile> read_efe(std::span<const u8> file);

/// Tells if the bytes start with an EFE header.
[[nodiscard]] bool has_efe_header(std::span<const u8> file) noexcept;

/// Gives the sample rate in Hz of the rate word of a wavesample (word 136, see the file comment).
[[nodiscard]] u32 ensoniq_sample_rate(u16 word) noexcept;

/// The facts of one wavesample with sample data.
struct EnsoniqWavesample {
    u64 data_word{0};  ///< The word of the instrument where the sample data of the object starts.
    u64 start{0};      ///< The sample start, in samples from data_word.
    u64 end{0};        ///< The sample end (the last sample), in samples from data_word.
    u16 rate_word{0};  ///< Word 136 of the header.
    u8 loop_mode{0};   ///< The loop mode (0: no loop).
    u8 root_key{0};    ///< The root key.
    u8 low_key{0};     ///< The lowest key.
    u8 high_key{0};    ///< The highest key.
};

/// What open_ensoniq_instrument accepts when the instrument is larger than the bytes.
enum class EnsoniqParts {
    whole_only,        ///< The bytes must hold the whole instrument.
    allow_first_part,  ///< The bytes can be the first parts of an instrument that spans more than one disk. The
                       ///< instrument gives only the wavesamples whose objects are inside the bytes.
};

/// An Ensoniq instrument as a SampleBank: one sample for each wavesample with sample data, in the order of the file.
class EnsoniqInstrument final : public SampleBank {
public:
    /// Gives "Ensoniq EPS instrument".
    [[nodiscard]] std::string format_name() const override;
    /// Gives the wavesamples with sample data.
    [[nodiscard]] std::span<const BankSample> samples() const noexcept override { return samples_; }
    /// Decodes a wavesample to mono PCM, from its sample start to its sample end.
    [[nodiscard]] Result<PcmAudio> decode(usize index) const override;

    /// Gives the name of the instrument, without the spaces at the end.
    [[nodiscard]] const std::string& name() const noexcept { return name_; }
    /// Gives the facts of each sample of samples().
    [[nodiscard]] std::span<const EnsoniqWavesample> wavesamples() const noexcept { return wavesamples_; }
    /// Tells if the bytes hold the whole instrument. It is false for the first part of an instrument that spans more
    /// than one disk, opened with EnsoniqParts::allow_first_part.
    [[nodiscard]] bool complete() const noexcept { return complete_; }

private:
    /// Lets open_ensoniq_instrument fill the instrument.
    friend Result<EnsoniqInstrument> open_ensoniq_instrument(std::vector<u8> data, EnsoniqParts parts);

    std::vector<u8> data_;                        ///< The bytes of the instrument file.
    std::string name_;                            ///< The name of the instrument.
    std::vector<EnsoniqWavesample> wavesamples_;  ///< The facts of each sample.
    std::vector<BankSample> samples_;             ///< The bank facts of each sample.
    bool complete_{true};                         ///< The bytes hold the whole instrument.
};

/// Opens the bytes of an instrument file (without an EFE header). It fails with parse when the instrument size is not
/// inside the bytes (unless parts is allow_first_part) or an object runs past the end of the instrument. The parts of
/// an instrument that spans more than one disk, joined in the order of their multi-file index, are a whole instrument.
[[nodiscard]] Result<EnsoniqInstrument> open_ensoniq_instrument(std::vector<u8> data,
                                                                EnsoniqParts parts = EnsoniqParts::whole_only);

/// The lowest and the highest key of a layer.
inline constexpr u8 kEnsoniqLowKey = 21;
inline constexpr u8 kEnsoniqHighKey = 108;
/// The most wavesamples of an instrument.
inline constexpr usize kEnsoniqMaxWavesamples = 127;

/// One sound of a new instrument.
struct EnsoniqSound {
    PcmAudio audio;                ///< The mono audio.
    BankSample sample;             ///< The name, the root key and the loop. The rate and the length come from audio.
    u8 low_key{kEnsoniqLowKey};    ///< The lowest key that plays the sound.
    u8 high_key{kEnsoniqHighKey};  ///< The highest key that plays the sound.
};

/// Makes an instrument file with one layer from sounds. The file has whole blocks of 512 bytes, so up to 262 samples of
/// silence follow the last sound. Names get capitals and at most 12 characters. When the key ranges of two sounds
/// overlap, the later sound has the keys. It fails with invalid_argument for no sounds, more than
/// kEnsoniqMaxWavesamples, audio that is not mono or has no frames, a rate below 2442 Hz, a loop outside the audio, a
/// key range outside kEnsoniqLowKey to kEnsoniqHighKey, or more data than an instrument can hold.
[[nodiscard]] Result<std::vector<u8>> encode_ensoniq_instrument(std::string_view name,
                                                                std::span<const EnsoniqSound> sounds);

/// Opens the instrument of an EFE file. It fails with parse when the file is not an EFE file of an instrument.
[[nodiscard]] Result<EnsoniqInstrument> open_efe_instrument(std::span<const u8> file);

}  // namespace dc::formats
