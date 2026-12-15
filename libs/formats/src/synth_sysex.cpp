// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/formats/synth_sysex.hpp>
#include <deckcast/formats/sysex.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace dc::formats {
namespace {

/// The manufacturer ID of Roland.
constexpr u32 kRoland = 0x41;
/// The manufacturer ID of Korg.
constexpr u32 kKorg = 0x42;
/// The manufacturer ID of Yamaha.
constexpr u32 kYamaha = 0x43;
/// The manufacturer ID of E-mu.
constexpr u32 kEmu = 0x18;
/// The ID of universal non-real-time messages.
constexpr u32 kNonRealTime = 0x7E;
/// The data bytes of a Sample Dump Standard data packet.
constexpr usize kPacketData = 120;
/// The bytes of a Sample Dump Standard data packet: F0h 7Eh channel 02h packet data(120) checksum F7h.
constexpr usize kPacketBytes = kPacketData + 7;
/// The bytes of a Sample Dump Standard header: F0h 7Eh channel 01h number(2) bits period(3) length(3) loop start(3)
/// loop end(3) loop type F7h.
constexpr usize kHeaderBytes = 21;

/// Reads a value of 7-bit bytes, the lowest byte first.
u32 lsb7(std::span<const u8> b, usize at, usize count) noexcept {
    u32 v = 0;
    for (usize i = 0; i < count; ++i) {
        v |= u32{b[at + i]} << (7 * i);
    }
    return v;
}

/// Gives the name in a run of bytes, without the spaces at the end. A byte that is not a character is a space.
std::string ascii_name(std::span<const u8> b) {
    std::string out;
    for (const u8 c : b) {
        out.push_back(c >= 0x20 && c < 0x7F ? static_cast<char>(c) : ' ');
    }
    while (!out.empty() && out.back() == ' ') {
        out.pop_back();
    }
    return out;
}

/// Gives the name in the first bytes of a run of 7-bit bytes when they are text: up to `limit` characters, to the
/// first character that is not text or to two spaces, without the spaces at the end. It gives an empty string when
/// the run has fewer than `least` characters of text or no character that is not a space.
std::string text_name(std::span<const u8> b, usize least, usize limit) {
    std::string out;
    for (usize i = 0; i < b.size() && out.size() < limit; ++i) {
        if (b[i] < 0x20 || b[i] > 0x7E || (b[i] == ' ' && !out.empty() && out.back() == ' ')) {
            break;
        }
        out.push_back(static_cast<char>(b[i]));
    }
    if (out.size() < least) {
        return {};
    }
    while (!out.empty() && out.back() == ' ') {
        out.pop_back();
    }
    return out;
}

/// Converts Korg MIDI data to the bytes of the instrument: each group of 8 MIDI bytes holds 7 bytes, and its first
/// MIDI byte holds bit 7 of the next 7 bytes (bit 0 for the first byte). A short last group holds fewer bytes.
std::vector<u8> korg_unpack(std::span<const u8> midi) {
    std::vector<u8> out;
    out.reserve(midi.size() * 7 / 8 + 7);
    for (usize g = 0; g < midi.size(); g += 8) {
        const u8 high = midi[g];
        for (usize i = 1; i < 8 && g + i < midi.size(); ++i) {
            out.push_back(static_cast<u8>(midi[g + i] | (((high >> (i - 1)) & 1U) << 7U)));
        }
    }
    return out;
}

/// Gives "XXh" for a byte.
std::string hex_byte(u32 v) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    return std::string{kHex[(v >> 4U) & 15U], kHex[v & 15U], 'h'};
}

/// Gives the name of a Roland model ID, or "model XXh".
std::string roland_model(std::span<const u8> id) {
    if (id.size() == 1) {
        switch (id[0]) {
            case 0x14: return "D-50";
            case 0x16: return "MT-32 or LA synthesizer";
            case 0x42: return "GS";
            case 0x6A: return "JV-1080 or JV-2080";
            default: break;
        }
    }
    if (id.size() == 2 && id[0] == 0x00) {
        switch (id[1]) {
            case 0x59: return "MC-909";
            case 0x64: return "JUNO-D";
            default: break;
        }
    }
    std::string out = "model ";
    for (const u8 b : id) {
        out += hex_byte(b);
    }
    return out;
}

