// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/formats/akai_sample.hpp"

#include "sampler_encode.hpp"

#include <deckcast/base/byte_order.hpp>
#include <deckcast/formats/akai_text.hpp>

#include <algorithm>
#include <span>
#include <string_view>

namespace dc::formats {
namespace {

/// The S1000 type byte of a sample.
constexpr u8 kS1000SampleMark = 3;
/// The loop modes of an S1000 sample that the writer uses: a loop that goes on in the release, and no loop.
constexpr u8 kS1000LoopInRelease = 0;
constexpr u8 kS1000NoLoop = 2;
/// The time of an S1000 loop that plays until the key is released.
constexpr u32 kS1000HoldLoop = 9999;
/// The rate up to which the bandwidth byte of an S1000 sample is 0.
constexpr u32 kS1000HalfRate = 22050;
/// Byte 2Bh of each S900 sample, and the loop length of a sample without a loop.
constexpr u8 kS900SampleMark = 'N';
constexpr u32 kS900NoLoopLength = 2000;

using endian::le16;
using endian::le32;
using endian::put_le16;
using endian::put_le32;

/// Removes the spaces at the end. An empty name gives "Sample".
std::string trimmed(std::string name) {
    while (!name.empty() && (name.back() == ' ' || name.back() == '\0')) {
        name.pop_back();
    }
    return name.empty() ? std::string("Sample") : name;
}

/// Gives the S900 name: 10 ASCII bytes. A byte that is not printable gives "_".
std::string s900_name(const std::vector<u8>& d) {
    std::string name;
    for (usize i = 0; i < 10; ++i) {
        const u8 c = d[i];
        name += c == 0 ? ' ' : (c >= 0x20 && c < 0x7F ? static_cast<char>(c) : '_');
    }
    return trimmed(name);
}

/// Gives the S1000 name: 12 codes of the Akai code at byte 3.
std::string s1000_name(const std::vector<u8>& d) {
    return trimmed(akai_text(std::span(d).subspan(3, kAkaiNameChars)));
}

/// Sets the loop of a sample from its end point (exclusive) and its length. A loop outside the data is left off.
void set_loop(SampleInfo& info, u64 end, u64 length) {
    if (length == 0 || end > info.frames || length > end) {
        return;
    }
    info.loop = true;
    info.loop_start = end - length;
    info.loop_end = end - 1;
}

/// Gives the 12-bit S900 value of sample i, from the packed data that starts at byte p.
s32 s900_value(const u8* p, usize i, usize half) noexcept {
    u32 v = 0;
    if (i < half) {
        v = (u32{p[2 * i + 1]} << 4U) | (p[2 * i] >> 4U);
    } else {
        const usize k = i - half;
        v = (u32{p[2 * half + k]} << 4U) | (p[2 * k] & 15U);
    }
    return v >= 2048 ? static_cast<s32>(v) - 4096 : static_cast<s32>(v);
}

}  // namespace

/// Names the family.
std::string AkaiSample::format_name() const {
    switch (family_) {
        case AkaiSampleFamily::s900: return "Akai S900 sample";
        case AkaiSampleFamily::s1000: return "Akai S1000 sample";
        case AkaiSampleFamily::s3000: return "Akai S3000 sample";
    }
    return "Akai sample";
}

/// Unpacks the 12-bit S900 values or copies the 16-bit S1000 values.
Result<PcmAudio> AkaiSample::decode(usize index) const {
    if (index != 0) {
        return fail(ErrorCode::invalid_argument, "An Akai sample file has one sample");
    }
    const auto n = static_cast<usize>(sample_.info.frames);
    PcmAudio audio;
    audio.sample_rate = sample_.info.sample_rate;
    audio.channels = 1;
    audio.samples.resize(n);
    if (family_ == AkaiSampleFamily::s900) {
        audio.source_format = SampleFormat::int16;
        const u8* p = data_.data() + kS900SampleHeader;
        const usize half = n / 2;
        for (usize i = 0; i < n; ++i) {
            audio.samples[i] = int_to_float(s900_value(p, i, half), 12);
        }
    } else {
        audio.source_format = SampleFormat::int16;
        const u8* p = data_.data() + (family_ == AkaiSampleFamily::s3000 ? kS3000SampleHeader : kS1000SampleHeader);
        for (usize i = 0; i < n; ++i) {
            const auto v = static_cast<s16>(p[2 * i] | (p[2 * i + 1] << 8U));
            audio.samples[i] = int_to_float(v, 16);
        }
    }
    return audio;
}

/// Checks the header and the size, then reads the name, the rate, the key and the loop.
Result<AkaiSample> open_akai_sample(std::vector<u8> data, AkaiSampleFamily family) {
    AkaiSample s;
    s.family_ = family;
    auto& info = s.sample_.info;
    info.channels = 1;
    s.sample_.number = 1;
    if (family == AkaiSampleFamily::s900) {
        if (data.size() < kS900SampleHeader) {
            return fail(ErrorCode::parse, "The S900 sample is shorter than its header");
        }
        const u64 n = le32(data, 0x10) & ~u32{1};  // The packing holds pairs of samples.
        if (kS900SampleHeader + n * 3 / 2 > data.size()) {
            return fail(ErrorCode::parse, "The S900 sample is shorter than its sample count");
        }
        s.sample_.name = s900_name(data);
        info.frames = n;
        info.sample_rate = le16(data, 0x14);
        info.root_key = static_cast<u8>(std::min<u32>(127, le16(data, 0x16) / 16));
        const u8 mode = data[0x1A];
        if (mode == 'L' || mode == 'A') {
            set_loop(info, std::min<u64>(le32(data, 0x1C), n), le32(data, 0x24));
        }
    } else {
        const usize header = family == AkaiSampleFamily::s3000 ? kS3000SampleHeader : kS1000SampleHeader;
        if (data.size() < header || data[0] != kS1000SampleMark) {
            return fail(ErrorCode::parse, "The file is not an S1000 or S3000 sample");
        }
        const u64 n = le32(data, 26);
        if (header + n * 2 > data.size()) {
            return fail(ErrorCode::parse, "The Akai sample is shorter than its sample count");
        }
        s.sample_.name = s1000_name(data);
        info.frames = n;
        info.sample_rate = le16(data, 138);
        info.root_key = std::min<u8>(127, data[2]);
        if (data[16] > 0) {
            set_loop(info, le32(data, 38), le32(data, 44));
        }
    }
    if (info.sample_rate == 0) {
        return fail(ErrorCode::parse, "The Akai sample has no sample rate");
    }
    s.data_ = std::move(data);
    return s;
}

namespace {

/// Makes the S900 file: the header, then pairs of 12-bit values.
std::vector<u8> encode_s900(const PcmAudio& audio, const BankSample& sample) {
    const usize n = (audio.frames() + 1) / 2 * 2;
    const auto count = static_cast<u32>(n);
    std::vector<u8> out(kS900SampleHeader + n * 3 / 2, 0);
    const std::string name = akai_ascii_name(sample.name);
    std::fill_n(out.begin(), kAkaiS900NameChars, u8{' '});
    std::copy(name.begin(), name.end(), out.begin());
    const auto& info = sample.info;
    put_le32(&out[0x10], count);
    put_le16(&out[0x14], audio.sample_rate);
    put_le16(&out[0x16], info.root_key * 16U);
    out[0x1A] = info.loop ? 'L' : 'O';
    put_le32(&out[0x1C], info.loop ? static_cast<u32>(info.loop_end + 1) : count);
    put_le32(&out[0x24],
             info.loop ? static_cast<u32>(info.loop_end + 1 - info.loop_start) : std::min(count, kS900NoLoopLength));
    out[0x2B] = kS900SampleMark;
    u8* p = &out[kS900SampleHeader];
    const usize half = n / 2;
    for (usize i = 0; i < half; ++i) {
        const auto first = static_cast<u32>(float_to_int(audio.samples[i], 12)) & 0xFFFU;
        const f32 later = half + i < audio.samples.size() ? audio.samples[half + i] : 0.0F;
        const auto second = static_cast<u32>(float_to_int(later, 12)) & 0xFFFU;
        p[2 * i] = static_cast<u8>(((first & 15U) << 4U) | (second & 15U));
        p[2 * i + 1] = static_cast<u8>(first >> 4U);
        p[2 * half + i] = static_cast<u8>(second >> 4U);
    }
    return out;
}

/// Makes the S1000 or S3000 file: the header, then 16-bit values.
std::vector<u8> encode_s1000(const PcmAudio& audio, const BankSample& sample, usize header) {
    const auto& info = sample.info;
    const usize frames = audio.frames();
    const bool guard = info.loop && info.loop_end + 1 == frames;
    const usize n = frames + (guard ? 1 : 0);
    std::vector<u8> out(header + n * 2, 0);
    out[0] = kS1000SampleMark;
    out[1] = audio.sample_rate > kS1000HalfRate ? 1 : 0;
    out[2] = info.root_key;
    const auto name = akai_code(sample.name);
    std::copy(name.begin(), name.end(), out.begin() + 3);
    out[15] = 0x80;
    out[16] = info.loop ? 1 : 0;
    out[19] = info.loop ? kS1000LoopInRelease : kS1000NoLoop;
    put_le32(&out[26], static_cast<u32>(n));
    put_le32(&out[34], static_cast<u32>(n - 1));
    if (info.loop) {
        put_le32(&out[38], static_cast<u32>(info.loop_end + 1));
        put_le32(&out[44], static_cast<u32>(info.loop_end + 1 - info.loop_start));
        put_le16(&out[48], kS1000HoldLoop);
    }
    put_le16(&out[136], 0xFFFF);
    put_le16(&out[138], audio.sample_rate);
    u8* p = &out[header];
    for (usize i = 0; i < frames; ++i) {
        put_le16(p + 2 * i, static_cast<u16>(float_to_int(audio.samples[i], 16)));
    }
    if (guard) {
        std::copy_n(p + 2 * info.loop_start, 2, p + 2 * frames);
    }
    return out;
}

}  // namespace

/// Checks the audio, then makes the file of the family.
Result<std::vector<u8>> encode_akai_sample(const PcmAudio& audio, const BankSample& sample, AkaiSampleFamily family) {
    if (auto r = detail::check_sampler_audio(audio, sample.info); !r.ok()) {
        return r.error();
    }
    if (audio.sample_rate > 0xFFFF) {
        return fail(ErrorCode::invalid_argument, "An Akai sample has a rate of at most 65535 Hz");
    }
    if (family == AkaiSampleFamily::s900) {
        return encode_s900(audio, sample);
    }
    return encode_s1000(audio, sample, family == AkaiSampleFamily::s3000 ? kS3000SampleHeader : kS1000SampleHeader);
}

}  // namespace dc::formats
