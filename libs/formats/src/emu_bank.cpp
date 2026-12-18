// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/formats/emu_bank.hpp>

#include <cstring>

namespace dc::formats {
namespace {

/// The bytes of a TOC entry of an E4 bank ("TOC1").
constexpr usize kTocEntry = 32;
/// The bytes of a TOC entry of an Emulator X bank ("TOC2"): the type, the size, the offset, the number and a name of
/// 32 UTF-16 characters.
constexpr usize kTocEntry2 = 78;
/// The bytes of an "E5S1" chunk before the first offset field: the number, 4 unknown bytes, the name (64 bytes) and
/// 4 unknown bytes.
constexpr usize kSampleFields2 = 74;
/// The bytes of the fields of an "E5S1" chunk: 10 values of 32 bits and 4 flag bytes.
constexpr usize kSampleFieldBytes2 = 44;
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

/// Gives the name of a field of 32 UTF-16LE characters as UTF-8: it ends at the first NUL, and the spaces at the end
/// are removed. A surrogate pair gives one character; a lone surrogate gives U+FFFD.
std::string utf16_name(const u8* p) {
    std::string out;
    /// Appends a code point as UTF-8.
    const auto put = [&out](u32 c) {
        if (c < 0x80) {
            out.push_back(static_cast<char>(c));
        } else if (c < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (c >> 6)));
            out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        } else if (c < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (c >> 12)));
            out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (c >> 18)));
            out.push_back(static_cast<char>(0x80 | ((c >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        }
    };
    for (usize i = 0; i < 32; ++i) {
        const u32 c = u32{p[2 * i]} | (u32{p[2 * i + 1]} << 8U);
        if (c == 0) {
            break;
        }
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < 32) {
            const u32 low = u32{p[2 * i + 2]} | (u32{p[2 * i + 3]} << 8U);
            if (low >= 0xDC00 && low < 0xE000) {
                put(0x10000 + ((c - 0xD800) << 10U) + (low - 0xDC00));
                ++i;
                continue;
            }
        }
        put(c >= 0xD800 && c < 0xE000 ? 0xFFFD : c);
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

/// Reads the fields of an Emulator X sample ("E5S1"). The channel byte is 1 for mono and 3 for stereo; bit 0 of the
/// byte after the rate field and two more bytes is the loop. A mono sample has other values in its right channel
/// fields, which are not used.
Result<Layout> sample_layout_x(std::span<const u8> bytes, const EmuBankItem& item) {
    if (item.size < kSampleFields2 + kSampleFieldBytes2 || item.offset + 8 + u64{item.size} > bytes.size()) {
        return fail(ErrorCode::parse, "The sample " + item.name + " is not in the bytes");
    }
    const u8* p = bytes.data() + item.offset + 8 + kSampleFields2;
    Layout l;
    for (usize c = 0; c < 2; ++c) {
        l.start[c] = le32(p + 4 * c);
        l.end[c] = le32(p + 8 + 4 * c);
        l.loop_start[c] = le32(p + 16 + 4 * c);
        l.loop_end[c] = le32(p + 24 + 4 * c);
    }
    l.rate = le32(p + 32);
    l.flags = p[38] & 1U;
    const u8 channel_bits = p[42];
    constexpr u32 kFirst = kSampleFields2 + kSampleFieldBytes2;
    /// Tells if a channel is whole 16-bit samples inside the chunk data after the fields.
    const auto channel_ok = [&](u32 start, u32 end) {
        return start >= kFirst && end >= start && (end - start) % 2 == 0 && u64{end} + 2 <= item.size;
    };
    if (!channel_ok(l.start[0], l.end[0]) || l.rate == 0 || (channel_bits != 1 && channel_bits != 3)) {
        return fail(ErrorCode::parse, "The sample " + item.name + " has bad offsets");
    }
    if (channel_bits == 3) {
        if (!channel_ok(l.start[1], l.end[1]) || l.end[1] - l.start[1] != l.end[0] - l.start[0]) {
            return fail(ErrorCode::parse, "The sample " + item.name + " has bad offsets for the right channel");
        }
        l.channels = 2;
    }
    return l;
}

/// Checks that the chunk of a sample item is in the bytes, and reads its fields.
Result<Layout> sample_layout(std::span<const u8> bytes, const EmuBankItem& item) {
    if (item.type == "E5S1") {
        return sample_layout_x(bytes, item);
    }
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
    const bool e4 = bytes.size() >= kHead && std::memcmp(bytes.data() + 8, "E4B0", 4) == 0 &&
                    std::memcmp(bytes.data() + 12, "TOC1", 4) == 0;
    const bool x = bytes.size() >= kHead && std::memcmp(bytes.data() + 8, "E5B0", 4) == 0 &&
                   std::memcmp(bytes.data() + 12, "TOC2", 4) == 0;
    if ((!e4 && !x) || std::memcmp(bytes.data(), "FORM", 4) != 0) {
        return fail(ErrorCode::parse, "The file is not an E-mu E4 or Emulator X bank");
    }
    EmuBank bank;
    bank.emulator_x = x;
    bank.form_size = u64{be32(bytes.data() + 4)} + 8;
    const usize entry = x ? kTocEntry2 : kTocEntry;
    const u32 toc = be32(bytes.data() + 16);
    if (toc % entry != 0 || kHead + u64{toc} > bank.form_size) {
        return fail(ErrorCode::parse, "The TOC of the bank is damaged");
    }
    if (kHead + u64{toc} > bytes.size()) {
        return fail(ErrorCode::parse, "The TOC of the bank is not in the bytes");
    }
    for (usize i = 0; i < toc / entry; ++i) {
        const u8* e = bytes.data() + kHead + i * entry;
        EmuBankItem item;
        for (usize k = 0; k < 4; ++k) {
            if (e[k] < 0x20 || e[k] >= 0x7F) {
                return fail(ErrorCode::parse, "The TOC of the bank has a bad chunk type");
            }
            item.type.push_back(static_cast<char>(e[k]));
        }
        // The size in a TOC2 entry is 2 bytes less than the size of its chunk.
        item.size = be32(e + 4) + (x ? 2U : 0U);
        item.offset = be32(e + 8);
        item.number = be16(e + 12);
        item.name = x ? utf16_name(e + 14) : field_name(e + 14);
        if (item.offset < kHead + u64{toc} || item.offset + 8 + u64{item.size} > bank.form_size) {
            return fail(ErrorCode::parse, "The TOC entry of " + item.name + " points outside the bank");
        }
        // A chunk in the bytes must start with its type and, in an Emulator X bank, have the size of its entry.
        if (item.offset + 4 <= bytes.size() && std::memcmp(bytes.data() + item.offset, e, 4) != 0) {
            return fail(ErrorCode::parse, "The chunk of " + item.name + " does not have the type of its TOC entry");
        }
        if (x && item.offset + 8 <= bytes.size() && be32(bytes.data() + item.offset + 4) != item.size) {
            return fail(ErrorCode::parse, "The chunk of " + item.name + " does not have the size of its TOC entry");
        }
        bank.items.push_back(std::move(item));
    }
    return bank;
}

/// Compares the type with the preset, sample and sample link types of both kinds of bank.
EmuItemKind emu_item_kind(std::string_view type) noexcept {
    if (type == "E4P1" || type == "E5P1") {
        return EmuItemKind::preset;
    }
    if (type == "E3S1" || type == "E5S1") {
        return EmuItemKind::sample;
    }
    if (type == "E5SL") {
        return EmuItemKind::sample_link;
    }
    return EmuItemKind::other;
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

/// Names the kind of the file.
std::string EmuSampleBank::format_name() const {
    return bank_.emulator_x ? "E-mu Emulator X file" : "E-mu E4 bank";
}

/// Decodes the sample item at the index.
Result<PcmAudio> EmuSampleBank::decode(usize index) const {
    if (index >= items_.size()) {
        return fail(ErrorCode::invalid_argument, "No sample has this index");
    }
    return decode_emu_sample(bytes_, bank_.items[items_[index]]);
}

/// Reads the TOC and the facts of each sample item.
Result<EmuSampleBank> open_emu_sample_bank(std::vector<u8> bytes) {
    auto toc = read_emu_bank(bytes);
    if (!toc.ok()) {
        return toc.error();
    }
    EmuSampleBank out;
    out.bank_ = std::move(toc.value());
    for (usize i = 0; i < out.bank_.items.size(); ++i) {
        const auto& item = out.bank_.items[i];
        if (emu_item_kind(item.type) != EmuItemKind::sample) {
            continue;
        }
        auto info = emu_sample_info(bytes, item);
        if (!info.ok()) {
            continue;
        }
        out.items_.push_back(i);
        out.samples_.push_back(BankSample{item.number, item.name, info.value()});
    }
    out.bytes_ = std::move(bytes);
    return out;
}

}  // namespace dc::formats