/// Adds the items of a Yamaha bulk dump: the voices of the formats 00h, 03h, 04h and 09h, or one item for another
/// format.
void yamaha_items(std::span<const u8> m, usize message, std::vector<SysexItem>& out) {
    SysexItem item;
    item.message = message;
    item.maker = "Yamaha";
    item.kind = "bulk dump";
    if (m.size() < 8 || (m[2] & 0xF0U) != 0x00) {
        item.kind = "message";
        out.push_back(std::move(item));
        return;
    }
    const u8 format = m[3];
    // The DX7 sheets give the byte count as two 7-bit bytes ("20 00" for
    // 4096). The TX81Z manual prints it as an 8-bit value ("10 00"). Accept
    // both readings.
    const usize count7 = (usize{m[4]} << 7U) | m[5];
    const usize count8 = (usize{m[4]} << 8U) | m[5];
    const auto data = m.subspan(6, m.size() - 8);
    if (data.size() != count7 && data.size() != count8) {
        item.model = "format " + hex_byte(format);
        item.checksum_ok = false;
        out.push_back(std::move(item));
        return;
    }
    const usize count = data.size();
    u32 sum = m[m.size() - 2];
    for (const u8 b : data) {
        sum += b;
    }
    const bool ok = (sum & 0x7FU) == 0;
    /// Adds one voice with its name.
    const auto voice = [&](const char* model, u32 number, std::span<const u8> name) {
        SysexItem v = item;
        v.model = model;
        v.kind = "voice";
        v.number = number;
        v.name = ascii_name(name);
        v.checksum_ok = ok;
        out.push_back(std::move(v));
    };
    if (format == 0x00 && count == 155) {
        voice("DX7", 0, data.subspan(145, 10));
    } else if (format == 0x09 && count == 4096) {
        for (u32 n = 0; n < 32; ++n) {
            voice("DX7", n, data.subspan(usize{n} * 128 + 118, 10));
        }
    } else if (format == 0x03 && count == 93) {
        voice("DX21, DX27, DX100, TX81Z or DX11", 0, data.subspan(77, 10));
    } else if (format == 0x04 && count == 4096) {
        for (u32 n = 0; n < 32; ++n) {
            voice("DX21, DX27, DX100, TX81Z or DX11", n, data.subspan(usize{n} * 128 + 57, 10));
        }
    } else {
        item.model = "format " + hex_byte(format);
        item.checksum_ok = ok;
        out.push_back(std::move(item));
    }
}

/// Adds the item of a Roland message: a data set (DT1) with its address and checksum, or another command.
void roland_item(std::span<const u8> m, usize message, std::vector<SysexItem>& out) {
    SysexItem item;
    item.message = message;
    item.maker = "Roland";
    item.kind = "message";
    // The model ID is one byte, or more bytes that start with 00h.
    usize at = 3;
    while (at < m.size() && m[at] == 0x00) {
        ++at;
    }
    ++at;
    if (at + 1 >= m.size()) {
        out.push_back(std::move(item));
        return;
    }
    item.model = roland_model(m.subspan(3, at - 3));
    if (m[at] == 0x12) {
        item.kind = "data set";
        const auto body = m.subspan(at + 1, m.size() - at - 2);  // The address, the data and the checksum.
        u32 sum = 0;
        for (const u8 b : body) {
            sum += b;
        }
        item.checksum_ok = (sum & 0x7FU) == 0;
        // The address has 3 bytes for one-byte model IDs and 4 bytes for longer ones.
        const usize address_bytes = at - 3 == 1 && m[3] != 0x6A ? 3 : 4;
        for (usize i = 0; i < address_bytes && i + 1 < body.size(); ++i) {
            item.address = (item.address << 7U) | body[i];
        }
        // A block of a 4-byte address map that starts at xx yy 00 00 and holds 12 characters of text first is the
        // common block of a patch, a performance or a rhythm set: its name is in bytes 0 to 11.
        constexpr usize kRolandName = 12;
        if (address_bytes == 4 && body.size() >= 4 + kRolandName + 1 && (item.address & 0x3FFFU) == 0) {
            const auto data = body.subspan(4, body.size() - 5);
            if (std::all_of(data.begin(), data.begin() + kRolandName,
                            /// Tells if the byte is a character of a Roland name (20h to 7Fh).
                            [](u8 c) { return c >= 0x20; })) {
                item.name = ascii_name(data.first(kRolandName));
            }
        }
    } else if (m[at] == 0x11) {
        item.kind = "data request";
    }
    out.push_back(std::move(item));
}

