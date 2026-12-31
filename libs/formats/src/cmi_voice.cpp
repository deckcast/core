// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/formats/cmi_voice.hpp"

#include "sampler_encode.hpp"

#include <algorithm>
#include <array>
#include <utility>

namespace dc::formats {
namespace {

/// The places of the fields.
constexpr usize kModeAt = 0x83;
constexpr usize kControlNameAt = 0xA0;
constexpr usize kControlNameChars = 8;
constexpr usize kLoopStartAt = 0x1332;
constexpr usize kLoopEndAt = 0x1333;
constexpr usize kLoopOnAt = 0x133B;
constexpr usize kWaveformAt = 0x1500;
constexpr usize kWaveformEnd = kWaveformAt + kCmiVoiceSamples;
/// The modes, and the segments that a voice of mode 1 uses.
constexpr u8 kMode1 = 1;
constexpr u8 kMode4 = 4;
constexpr u32 kMode1Segments = 32;
/// The value of a sample at the centre.
constexpr s32 kCentre = 0x80;

/// The table of 33 play settings: its place, the size of a row, and the row that most voices have. Byte 3 of a row is
/// its number. The row before the last one is different.
constexpr usize kRowsAt = 0x1100;
constexpr usize kRows = 33;
constexpr usize kSpecialRow = 31;
constexpr std::array<u8, 16> kRow{0, 0, 0, 0, 0x32, 0x08, 0, 0, 0, 0, 0, 0x0A, 0x30, 0, 0x21, 0};

/// The table of the functions of the controls: its place, and the first 3 bytes and byte 4 of each row of 8 bytes.
constexpr usize kControlsAt = 0x1400;
constexpr std::array<std::array<u8, 4>, 23> kControls{{
    {0x20, 0x06, 0xB1, 0x04}, {0x30, 0x07, 0xC1, 0}, {0x40, 0x01, 0xD0, 0},    {0x50, 0x02, 0xB1, 0},
    {0x60, 0x03, 0xB1, 0},    {0x70, 0x08, 0xB1, 0}, {0x80, 0x04, 0xB1, 0},    {0x90, 0x05, 0xB1, 0},
    {0xA0, 0x0A, 0xC1, 0},    {0xB0, 0x0C, 0xC1, 0}, {0xC0, 0x0B, 0xB1, 0},    {0xD0, 0x0D, 0xC0, 0},
    {0xE0, 0x0E, 0xC1, 0},    {0xF0, 0x0F, 0xC1, 0}, {0xF2, 0x10, 0xB1, 1},    {0xF4, 0x11, 0xB1, 1},
    {0xF6, 0x12, 0xB1, 1},    {0xF7, 0x13, 0xC1, 0}, {0xF8, 0x14, 0xB1, 0x40}, {0xF9, 0x15, 0xB1, 0},
    {0xFA, 0x16, 0xC1, 0},    {0xFB, 0x17, 0xB1, 0}, {0xFC, 0x18, 0xB1, 0},
}};

/// One byte of the settings with the value that most voices have.
struct Setting {
    u16 at;    ///< The place.
    u8 value;  ///< The value.
};

/// The settings outside the two tables.
constexpr std::array<Setting, 22> kSettings{{
    {0x00, kMode4}, {0x01, 0x04},   {0x81, 0x41},   {0x82, 0xFF},   {kModeAt, kMode4}, {0x86, 0x5D},
    {0x12F5, 0x00}, {0x12F6, 0x33}, {0x1310, 0xFF}, {0x131B, 0x0A}, {0x131C, 0x30},    {0x131D, 0x0A},
    {0x131E, 0x30}, {0x1320, 0xFF}, {0x132B, 0x0A}, {0x132C, 0x30}, {0x132D, 0x0A},    {0x132E, 0x30},
    {0x1333, 0x7F}, {0x1334, 0x7F}, {0x133D, 0x5F}, {0x133E, 0x10},
}};
/// The value that fills the end of the file.
constexpr u8 kFiller = 0xE5;

/// Makes a voice file of mode 4 with silence and the settings that most voices have.
std::vector<u8> default_voice() {
    std::vector<u8> out(kCmiVoiceBytes, 0);
    std::fill_n(out.begin() + kControlNameAt, kControlNameChars, u8{' '});
    for (usize i = 0; i < kRows; ++i) {
        u8* row = &out[kRowsAt + i * kRow.size()];
        std::copy(kRow.begin(), kRow.end(), row);
        row[3] = static_cast<u8>(i);
    }
    static_assert(kRowsAt + kSpecialRow * kRow.size() + 5 == 0x12F5);
    for (usize i = 0; i < kControls.size(); ++i) {
        u8* row = &out[kControlsAt + i * 8];
        std::copy_n(kControls[i].begin(), 3, row);
        row[4] = kControls[i][3];
    }
    for (const auto& s : kSettings) {
        out[s.at] = s.value;
    }
    std::fill(out.begin() + kWaveformAt, out.begin() + kWaveformEnd, static_cast<u8>(kCentre));
    std::fill(out.begin() + kWaveformEnd, out.end(), kFiller);
    return out;
}

}  // namespace

/// Checks the size and the mode.
bool is_cmi_voice(std::span<const u8> file) noexcept {
    return file.size() == kCmiVoiceBytes && (file[kModeAt] == kMode1 || file[kModeAt] == kMode4);
}

/// Names the format.
std::string CmiVoice::format_name() const {
    return "Fairlight CMI voice";
}

/// Moves the centre of each byte to 0.
Result<PcmAudio> CmiVoice::decode(usize index) const {
    if (index != 0) {
        return fail(ErrorCode::invalid_argument, "A Fairlight voice file has one sample");
    }
    PcmAudio audio;
    audio.sample_rate = kCmiSampleRate;
    audio.channels = 1;
    audio.samples.resize(waveform_.size());
    std::transform(waveform_.begin(), waveform_.end(), audio.samples.begin(),
                   /// Converts one sample.
                   [](u8 v) { return int_to_float(s32{v} - kCentre, 8); });
    return audio;
}

/// Reads the mode, the control file and the loop, and keeps the segments that the mode uses.
Result<CmiVoice> open_cmi_voice(std::span<const u8> file, std::string name) {
    if (!is_cmi_voice(file)) {
        return fail(ErrorCode::parse, "The file is not a Fairlight CMI voice");
    }
    CmiVoice voice;
    voice.mode_ = file[kModeAt];
    for (const u8 c : file.subspan(kControlNameAt, kControlNameChars)) {
        voice.control_file_ += c > 0x20 && c < 0x7F ? static_cast<char>(c) : ' ';
    }
    voice.control_file_.erase(voice.control_file_.find_last_not_of(' ') + 1);
    const u32 segments = voice.mode_ == kMode1 ? kMode1Segments : kCmiVoiceSegments;
    const auto wave = file.subspan(kWaveformAt, usize{segments} * kCmiSegmentSamples);
    voice.waveform_.assign(wave.begin(), wave.end());
    voice.sample_.number = 1;
    voice.sample_.name = std::move(name);
    auto& info = voice.sample_.info;
    info.sample_rate = kCmiSampleRate;
    info.root_key = kCmiRootKey;
    info.frames = wave.size();
    const u32 first = file[kLoopStartAt];
    // A new voice has the loop end 127, also in mode 1.
    const u32 last = std::min<u32>(file[kLoopEndAt], segments - 1);
    if (file[kLoopOnAt] == 1 && first <= last && file[kLoopEndAt] < kCmiVoiceSegments) {
        info.loop = true;
        info.loop_start = u64{first} * kCmiSegmentSamples;
        info.loop_end = u64{last + 1} * kCmiSegmentSamples - 1;
    }
    return voice;
}

/// Copies the audio into a default voice and rounds the loop to whole segments.
Result<std::vector<u8>> encode_cmi_voice(const PcmAudio& audio, const SampleInfo& info) {
    if (auto r = detail::check_sampler_audio(audio, info); !r.ok()) {
        return r.error();
    }
    if (audio.frames() > kCmiVoiceSamples) {
        return fail(ErrorCode::invalid_argument, "A Fairlight voice has at most 16384 samples");
    }
    auto out = default_voice();
    std::transform(audio.samples.begin(), audio.samples.end(), out.begin() + kWaveformAt,
                   /// Converts one sample.
                   [](f32 v) { return static_cast<u8>(float_to_int(v, 8) + kCentre); });
    if (info.loop) {
        /// Gives the nearest limit between two segments.
        const auto nearest = [](u64 frame) {
            return static_cast<u32>((frame + kCmiSegmentSamples / 2) / kCmiSegmentSamples);
        };
        const u32 first = std::min(nearest(info.loop_start), kCmiVoiceSegments - 1);
        const u32 end = std::max(nearest(info.loop_end + 1), first + 1);
        out[kLoopStartAt] = static_cast<u8>(first);
        out[kLoopEndAt] = static_cast<u8>(end - 1);
        out[kLoopOnAt] = 1;
    }
    return out;
}

}  // namespace dc::formats
