// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/formats/akai_sample.hpp"

#include <algorithm>
#include <string_view>

namespace dc::formats {
namespace {

/// The characters of the S1000 code, from code 0.
constexpr std::string_view kAkaiCode = "0123456789 ABCDEFGHIJKLMNOPQRSTUVWXYZ#+-.";
/// The S1000 type byte of a sample.
constexpr u8 kS1000SampleMark = 3;

/// Reads a 16-bit value, least significant byte first.
u32 le16(const std::vector<u8>& d, usize at) noexcept {
    return d[at] | (u32{d[at + 1]} << 8U);
}

/// Reads a 32-bit value, least significant byte first.
u32 le32(const std::vector<u8>& d, usize at) noexcept {
    return le16(d, at) | (le16(d, at + 2) << 16U);
}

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
    std::string name;
    for (usize i = 3; i < 15; ++i) {
        name += d[i] < kAkaiCode.size() ? kAkaiCode[d[i]] : '_';
    }
    return trimmed(name);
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
        s.root_key_ = static_cast<u8>(std::min<u32>(127, le16(data, 0x16) / 16));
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
        s.root_key_ = std::min<u8>(127, data[2]);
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

}  // namespace dc::formats
