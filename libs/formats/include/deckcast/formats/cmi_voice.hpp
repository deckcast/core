// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A reader and a writer of the voice files (.VC) of the Fairlight CMI Series I, II and IIx. The layout comes from a
/// study of 1683 different voices on public images of CMI disks, which were compared with public WAV files of the same
/// voices, and from the public "CMI Operation Manual". No program source was read. The files come from a CMI disk
/// (fs/qdos.hpp).
///
/// A voice file has 21888 bytes:
/// - Bytes 0 to 14FFh: the settings of the voice. Byte 83h is the mode: 4 is a sampled or drawn voice of 128 segments,
///   and 1 is a voice of 32 segments that the CMI makes from harmonics. Bytes A0h to A7h are the name of the control
///   file that belongs to the voice, or spaces.
/// - Byte 1332h is the first segment of the loop and byte 1333h the last one, from 0. Byte 133Bh is 1 when the loop is
///   on.
/// - Bytes 1500h to 54FFh: the waveform, 128 segments of 128 samples. A sample is one byte, and 80h is the centre.
/// - The last 128 bytes are not used.
///
/// The file has no sample rate. The manual says that a voice is in tune when one segment holds one cycle. The key A
/// with 110 Hz (MIDI key 45) then plays 14080 samples in a second, which is also the default rate of the sampler of
/// the CMI. So the reader gives 14080 Hz with the root key 45.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/formats/sample_bank.hpp>

#include <span>
#include <string>
#include <vector>

namespace dc::formats {

/// The bytes of a voice file.
inline constexpr usize kCmiVoiceBytes = 21888;
/// The samples of one segment, and the segments and samples of a voice.
inline constexpr u32 kCmiSegmentSamples = 128;
inline constexpr u32 kCmiVoiceSegments = 128;
inline constexpr u32 kCmiVoiceSamples = kCmiSegmentSamples * kCmiVoiceSegments;
/// The sample rate at the key kCmiRootKey (A, 110 Hz).
inline constexpr u32 kCmiSampleRate = 14080;
inline constexpr u8 kCmiRootKey = 45;

/// One CMI voice, as a bank of one sample.
class CmiVoice final : public SampleBank {
public:
    /// Gives "Fairlight CMI voice".
    [[nodiscard]] std::string format_name() const override;
    /// Gives the one sample. Its name is the name that open_cmi_voice() got.
    [[nodiscard]] std::span<const BankSample> samples() const noexcept override { return {&sample_, 1}; }
    /// Decodes the waveform to mono PCM: 128 segments, or 32 segments for a voice of mode 1.
    [[nodiscard]] Result<PcmAudio> decode(usize index) const override;

    /// Gives the mode: 1 or 4.
    [[nodiscard]] u8 mode() const noexcept { return mode_; }
    /// Gives the name of the control file, or an empty text.
    [[nodiscard]] const std::string& control_file() const noexcept { return control_file_; }

private:
    /// Lets open_cmi_voice fill the voice.
    friend Result<CmiVoice> open_cmi_voice(std::span<const u8> file, std::string name);

    std::vector<u8> waveform_;  ///< The samples that the voice uses.
    u8 mode_{4};                ///< The mode.
    std::string control_file_;  ///< The name of the control file.
    BankSample sample_;         ///< The bank facts.
};

/// Tells if the bytes are a CMI voice file: the size and a known mode.
[[nodiscard]] bool is_cmi_voice(std::span<const u8> file) noexcept;

/// Opens a voice file. name is the name of the sample, because the file does not hold one. A loop with segments
/// outside the voice is left off. It fails with parse when is_cmi_voice() is false.
[[nodiscard]] Result<CmiVoice> open_cmi_voice(std::span<const u8> file, std::string name = "Voice");

/// Makes a voice file of mode 4 from mono audio. The samples are taken as they are, so resample the audio to
/// kCmiSampleRate first. Audio shorter than a voice gets silence at the end. info gives the loop: the CMI loops whole
/// segments, so the loop points move to the nearest limits of segments. The other settings are the values that most
/// voices of the study share. It fails with invalid_argument for audio that is not mono, has no frames or has more
/// than kCmiVoiceSamples frames, or a loop outside the audio.
[[nodiscard]] Result<std::vector<u8>> encode_cmi_voice(const PcmAudio& audio, const SampleInfo& info);

}  // namespace dc::formats
