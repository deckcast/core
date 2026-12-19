// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/formats/ensoniq_instrument.hpp>

#include <algorithm>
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
