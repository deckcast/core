// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/formats/ensoniq_instrument.hpp>

#include "sampler_encode.hpp"

#include <deckcast/base/byte_order.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <string_view>

namespace dc::formats {
namespace {

/// The words of the instrument object before the first child object.
constexpr u64 kInstrumentWords = 328;
/// The words of the header of a wavesample object.
constexpr u64 kWavesampleWords = 144;
/// The first word of the name of an object, and its characters.
constexpr u64 kNameWord = 5;
constexpr u64 kNameChars = 12;
/// The words of the sample start, sample end, loop start and loop end in a wavesample header.
constexpr u64 kStartWord = 120;
constexpr u64 kEndWord = 124;
constexpr u64 kLoopStartWord = 128;
constexpr u64 kLoopEndWord = 132;
/// The word of the loop mode.
constexpr u64 kLoopModeWord = 119;
/// The words of the root key, the rate, the lowest key and the highest key.
constexpr u64 kRootKeyWord = 85;
constexpr u64 kRateWord = 136;
constexpr u64 kLowKeyWord = 137;
constexpr u64 kHighKeyWord = 138;
/// The samples that can follow the sample end in the data of a wavesample object.
constexpr u64 kEndSlack = 16;
/// The clock of the sample rate in Hz, times 256 for the fraction of the divisor.
constexpr u64 kRateClock = 625000ULL * 256ULL;

/// Gives word i of the data (most significant byte first).
u16 word(std::span<const u8> d, u64 i) noexcept {
    const auto at = static_cast<usize>(i * 2);
    return static_cast<u16>((d[at] << 8U) | d[at + 1]);
}

/// Gives the high byte of word i.
u8 high(std::span<const u8> d, u64 i) noexcept {
    return d[static_cast<usize>(i * 2)];
}

/// Gives the size in words of the object at word i.
u64 object_words(std::span<const u8> d, u64 i) noexcept {
    const u64 low = high(d, i);
    const u64 top = (word(d, i + 1) >> 4U) & 0xFFFU;
    return ((top << 8U) | low) * 8;
}

/// Gives the signed 32-bit value of the high bytes of words i to i + 3.
s64 position(std::span<const u8> d, u64 i) noexcept {
    const u32 v =
        (u32{high(d, i)} << 24U) | (u32{high(d, i + 1)} << 16U) | (u32{high(d, i + 2)} << 8U) | high(d, i + 3);
    return static_cast<s32>(v);
}

/// Gives the name of the object at word i, without the spaces at the end. A byte that is not printable gives "_".
std::string object_name(std::span<const u8> d, u64 i) {
    std::string name;
    for (u64 k = 0; k < kNameChars; ++k) {
        const u8 c = high(d, i + kNameWord + k);
        name += c >= 0x20 && c < 0x7F ? static_cast<char>(c) : '_';
    }
    while (!name.empty() && name.back() == ' ') {
        name.pop_back();
    }
    return name;
}

/// Gives the name of an EFE header (bytes 18 to 29), without the spaces at the end.
std::string efe_name(std::span<const u8> file) {
    std::string name;
    for (usize i = 18; i < 30; ++i) {
        const u8 c = file[i];
        name += c >= 0x20 && c < 0x7F ? static_cast<char>(c) : '_';
    }
    while (!name.empty() && name.back() == ' ') {
        name.pop_back();
    }
    return name;
}

}  // namespace

/// Checks CR LF, "Eps File:" and the 1Ah byte.
bool has_efe_header(std::span<const u8> file) noexcept {
    constexpr std::string_view kMark = "\r\nEps File:";
    return file.size() >= kEfeHeaderBytes && std::memcmp(file.data(), kMark.data(), kMark.size()) == 0 &&
           file[49] == 0x1A;
}

/// Reads the type, the name and the size, then copies the blocks.
Result<EfeFile> read_efe(std::span<const u8> file) {
    if (!has_efe_header(file)) {
        return fail(ErrorCode::parse, "The file has no EFE header");
    }
    EfeFile out;
    out.type = file[50];
    out.name = efe_name(file);
    out.blocks = static_cast<u16>((file[52] << 8U) | file[53]);
    const usize bytes = usize{out.blocks} * 512;
    if (file.size() - kEfeHeaderBytes < bytes) {
        return fail(ErrorCode::parse, "The EFE file is shorter than its size");
    }
    out.data.assign(file.begin() + kEfeHeaderBytes,
                    file.begin() + static_cast<std::ptrdiff_t>(kEfeHeaderBytes + bytes));
    return out;
}

/// Divides the clock by the word, with the two special values below 0200h.
u32 ensoniq_sample_rate(u16 word) noexcept {
    if (word >= 0x0200) {
        return static_cast<u32>((kRateClock + word / 2) / word);
    }
    return word >= 0x0100 ? 44100 : 48000;
}

/// Names the format.
std::string EnsoniqInstrument::format_name() const {
    return "Ensoniq EPS instrument";
}

/// Converts the 16-bit values from the sample start to the sample end.
Result<PcmAudio> EnsoniqInstrument::decode(usize index) const {
    if (index >= wavesamples_.size()) {
        return fail(ErrorCode::invalid_argument, "No wavesample has this index");
    }
    const auto& w = wavesamples_[index];
    PcmAudio audio;
    audio.sample_rate = samples_[index].info.sample_rate;
    audio.channels = 1;
    audio.source_format = SampleFormat::int16;
    audio.samples.reserve(static_cast<usize>(w.end - w.start + 1));
    for (u64 i = w.start; i <= w.end; ++i) {
        audio.samples.push_back(int_to_float(static_cast<s16>(word(data_, w.data_word + i)), 16));
    }
    return audio;
}

/// Checks the instrument size, walks the objects and keeps each wavesample with sample data.
Result<EnsoniqInstrument> open_ensoniq_instrument(std::vector<u8> data, EnsoniqParts parts) {
    EnsoniqInstrument inst;
    inst.data_ = std::move(data);
    const std::span<const u8> d = inst.data_;
    if (d.size() < kInstrumentWords * 2) {
        return fail(ErrorCode::parse, "The file is too short for an Ensoniq instrument");
    }
    const u64 total = object_words(d, 0);
    if (total < kInstrumentWords) {
        return fail(ErrorCode::parse, "The instrument size is not inside the file");
    }
    if (total * 2 > d.size()) {
        if (parts != EnsoniqParts::allow_first_part) {
            return fail(ErrorCode::parse, "The instrument size is not inside the file");
        }
        inst.complete_ = false;
    }
    const u64 have = std::min<u64>(total, d.size() / 2);
    inst.name_ = object_name(d, 0);
    for (u64 at = kInstrumentWords; at < total;) {
        const u64 size = at + 2 <= have ? object_words(d, at) : 0;
        if (!inst.complete_ && (size == 0 || at + size > have) && size <= total - at) {
            break;  // The next parts of the instrument hold the rest.
        }
        if (size == 0 || at + size > total) {
            return fail(ErrorCode::parse, "An object of the instrument runs past its end");
        }
        if (size > kWavesampleWords) {
            const s64 start = position(d, at + kStartWord);
            const s64 end = position(d, at + kEndWord);
            const u64 samples = size - kWavesampleWords;
            // Some instruments give an end one sample past the data. The last sample is then the end.
            if (start >= 0 && end >= start && static_cast<u64>(start / 512) < samples &&
                static_cast<u64>(end / 512) <= samples && static_cast<u64>(end / 512) + kEndSlack >= samples) {
                EnsoniqWavesample w;
                w.data_word = at + kWavesampleWords;
                w.start = static_cast<u64>(start / 512);
                w.end = std::min<u64>(static_cast<u64>(end / 512), samples - 1);
                w.rate_word = word(d, at + kRateWord);
                w.root_key = high(d, at + kRootKeyWord);
                w.low_key = high(d, at + kLowKeyWord);
                w.high_key = high(d, at + kHighKeyWord);
                w.loop_mode = high(d, at + kLoopModeWord);
                BankSample s;
                s.number = static_cast<u32>(inst.samples_.size() + 1);
                s.name = object_name(d, at);
                s.info.sample_rate = ensoniq_sample_rate(w.rate_word);
                s.info.channels = 1;
                s.info.frames = w.end - w.start + 1;
                s.info.root_key = std::min<u8>(127, w.root_key);
                const s64 loop_start = position(d, at + kLoopStartWord);
                const s64 loop_end = position(d, at + kLoopEndWord);
                if (w.loop_mode != 0 && loop_start >= 0 && loop_end >= 0) {
                    const u64 ls = static_cast<u64>(loop_start / 512);
                    const u64 le = static_cast<u64>(loop_end / 512);
                    if (ls >= w.start && ls < le && le <= w.end) {
                        s.info.loop = true;
                        s.info.loop_start = ls - w.start;
                        s.info.loop_end = le - w.start;
                    }
                }
                inst.wavesamples_.push_back(w);
                inst.samples_.push_back(std::move(s));
            }
        }
        at += size;
    }
    return inst;
}

namespace {

/// The words of a layer object, and its first key word.
constexpr u64 kLayerWords = 112;
constexpr u64 kLayerKeysWord = 24;
/// The words of the tables with the places of the layers and of the wavesamples (number 0 is not used).
constexpr u64 kLayerTableWord = 50;
constexpr u64 kWavesampleTableWord = 66;
/// The words of a block of the disk, and the unit of an object size.
constexpr u64 kBlockWords = 256;
constexpr u64 kUnitWords = 8;
/// The largest instrument: its size has 20 bits in units of 8 words.
constexpr u64 kMaxInstrumentWords = 0xFFFFFULL * kUnitWords;
/// The most samples of a sound: a position is a signed 32-bit value in steps of 1/512 sample, and the last sound can
/// get the rest of a block.
constexpr u64 kMaxSoundSamples = (u64{1} << 22U) - 2 * kBlockWords;
/// The loop mode of a forward loop.
constexpr u8 kLoopForward = 2;

/// One word with a value that is not 0.
struct WordValue {
    u16 at;     ///< The word in the object.
    u16 value;  ///< The value.
};

/// The words of the instrument object that all the instruments of the study share, and the masks of the layers that
/// play for each position of the patch select buttons (words 22 to 25): layer 1 for each position.
constexpr std::array<WordValue, 14> kInstrumentValues{{
    {2, 0xCC80},
    {3, 0xFFD0},
    {4, 0xFFF8},
    {18, 0x0100},
    {19, 0x0100},
    {22, 0x0100},
    {23, 0x0100},
    {24, 0x0100},
    {25, 0x0100},
    {26, 0xFF00},
    {31, 0x2400},
    {32, 0x6000},
    {323, 0x1000},
    {327, 0x5500},
}};
/// The words of a layer object with their usual values.
constexpr std::array<WordValue, 4> kLayerValues{{{2, 0x0640}, {3, 0x0100}, {4, 0x0100}, {21, 0x7F00}}};
/// Words 22 to 118 of a new wavesample: the high bytes.
constexpr u64 kSettingsWord = 22;
constexpr std::array<u8, 97> kWavesampleSettings{
    0x0A, 0x64, 0x7F, 0x40, 0x5A, 0x64, 0x34, 0x50, 0x55, 0x28, 0x40, 0x50, 0x1E, 0x00, 0x80, 0x00, 0x00,  // 22
    0x00, 0x00, 0x00, 0x40, 0x7F, 0x0A, 0x40, 0x7F, 0x40, 0x3C, 0x64, 0x34, 0x37, 0x55, 0x28, 0x32, 0x50,  // 39
    0x1E, 0x00, 0x81, 0x00, 0x00, 0x00, 0x00, 0x00, 0x28, 0x28, 0x1E, 0x5A, 0x7F, 0x28, 0x5A, 0x7F, 0x28,  // 56
    0x5A, 0x7F, 0x28, 0x5A, 0x7F, 0x1E, 0x01, 0xE0, 0x28, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x0D,  // 73
    0x03, 0x00, 0x00, 0x03, 0x7F, 0x7F, 0x0A, 0x0A, 0x14, 0x14, 0x0D, 0x0D, 0x14, 0x00, 0x7F, 0x0D, 0x00,  // 90
    0x7F, 0x7F, 0x7F, 0x03, 0x00, 0x00, 0x28, 0x00, 0x28, 0x0A, 0x00, 0x14,                                // 107
};
/// The other words of a wavesample with their usual values.
constexpr std::array<WordValue, 3> kWavesampleValues{{{2, 0x0880}, {139, 0x0D00}, {141, 0x0600}}};

/// Writes words into the bytes of an instrument.
class WordWriter {
public:
    /// Makes an instrument of zeros.
    explicit WordWriter(u64 words) : bytes_(static_cast<usize>(words * 2), 0) {}

