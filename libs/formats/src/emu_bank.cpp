// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/formats/emu_bank.hpp>

#include <cstring>

namespace dc::formats {
namespace {

/// The bytes of a TOC entry.
constexpr usize kTocEntry = 32;
/// The bytes of the FORM header and the TOC chunk header: "FORM", size, "E4B0", "TOC1", size.
constexpr usize kHead = 20;
/// The bytes of an "E3S1" chunk before the sample data: the number, the name and the fields.
constexpr usize kSampleHeader = 92;
/// The offset of the first offset field in the chunk data (after the number, the name and one unknown field).
constexpr usize kSampleFields = 22;

/// Reads a 16-bit big-endian value.
u32 be16(const u8* p) {
    return (u32{p[0]} << 8U) | p[1];
}

/// Reads a 32-bit big-endian value.
u32 be32(const u8* p) {
    return (u32{p[0]} << 24U) | (u32{p[1]} << 16U) | (u32{p[2]} << 8U) | p[3];
}

/// Reads a 32-bit little-endian value.
u32 le32(const u8* p) {
    return u32{p[0]} | (u32{p[1]} << 8U) | (u32{p[2]} << 16U) | (u32{p[3]} << 24U);
}

/// Gives the name of a 16-byte field: it ends at the first byte that is not printable ASCII, and the spaces at the
/// end are removed.
std::string field_name(const u8* p) {
    std::string out;
    for (usize i = 0; i < 16 && p[i] >= 0x20 && p[i] < 0x7F; ++i) {
        out.push_back(static_cast<char>(p[i]));
    }
    while (!out.empty() && out.back() == ' ') {
        out.pop_back();
    }
    return out;
}

/// The byte offsets of the channels of a sample, from the start of the chunk data.
struct Layout {
    u32 start[2]{};       // The first sample of each channel.
    u32 end[2]{};         // The last sample of each channel.
    u32 loop_start[2]{};  // The loop start of each channel.
    u32 loop_end[2]{};    // The loop end of each channel.
    u32 rate{0};
    u32 flags{0};
    u16 channels{1};
};

/// Checks that the chunk of a sample item is in the bytes, and reads its fields.
Result<Layout> sample_layout(std::span<const u8> bytes, const EmuBankItem& item) {
    if (item.type != "E3S1") {
        return fail(ErrorCode::invalid_argument, "The item is not a sample");
    }
    if (item.size < kSampleHeader || item.offset + 8 + u64{item.size} > bytes.size()) {
        return fail(ErrorCode::parse, "The sample " + item.name + " is not in the bytes");
    }
    const u8* p = bytes.data() + item.offset + 8;
    Layout l;
    l.start[0] = le32(p + kSampleFields);
    l.start[1] = le32(p + kSampleFields + 4);
    l.end[0] = le32(p + kSampleFields + 8);
    l.end[1] = le32(p + kSampleFields + 12);
    l.loop_start[0] = le32(p + kSampleFields + 16);
    l.loop_start[1] = le32(p + kSampleFields + 20);
    l.loop_end[0] = le32(p + kSampleFields + 24);
    l.loop_end[1] = le32(p + kSampleFields + 28);
    l.rate = le32(p + kSampleFields + 32);
    l.flags = u32{p[kSampleFields + 36]} | (u32{p[kSampleFields + 37]} << 8U);
    /// Tells if a channel is whole 16-bit samples inside the chunk data after the header.
    const auto channel_ok = [&](u32 start, u32 end) {
        return start >= kSampleHeader && end >= start && (end - start) % 2 == 0 && u64{end} + 2 <= item.size;
    };
    if (!channel_ok(l.start[0], l.end[0]) || l.rate == 0) {
        return fail(ErrorCode::parse, "The sample " + item.name + " has bad offsets");
    }
    if (l.start[1] != 0 || l.end[1] != 0) {
        if (!channel_ok(l.start[1], l.end[1]) || l.end[1] - l.start[1] != l.end[0] - l.start[0]) {
            return fail(ErrorCode::parse, "The sample " + item.name + " has bad offsets for the right channel");
        }
        l.channels = 2;
    }
    return l;
}

}  // namespace

/// Checks the FORM and TOC headers, then reads each TOC entry.
Result<EmuBank> read_emu_bank(std::span<const u8> bytes) {
    if (bytes.size() < kHead || std::memcmp(bytes.data(), "FORM", 4) != 0 ||
        std::memcmp(bytes.data() + 8, "E4B0", 4) != 0 || std::memcmp(bytes.data() + 12, "TOC1", 4) != 0) {
        return fail(ErrorCode::parse, "The file is not an E-mu E4 bank");
    }
    EmuBank bank;
    bank.form_size = u64{be32(bytes.data() + 4)} + 8;
    const u32 toc = be32(bytes.data() + 16);
    if (toc % kTocEntry != 0 || kHead + u64{toc} > bank.form_size) {
        return fail(ErrorCode::parse, "The TOC of the E4 bank is damaged");
    }
    if (kHead + u64{toc} > bytes.size()) {
        return fail(ErrorCode::parse, "The TOC of the E4 bank is not in the bytes");
    }
    for (usize i = 0; i < toc / kTocEntry; ++i) {
        const u8* e = bytes.data() + kHead + i * kTocEntry;
        EmuBankItem item;
        for (usize k = 0; k < 4; ++k) {
            if (e[k] < 0x20 || e[k] >= 0x7F) {
                return fail(ErrorCode::parse, "The TOC of the E4 bank has a bad chunk type");
            }
            item.type.push_back(static_cast<char>(e[k]));
        }
        item.size = be32(e + 4);
        item.offset = be32(e + 8);
        item.number = be16(e + 12);
        item.name = field_name(e + 14);
        if (item.offset < kHead + u64{toc} || item.offset + 8 + u64{item.size} > bank.form_size) {
            return fail(ErrorCode::parse, "The TOC entry of " + item.name + " points outside the bank");
        }
        // A chunk in the bytes must start with its type.
        if (item.offset + 4 <= bytes.size() && std::memcmp(bytes.data() + item.offset, e, 4) != 0) {
            return fail(ErrorCode::parse, "The chunk of " + item.name + " does not have the type of its TOC entry");
        }
        bank.items.push_back(std::move(item));
    }
    return bank;
}

/// Reads the fields and gives the frames and the loop in frames.
Result<EmuSampleInfo> emu_sample_info(std::span<const u8> bytes, const EmuBankItem& item) {
    auto l = sample_layout(bytes, item);
    if (!l.ok()) {
        return l.error();
    }
    const auto& v = l.value();
    EmuSampleInfo info;
    info.sample_rate = v.rate;
    info.channels = v.channels;
    info.frames = (v.end[0] - v.start[0]) / 2 + 1;
    info.loop = (v.flags & 1U) != 0;
    if (v.loop_start[0] >= v.start[0] && v.loop_end[0] >= v.loop_start[0] && v.loop_end[0] <= v.end[0]) {
        info.loop_start = (v.loop_start[0] - v.start[0]) / 2;
        info.loop_end = (v.loop_end[0] - v.start[0]) / 2;
    } else {
        info.loop = false;
    }
    return info;
}

/// Reads the left channel and the right channel and interleaves them.
Result<PcmAudio> decode_emu_sample(std::span<const u8> bytes, const EmuBankItem& item) {
    auto l = sample_layout(bytes, item);
    if (!l.ok()) {
        return l.error();
    }
    const auto& v = l.value();
    const u8* p = bytes.data() + item.offset + 8;
    const usize frames = (v.end[0] - v.start[0]) / 2 + 1;
    PcmAudio audio;
    audio.sample_rate = v.rate;
    audio.channels = v.channels;
    audio.source_format = SampleFormat::int16;
    audio.samples.resize(frames * v.channels);
    for (u16 c = 0; c < v.channels; ++c) {
        const u8* s = p + v.start[c];
        for (usize i = 0; i < frames; ++i) {
            const auto value = static_cast<s16>(static_cast<u16>(s[2 * i] | (u32{s[2 * i + 1]} << 8U)));
            audio.samples[i * v.channels + c] = int_to_float(value, 16);
        }
    }
    return audio;
}

}  // namespace dc::formats