/// The layout of the program and combination dumps of a Korg model, from its MIDI implementation.
struct KorgModel {
    u8 id;                  ///< The model ID (the byte after 3nh).
    const char* name;       ///< The model name.
    u16 program;            ///< The bytes of one program, or 0 when not known.
    u16 combination;        ///< The bytes of one combination, or 0 when not known or none.
    u8 program_head;        ///< The bytes between the function and the data of a program dump (4Ch).
    u8 current_head;        ///< The bytes between the function and the data of a current program dump (40h).
    u8 combination_head;    ///< The bytes between the function and the data of a combination dump (4Dh).
    u8 current_combi_head;  ///< The bytes between the function and the data of a current combination dump (49h).
    u8 name_bytes;          ///< The bytes of a program or combination name at the start of its data.
};

/// The Korg models with known dump layouts (the MIDI implementation documents of each model).
constexpr std::array<KorgModel, 6> kKorgModels{{
    {0x50, "TRITON", 540, 448, 3, 1, 3, 1, 16},
    {0x63, "TRITON Le", 444, 352, 3, 1, 3, 1, 16},
    {0x5D, "KARMA", 804, 996, 3, 1, 4, 1, 16},
    {0x3B, "Trinity", 433, 388, 4, 1, 4, 1, 16},
    {0x58, "MS2000 or microKORG", 254, 0, 0, 0, 0, 0, 12},
    {0x46, "Z1", 0, 0, 3, 1, 1, 1, 16},
}};

/// Adds the items of a Korg message: the programs or combinations of a dump of a known model (each name from the
/// start of its data, after the conversion from groups of 8 MIDI bytes), else one item with the name that the data
/// starts with.
void korg_items(std::span<const u8> m, usize message, std::vector<SysexItem>& out) {
    SysexItem item;
    item.message = message;
    item.maker = "Korg";
    item.model = "model " + hex_byte(m[3]);
    const u8 function = m[4];
    item.kind = "function " + hex_byte(function);
    const auto* model = std::find_if(kKorgModels.begin(), kKorgModels.end(),
                                     /// Finds the model of the message.
                                     [&](const KorgModel& k) { return k.id == m[3]; });
    if (model == kKorgModels.end()) {
        // A dump of one program or combination starts with its name (10 or 16 characters, by the model).
        constexpr usize kKorgNameMax = 16;
        const auto data = korg_unpack(m.subspan(5, std::min<usize>(m.size() - 6, 24)));
        item.name = text_name(data, 4, kKorgNameMax);
        out.push_back(std::move(item));
        return;
    }
    item.model = model->name;
    const bool program = function == 0x40 || function == 0x4C;
    const bool combination = function == 0x49 || function == 0x4D;
    const usize head = function == 0x4C   ? model->program_head
                       : function == 0x40 ? model->current_head
                       : function == 0x4D ? model->combination_head
                                          : model->current_combi_head;
    if ((!program && !combination) || m.size() < 6 + head) {
        out.push_back(std::move(item));
        return;
    }
    const auto data = korg_unpack(m.subspan(5 + head, m.size() - 6 - head));
    const usize size = program ? model->program : model->combination;
    const usize count = size != 0 && data.size() >= size && data.size() % size == 0 ? data.size() / size : 1;
    item.kind = program ? "program" : "combination";
    for (usize i = 0; i < count; ++i) {
        SysexItem p = item;
        p.number = static_cast<u32>(i);
        p.name = ascii_name(
            std::span<const u8>(data).subspan(i * size, std::min<usize>(model->name_bytes, data.size() - i * size)));
        out.push_back(std::move(p));
    }
}

}  // namespace

/// Gives the names of the manufacturer IDs that sound files use most.
const char* sysex_maker_name(u32 manufacturer) noexcept {
    switch (manufacturer) {
        case 0x01: return "Sequential";
        case 0x04: return "Moog";
        case 0x06: return "Lexicon";
        case 0x07: return "Kurzweil";
        case 0x0F: return "Ensoniq";
        case 0x10: return "Oberheim";
        case 0x18: return "E-mu";
        case 0x1C: return "Eventide";
        case 0x3E: return "Waldorf";
        case 0x40: return "Kawai";
        case 0x41: return "Roland";
        case 0x42: return "Korg";
        case 0x43: return "Yamaha";
        case 0x44: return "Casio";
        case 0x47: return "Akai";
        case 0x7E: return "Universal (non-real-time)";
        case 0x7F: return "Universal (real-time)";
        case 0x00000E: return "Alesis";
        case 0x002029: return "Novation";
        case 0x002033: return "Access";
        default: return "";
    }
}

