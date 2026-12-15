// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/formats/sysex.hpp>

namespace dc::formats {
namespace {

/// The start of a SysEx message.
constexpr u8 kStart = 0xF0;
/// The end of a SysEx message.
constexpr u8 kEnd = 0xF7;
/// The manufacturer ID of E-mu Systems.
constexpr u8 kEmu = 0x18;
/// The command of a preset dump.
constexpr u8 kPresetDump = 0x01;
/// The bytes of a preset dump around the parameters: F0h 18h product device 01h number(2) ... checksum F7h.
constexpr usize kPresetFrame = 9;
/// The parameters that hold the name.
constexpr usize kNameParams = 12;

}  // namespace

/// Walks the bytes: each message starts at F0h and ends at F7h, and the data bytes in it are below 80h.
Result<std::vector<SysexMessage>> split_sysex(std::span<const u8> file) {
    std::vector<SysexMessage> out;
    usize i = 0;
    while (i < file.size()) {
        if (file[i] != kStart) {
            return fail(ErrorCode::parse, "Byte " + std::to_string(i) + " is not the start of a SysEx message");
        }
        usize j = i + 1;
        while (j < file.size() && file[j] < 0x80) {
            ++j;
        }
        if (j >= file.size() || file[j] != kEnd) {
            return fail(ErrorCode::parse, "The SysEx message at byte " + std::to_string(i) + " has no end (F7h)");
        }
        SysexMessage m;
        m.offset = i;
        m.size = j + 1 - i;
        if (m.size > 2) {
            m.manufacturer = file[i + 1];
            if (m.manufacturer == 0 && m.size > 4) {
                m.manufacturer = (u32{file[i + 2]} << 8) | file[i + 3];
            }
        }
        out.push_back(m);
        i = j + 1;
    }
    return out;
}

/// Gives the names of the product IDs that the preset library files show.
const char* emu_product_name(u8 product) noexcept {
    switch (product) {
        case 0x04: return "Proteus";
        default: return "";
    }
}

/// Reads each message with the E-mu ID and the preset dump command, and decodes its parameters.
Result<std::vector<EmuPreset>> read_emu_presets(std::span<const u8> file) {
    auto messages = split_sysex(file);
    if (!messages.ok()) {
        return messages.error();
    }
    std::vector<EmuPreset> out;
    for (usize k = 0; k < messages.value().size(); ++k) {
        const auto& m = messages.value()[k];
        const auto bytes = file.subspan(m.offset, m.size);
        if (m.manufacturer != kEmu || m.size < kPresetFrame + 2 || bytes[4] != kPresetDump ||
            (m.size - kPresetFrame) % 2 != 0) {
            continue;
        }
        EmuPreset p;
        p.message = k;
        p.product = bytes[2];
        p.device = bytes[3];
        p.number = u32{bytes[5]} | (u32{bytes[6]} << 7);
        const usize count = (m.size - kPresetFrame) / 2;
        p.params.resize(count);
        u32 sum = 0;
        for (usize i = 0; i < count; ++i) {
            const u8 lo = bytes[7 + 2 * i];
            const u8 hi = bytes[8 + 2 * i];
            p.params[i] = static_cast<u16>(lo | (u32{hi} << 7));
            sum += u32{lo} + hi;
        }
        p.checksum_ok = (sum & 0x7FU) == bytes[m.size - 2];
        for (usize i = 0; i < count && i < kNameParams; ++i) {
            const u16 c = p.params[i];
            p.name.push_back(c >= 0x20 && c < 0x7F ? static_cast<char>(c) : '_');
        }
        while (!p.name.empty() && p.name.back() == ' ') {
            p.name.pop_back();
        }
        out.push_back(std::move(p));
    }
    return out;
}

/// Writes the frame, the 14-bit parameters in two 7-bit bytes each and the checksum.
std::vector<u8> write_emu_preset(const EmuPreset& preset, u32 number, u8 device) {
    std::vector<u8> out;
    out.reserve(kPresetFrame + preset.params.size() * 2);
    out.push_back(kStart);
    out.push_back(kEmu);
    out.push_back(static_cast<u8>(preset.product & 0x7FU));
    out.push_back(static_cast<u8>(device & 0x7FU));
    out.push_back(kPresetDump);
    out.push_back(static_cast<u8>(number & 0x7FU));
    out.push_back(static_cast<u8>((number >> 7) & 0x7FU));
    u32 sum = 0;
    for (const u16 v : preset.params) {
        const u8 lo = static_cast<u8>(v & 0x7FU);
        const u8 hi = static_cast<u8>((v >> 7) & 0x7FU);
        out.push_back(lo);
        out.push_back(hi);
        sum += u32{lo} + hi;
    }
    out.push_back(static_cast<u8>(sum & 0x7FU));
    out.push_back(kEnd);
    return out;
}

}  // namespace dc::formats