    /// Writes a word.
    void put(u64 at, u32 value) noexcept { endian::put_be16(&bytes_[static_cast<usize>(at * 2)], value); }
    /// Writes the high byte of a word.
    void put_high(u64 at, u8 value) noexcept { bytes_[static_cast<usize>(at * 2)] = value; }
    /// Writes a list of words of the object at a word.
    void put_values(u64 object, std::span<const WordValue> values) noexcept {
        for (const auto& v : values) {
            put(object + v.at, v.value);
        }
    }
    /// Writes the start of an object: its size and its name.
    void put_object(u64 at, u64 words, std::string_view name) {
        const u64 units = words / kUnitWords;
        put_high(at, static_cast<u8>(units));
        put(at + 1, static_cast<u32>((units >> 8U) << 4U));
        for (u64 i = 0; i < kNameChars; ++i) {
            char c = i < name.size() ? name[static_cast<usize>(i)] : ' ';
            c = c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
            put_high(at + kNameWord + i, c >= 0x20 && c < 0x7F ? static_cast<u8>(c) : u8{' '});
        }
    }
    /// Writes a sample position into the high bytes of 4 words.
    void put_position(u64 at, u64 sample) noexcept {
        const u64 v = sample * 512;
        for (u64 i = 0; i < 4; ++i) {
            put_high(at + i, static_cast<u8>(v >> (24 - 8 * i)));
        }
    }
    /// Writes the place of an object into entry index of a table.
    void put_place(u64 table, u64 index, u64 object) noexcept {
        const u64 units = object / kUnitWords;
        put_high(table + 2 * index, static_cast<u8>(units >> 8U));
        put_high(table + 2 * index + 1, static_cast<u8>(units));
    }
    /// Gives the bytes.
    [[nodiscard]] std::vector<u8> take() noexcept { return std::move(bytes_); }

private:
    std::vector<u8> bytes_;
};

/// Rounds a count up to a multiple of unit.
constexpr u64 round_up(u64 value, u64 unit) noexcept {
    return (value + unit - 1) / unit * unit;
}

/// Gives the words of the object of a sound.
u64 sound_words(const EnsoniqSound& s) noexcept {
    return round_up(kWavesampleWords + s.audio.frames(), kUnitWords);
}

/// Checks the audio and the keys of a sound.
Result<void> check_sound(const EnsoniqSound& s) {
    if (auto r = detail::check_sampler_audio(s.audio, s.sample.info); !r.ok()) {
        return r;
    }
    if (kRateClock / s.audio.sample_rate > 0xFFFF) {
        return fail(ErrorCode::invalid_argument, "The sample rate is too low for an Ensoniq sampler");
    }
    if (s.audio.frames() > kMaxSoundSamples) {
        return fail(ErrorCode::invalid_argument, "The sample is too long for an Ensoniq sampler");
    }
    if (s.low_key < kEnsoniqLowKey || s.high_key > kEnsoniqHighKey || s.low_key > s.high_key) {
        return fail(ErrorCode::invalid_argument, "The keys of a sound are outside the Ensoniq key range");
    }
    return {};
}

/// Writes the wavesample object of a sound at a word.
void put_wavesample(WordWriter& out, u64 at, u64 words, const EnsoniqSound& s) {
    const auto& info = s.sample.info;
    out.put_object(at, words, s.sample.name);
    out.put_values(at, kWavesampleValues);
    for (usize i = 0; i < kWavesampleSettings.size(); ++i) {
        out.put_high(at + kSettingsWord + i, kWavesampleSettings[i]);
    }
    const u64 frames = s.audio.frames();
    // The last sound gets the rest of the last block. Its end is then the end of the silence.
    const u64 room = words - kWavesampleWords;
    const u64 end = room - frames > kEndSlack - 1 ? room - 1 : frames - 1;
    out.put_high(at + kRootKeyWord, info.root_key);
    out.put_high(at + kLoopModeWord, info.loop ? kLoopForward : u8{0});
    out.put_position(at + kStartWord, 0);
    out.put_position(at + kEndWord, end);
    out.put_position(at + kLoopStartWord, info.loop ? info.loop_start : 0);
    out.put_position(at + kLoopEndWord, info.loop ? info.loop_end : end);
    out.put(at + kRateWord, static_cast<u32>((kRateClock + s.audio.sample_rate / 2) / s.audio.sample_rate));
    out.put_high(at + kLowKeyWord, s.low_key);
    out.put_high(at + kHighKeyWord, s.high_key);
    for (u64 i = 0; i < frames; ++i) {
        out.put(at + kWavesampleWords + i, static_cast<u16>(float_to_int(s.audio.samples[static_cast<usize>(i)], 16)));
    }
}

}  // namespace

/// Puts the instrument object, one layer and the wavesamples one after the other.
Result<std::vector<u8>> encode_ensoniq_instrument(std::string_view name, std::span<const EnsoniqSound> sounds) {
    if (sounds.empty() || sounds.size() > kEnsoniqMaxWavesamples) {
        return fail(ErrorCode::invalid_argument, "An Ensoniq instrument has 1 to 127 samples");
    }
    u64 used = kInstrumentWords + kLayerWords;
    for (const auto& s : sounds) {
        if (auto r = check_sound(s); !r.ok()) {
            return r.error();
        }
        used += sound_words(s);
    }
    const u64 total = round_up(used, kBlockWords);
    if (total > kMaxInstrumentWords) {
        return fail(ErrorCode::invalid_argument, "The samples are too large for one Ensoniq instrument");
    }
    WordWriter out(total);
    out.put_object(0, total, name);
    out.put_values(0, kInstrumentValues);
    out.put_place(kLayerTableWord, 0, kInstrumentWords);
    out.put_object(kInstrumentWords, kLayerWords, "UNNAMEDLAYER");
    out.put_values(kInstrumentWords, kLayerValues);
    u64 at = kInstrumentWords + kLayerWords;
    for (usize i = 0; i < sounds.size(); ++i) {
        const auto& s = sounds[i];
        const u64 words = i + 1 == sounds.size() ? total - at : sound_words(s);
        out.put_place(kWavesampleTableWord, i + 1, at);
        for (u64 key = s.low_key; key <= s.high_key; ++key) {
            out.put_high(kInstrumentWords + kLayerKeysWord + key - kEnsoniqLowKey, static_cast<u8>(i + 1));
        }
        put_wavesample(out, at, words, s);
        at += words;
    }
    return out.take();
}

/// Reads the EFE file and asks for the instrument type.
Result<EnsoniqInstrument> open_efe_instrument(std::span<const u8> file) {
    auto efe = read_efe(file);
    if (!efe.ok()) {
        return efe.error();
    }
    if (efe.value().type != kEnsoniqInstrumentType) {
        return fail(ErrorCode::parse, "The EFE file does not hold an instrument");
    }
    return open_ensoniq_instrument(std::move(efe.value().data));
}

}  // namespace dc::formats