/// Splits the file and reads each message by its maker.
Result<std::vector<SysexItem>> read_sysex_items(std::span<const u8> file) {
    auto messages = split_sysex(file);
    if (!messages.ok()) {
        return messages.error();
    }
    std::vector<SysexItem> out;
    std::vector<EmuPreset> emu;
    bool emu_read = false;
    for (usize k = 0; k < messages.value().size(); ++k) {
        const auto& msg = messages.value()[k];
        const auto m = file.subspan(msg.offset, msg.size);
        if (msg.manufacturer == kYamaha) {
            yamaha_items(m, k, out);
            continue;
        }
        if (msg.manufacturer == kRoland) {
            roland_item(m, k, out);
            continue;
        }
        SysexItem item;
        item.message = k;
        item.maker = sysex_maker_name(msg.manufacturer);
        if (item.maker.empty()) {
            item.maker = "Maker " + hex_byte(msg.manufacturer);
        }
        item.kind = "message";
        if (msg.manufacturer == kKorg && m.size() >= 6 && (m[2] & 0xF0U) == 0x30) {
            korg_items(m, k, out);
            continue;
        }
        if (msg.manufacturer == kEmu) {
            if (!emu_read) {
                emu = read_emu_presets(file).value();
                emu_read = true;
            }
            const auto found = std::find_if(emu.begin(), emu.end(),
                                            /// Tells if the preset came from this message.
                                            [k](const EmuPreset& p) { return p.message == k; });
            if (found != emu.end()) {
                const char* product = emu_product_name(found->product);
                item.model = *product != '\0' ? product : "product " + hex_byte(found->product);
                item.kind = "preset";
                item.number = found->number;
                item.name = found->name;
                item.checksum_ok = found->checksum_ok;
            }
        } else if (msg.manufacturer == kNonRealTime && m.size() >= 5) {
            if (m[3] == 0x01 && m.size() == kHeaderBytes) {
                item.maker = "MIDI";
                item.model = "Sample Dump Standard";
                item.kind = "sample";
                item.number = lsb7(m, 4, 2);
            } else if (m[3] == 0x02) {
                continue;  // A data packet belongs to the sample before it.
            }
        }
        out.push_back(std::move(item));
    }
    return out;
}

/// Reads each header and puts the data of the packets that follow it into the samples.
Result<std::vector<SdsSample>> read_sds_samples(std::span<const u8> file) {
    auto messages = split_sysex(file);
    if (!messages.ok()) {
        return messages.error();
    }
    std::vector<SdsSample> out;
    std::vector<u32> words;  // The raw words of the current sample.
    usize bytes_per_word = 0;
    /// Ends the current sample: converts its words to float samples.
    const auto finish = [&]() {
        if (out.empty()) {
            return;
        }
        auto& s = out.back();
        s.audio.channels = 1;
        s.audio.sample_rate = s.sample_rate();
        s.audio.source_format = s.bits <= 8    ? SampleFormat::uint8
                                : s.bits <= 16 ? SampleFormat::int16
                                               : SampleFormat::int24;
        s.audio.samples.assign(s.frames, 0.0F);
        const double half = std::ldexp(1.0, static_cast<int>(s.bits) - 1);
        for (usize i = 0; i < s.frames && i < words.size(); ++i) {
            s.audio.samples[i] = static_cast<f32>((static_cast<double>(words[i]) - half) / half);
        }
        words.clear();
    };
    for (const auto& msg : messages.value()) {
        const auto m = file.subspan(msg.offset, msg.size);
        if (msg.manufacturer != kNonRealTime || m.size() < 5) {
            continue;
        }
        if (m[3] == 0x01 && m.size() == kHeaderBytes) {
            finish();
            SdsSample s;
            s.number = lsb7(m, 4, 2);
            s.bits = m[6];
            if (s.bits < 8 || s.bits > 28) {
                return fail(ErrorCode::parse, "A Sample Dump Standard header gives " + std::to_string(s.bits) +
                                                  " bits; 8 to 28 are permitted");
            }
            s.period_ns = lsb7(m, 7, 3);
            s.frames = lsb7(m, 10, 3);
            s.loop_start = lsb7(m, 13, 3);
            s.loop_end = lsb7(m, 16, 3);
            s.loop_type = m[19];
            bytes_per_word = (s.bits + 6) / 7;
            words.reserve(s.frames);
            out.push_back(std::move(s));
        } else if (m[3] == 0x02 && m.size() == kPacketBytes && !out.empty()) {
            auto& s = out.back();
            ++s.packets;
            u8 check = 0;
            for (usize i = 1; i < m.size() - 2; ++i) {
                check = static_cast<u8>(check ^ m[i]);
            }
            if ((check & 0x7FU) != m[m.size() - 2]) {
                ++s.bad_packets;
            }
            const auto data = m.subspan(5, kPacketData);
            for (usize i = 0; i + bytes_per_word <= data.size() && words.size() < s.frames; i += bytes_per_word) {
                u32 v = 0;
                for (usize b = 0; b < bytes_per_word; ++b) {
                    v = (v << 7U) | data[i + b];
                }
                // The value is left-justified in the bytes: drop the unused low bits.
                words.push_back(v >> (bytes_per_word * 7 - s.bits));
            }
        }
    }
    finish();
    return out;
}

/// Writes the header, then the words left-justified in packets of 120 bytes with their checksums.
Result<std::vector<u8>> write_sds_sample(const PcmAudio& audio, u32 bits, u32 number, u8 channel) {
    if (bits < 8 || bits > 28 || audio.channels == 0 || audio.sample_rate == 0) {
        return fail(ErrorCode::invalid_argument, "A Sample Dump Standard dump needs 8 to 28 bits and a sample rate");
    }
    const auto frames = static_cast<u32>(audio.frames());
    if (frames >= (1U << 21U)) {
        return fail(ErrorCode::invalid_argument, "The sample is too long for a Sample Dump Standard dump");
    }
    const u32 period = static_cast<u32>((1000000000ULL + audio.sample_rate / 2) / audio.sample_rate);
    std::vector<u8> out{0xF0,
                        0x7E,
                        static_cast<u8>(channel & 0x7FU),
                        0x01,
                        static_cast<u8>(number & 0x7FU),
                        static_cast<u8>((number >> 7U) & 0x7FU),
                        static_cast<u8>(bits)};
    /// Writes a value as three 7-bit bytes, the lowest first.
    const auto put21 = [&out](u32 v) {
        for (u32 i = 0; i < 3; ++i) {
            out.push_back(static_cast<u8>((v >> (7 * i)) & 0x7FU));
        }
    };
    put21(period);
    put21(frames);
    put21(0);
    put21(frames == 0 ? 0 : frames - 1);
    out.push_back(0x7F);
    out.push_back(0xF7);
    const usize per_word = (bits + 6) / 7;
    const double half = std::ldexp(1.0, static_cast<int>(bits) - 1);
    std::vector<u8> stream;
    for (u32 i = 0; i < frames; ++i) {
        const double x = std::clamp(static_cast<double>(audio.samples[usize{i} * audio.channels]), -1.0, 1.0);
        const auto word =
            static_cast<u32>(std::clamp(std::lround(x * half + half), 0L, static_cast<long>(2 * half - 1)));
        const u32 shifted = word << (per_word * 7 - bits);
        for (usize b = per_word; b-- > 0;) {
            stream.push_back(static_cast<u8>((shifted >> (7 * b)) & 0x7FU));
        }
    }
    for (usize at = 0, packet = 0; at < stream.size(); at += kPacketData, ++packet) {
        const usize start = out.size();
        out.push_back(0xF0);
        out.push_back(0x7E);
        out.push_back(static_cast<u8>(channel & 0x7FU));
        out.push_back(0x02);
        out.push_back(static_cast<u8>(packet & 0x7FU));
        for (usize i = 0; i < kPacketData; ++i) {
            out.push_back(at + i < stream.size() ? stream[at + i] : u8{0});
        }
        u8 check = 0;
        for (usize i = start + 1; i < out.size(); ++i) {
            check = static_cast<u8>(check ^ out[i]);
        }
        out.push_back(static_cast<u8>(check & 0x7FU));
        out.push_back(0xF7);
    }
    return out;
}

}  // namespace dc::formats
