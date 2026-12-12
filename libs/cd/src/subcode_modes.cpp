// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// CD+EG and CD+MIDI. Written from the clean-room description dub/clean-room/cd-subcode-modes.md
// (IEC 60908 clauses 23 and 24), without the source code of other readers.

#include <deckcast/cd/cdg.hpp>
#include <deckcast/cd/subcode_modes.hpp>

#include <algorithm>

namespace dc::cd {
namespace {

/// The item 1 (CD+G) instructions.
enum : u8 {
    preset_memory = 1,
    preset_border = 2,
    write_font = 6,
    scroll_preset = 20,
    scroll_copy = 24,
    load_clut_low = 30,
    load_clut_high = 31,
    xor_font = 38,
};

/// The item 2 (CD+EG) instructions.
enum : u8 {
    memory_control = 3,
    write_font2 = 6,
    xor_font2 = 14,
    load_clut_first = 16,
    load_clut_last = 47,
    load_low_bits_first = 48,
    load_low_bits_last = 63,
};

/// The bytes of one memory.
constexpr usize plane_bytes = cdg_width * cdg_height;

/// Gives a 6-bit value for 8-bit output.
constexpr u8 expand6(u8 v) noexcept {
    return static_cast<u8>((v << 2U) | (v >> 4U));
}

/// Gives a 4-bit value for 8-bit output.
constexpr u8 expand4(u8 v) noexcept {
    return static_cast<u8>(v * 17U);
}

/// Appends a variable-length quantity of a Standard MIDI File.
void put_vlq(std::vector<u8>& out, u64 value) {
    std::array<u8, 10> bytes{};
    usize n = 0;
    bytes[n++] = static_cast<u8>(value & 0x7FU);
    value >>= 7U;
    while (value != 0) {
        bytes[n++] = static_cast<u8>(0x80U | (value & 0x7FU));
        value >>= 7U;
    }
    while (n > 0) {
        out.push_back(bytes[--n]);
    }
}

/// Appends a 32-bit big-endian value.
void put_u32(std::vector<u8>& out, u32 value) {
    out.push_back(static_cast<u8>(value >> 24U));
    out.push_back(static_cast<u8>(value >> 16U));
    out.push_back(static_cast<u8>(value >> 8U));
    out.push_back(static_cast<u8>(value));
}

/// Gives the number of data bytes of a channel message status.
constexpr usize channel_data_bytes(u8 status) noexcept {
    const u8 kind = static_cast<u8>(status & 0xF0U);
    return (kind == 0xC0U || kind == 0xD0U) ? 1 : 2;
}

/// Gives the number of data bytes of a system common status (F1 to F6).
constexpr usize common_data_bytes(u8 status) noexcept {
    switch (status) {
        case 0xF1:
        case 0xF3: return 1;
        case 0xF2: return 2;
        default: return 0;
    }
}

/// Makes the events of a Standard MIDI File track from a MIDI byte stream.
class SmfTrack {
public:
    /// Adds one byte of the stream, with its pack.
    void add(u64 pack, u8 value) {
        if (value >= 0xF8U) {
            return;  // A real-time byte: it can be anywhere and has no event in the file.
        }
        if (value >= 0x80U) {
            status(pack, value);
            return;
        }
        if (in_sysex_) {
            sysex_.push_back(value);
            return;
        }
        if (status_ == 0) {
            return;  // A data byte with no status: drop it.
        }
        data_[have_++] = value;
        if (have_ < need_) {
            return;
        }
        if (status_ < 0xF0U) {
            event(pack);
            events_.push_back(status_);
            events_.insert(events_.end(), data_.begin(), data_.begin() + static_cast<std::ptrdiff_t>(need_));
        } else {
            status_ = 0;  // A system common message ends: no event, and no running status.
        }
        have_ = 0;
    }

    /// Gives the track data, with the End of Track event at length_packs or later.
    std::vector<u8> finish(u64 length_packs) {
        if (in_sysex_) {
            end_sysex(last_);
        }
        event(std::max(length_packs, time_));
        events_.insert(events_.end(), {0xFF, 0x2F, 0x00});
        return std::move(events_);
    }

private:
    /// Handles a status byte (0x80 to 0xF7).
    void status(u64 pack, u8 value) {
        if (in_sysex_) {
            end_sysex(value == 0xF7U ? pack : last_);
            if (value == 0xF7U) {
                return;
            }
        }
        have_ = 0;
        if (value == 0xF0U) {
            in_sysex_ = true;
            sysex_.clear();
            status_ = 0;
        } else if (value < 0xF0U) {
            status_ = value;
            need_ = channel_data_bytes(value);
        } else {
            need_ = common_data_bytes(value);
            status_ = need_ == 0 ? 0 : value;
        }
        last_ = pack;
    }

    /// Writes the SysEx that is open as an F0 event at a pack, with the closing F7.
    void end_sysex(u64 pack) {
        event(pack);
        events_.push_back(0xF0);
        put_vlq(events_, sysex_.size() + 1);
        events_.insert(events_.end(), sysex_.begin(), sysex_.end());
        events_.push_back(0xF7);
        in_sysex_ = false;
        sysex_.clear();
    }

    /// Writes the delta time of an event at a pack.
    void event(u64 pack) {
        pack = std::max(pack, time_);
        put_vlq(events_, pack - time_);
        time_ = pack;
    }

    std::vector<u8> events_;    ///< The track events.
    std::vector<u8> sysex_;     ///< The data of the SysEx that is open.
    std::array<u8, 2> data_{};  ///< The data bytes of the message that is open.
    u64 time_{0};               ///< The time of the last event, in packs.
    u64 last_{0};               ///< The pack of the last status byte.
    usize need_{0};             ///< The data bytes that the message needs.
    usize have_{0};             ///< The data bytes that the message has.
    u8 status_{0};              ///< The status in force, or 0.
    bool in_sysex_{false};      ///< A SysEx is open.
};

}  // namespace

/// Checks the parity of each pack, counts the good packs by symbol 0, and sets the kinds.
SubcodeScan scan_subcode(std::span<const u8> packs, usize min_packs) {
    SubcodeScan scan;
    scan.packs = packs.size() / cdg_pack_bytes;
    for (usize p = 0; p < scan.packs; ++p) {
        const auto pack = packs.subspan(p * cdg_pack_bytes, cdg_pack_bytes);
        if (!cdg_parity_ok(pack)) {
            scan.bad.push_back(p);
            continue;
        }
        ++scan.good[pack[0] & 0x3FU];
    }
    scan.bad_packs = scan.bad.size();
    const usize need = std::max<usize>(min_packs, 1);
    scan.cdeg = scan.good[cdeg_command] >= need;
    scan.cdg = !scan.cdeg && scan.good[cdg_command] >= need;
    scan.midi = scan.good[cdmidi_command] >= need;
    return scan;
}

/// Names the kinds of a scan.
const char* subcode_kind(const SubcodeScan& scan) noexcept {
    if (scan.cdeg) {
        return scan.midi ? "CD+EG and CD+MIDI" : "CD+EG";
    }
    if (scan.cdg) {
        return scan.midi ? "CD+G and CD+MIDI" : "CD+G";
    }
    return scan.midi ? "CD+MIDI" : "";
}

/// Unpacks the MIDI bytes of a pack: 3 bytes in each 4 symbols, bit 5 of symbol 4 first.
usize midi_pack_bytes(std::span<const u8> pack, std::span<u8, midi_pack_max_bytes> out) noexcept {
    if (pack.size() < cdg_pack_bytes) {
        return 0;
    }
    const usize count = std::min<usize>(pack[1] & 0x0FU, midi_pack_max_bytes);
    // Symbols 4 to 19 are one stream of 96 bits, bit 5 of symbol 4 first: 3 bytes in 4 symbols.
    for (usize i = 0; i < count; i += 3) {
        const usize s = 4 + i / 3 * 4;
        const u32 bits = (u32{pack[s] & 0x3FU} << 18U) | (u32{pack[s + 1] & 0x3FU} << 12U) |
                         (u32{pack[s + 2] & 0x3FU} << 6U) | u32{pack[s + 3] & 0x3FU};
        out[i] = static_cast<u8>(bits >> 16U);
        if (i + 1 < count) {
            out[i + 1] = static_cast<u8>(bits >> 8U);
        }
        if (i + 2 < count) {
            out[i + 2] = static_cast<u8>(bits);
        }
    }
    return count;
}

/// Packs up to 12 MIDI bytes into a pack, and adds the parity.
void make_midi_pack(std::span<const u8> bytes, std::span<u8> pack) noexcept {
    if (pack.size() < cdg_pack_bytes) {
        return;
    }
    const usize count = std::min(bytes.size(), midi_pack_max_bytes);
    std::fill_n(pack.begin(), cdg_pack_bytes, u8{0});
    pack[0] = cdmidi_command;
    pack[1] = static_cast<u8>(count);
    for (usize i = 0; i < count; i += 3) {
        u32 bits = u32{bytes[i]} << 16U;
        if (i + 1 < count) {
            bits |= u32{bytes[i + 1]} << 8U;
        }
        if (i + 2 < count) {
            bits |= u32{bytes[i + 2]};
        }
        const usize s = 4 + i / 3 * 4;
        pack[s] = static_cast<u8>((bits >> 18U) & 0x3FU);
        pack[s + 1] = static_cast<u8>((bits >> 12U) & 0x3FU);
        pack[s + 2] = static_cast<u8>((bits >> 6U) & 0x3FU);
        pack[s + 3] = static_cast<u8>(bits & 0x3FU);
    }
    cdg_add_parity(pack.first(cdg_pack_bytes));
}

/// Collects the bytes of the good MIDI packs, and the indices of the bad MIDI packs.
std::vector<MidiByte> extract_midi(std::span<const u8> packs, std::vector<usize>* bad) {
    std::vector<MidiByte> out;
    std::array<u8, midi_pack_max_bytes> bytes{};
    const usize count = packs.size() / cdg_pack_bytes;
    for (usize p = 0; p < count; ++p) {
        const auto pack = packs.subspan(p * cdg_pack_bytes, cdg_pack_bytes);
        if ((pack[0] & 0x3FU) != cdmidi_command) {
            continue;
        }
        if (!cdg_parity_ok(pack)) {
            if (bad != nullptr) {
                bad->push_back(p);
            }
            continue;
        }
        const usize n = midi_pack_bytes(pack, bytes);
        for (usize i = 0; i < n; ++i) {
            out.push_back({p, bytes[i]});
        }
    }
    return out;
}

/// Parses the stream into events, and writes the header, the tempo, the events and the End of Track.
std::vector<u8> midi_to_smf(std::span<const MidiByte> bytes, u64 length_packs) {
    SmfTrack track;
    for (const auto& b : bytes) {
        track.add(b.pack, b.value);
    }
    std::vector<u8> events;
    events.insert(events.end(), {0x00, 0xFF, 0x51, 0x03, 0x0F, 0x42, 0x40});  // 1 000 000 us for each quarter.
    const auto rest = track.finish(length_packs);
    events.insert(events.end(), rest.begin(), rest.end());

    std::vector<u8> file{'M', 'T', 'h', 'd'};
    put_u32(file, 6);
    file.insert(file.end(), {0x00, 0x00, 0x00, 0x01});  // Format 0, one track.
    file.push_back(static_cast<u8>(subcode_packs_per_second >> 8U));
    file.push_back(static_cast<u8>(subcode_packs_per_second & 0xFFU));
    file.insert(file.end(), {'M', 'T', 'r', 'k'});
    put_u32(file, static_cast<u32>(events.size()));
    file.insert(file.end(), events.begin(), events.end());
    return file;
}

/// Puts each byte in the first pack at or after its own pack that has room in the pack and the window.
std::vector<u8> pack_midi(std::span<const MidiByte> bytes, u64 length_packs, usize window_limit) {
    window_limit = std::clamp<usize>(window_limit, 1, midi_window_max_bytes);
    std::vector<u8> packs(static_cast<usize>(length_packs) * cdg_pack_bytes, 0);
    std::array<usize, midi_window_packs> recent{};  // The bytes of the last 12 packs, by pack % 12.
    usize window = 0;                               // The sum of recent.
    usize next = 0;
    std::array<u8, midi_pack_max_bytes> chunk{};
    for (u64 p = 0; next < bytes.size() || p < length_packs; ++p) {
        const usize slot = static_cast<usize>(p % midi_window_packs);
        window -= recent[slot];
        recent[slot] = 0;
        const usize room = std::min(midi_pack_max_bytes, window_limit - window);
        usize n = 0;
        while (n < room && next < bytes.size() && bytes[next].pack <= p) {
            chunk[n++] = bytes[next++].value;
        }
        if ((p + 1) * cdg_pack_bytes > packs.size()) {
            packs.resize(static_cast<usize>(p + 1) * cdg_pack_bytes, 0);
        }
        if (n > 0) {
            make_midi_pack(std::span(chunk).first(n),
                           std::span(packs).subspan(static_cast<usize>(p) * cdg_pack_bytes, cdg_pack_bytes));
        }
        recent[slot] = n;
        window += n;
    }
    return packs;
}

/// Slides a window of 12 packs over the good MIDI packs and keeps the largest byte count.
usize midi_window_peak(std::span<const u8> packs) noexcept {
    const usize count = packs.size() / cdg_pack_bytes;
    std::array<usize, midi_window_packs> recent{};
    usize window = 0;
    usize peak = 0;
    for (usize p = 0; p < count; ++p) {
        const auto pack = packs.subspan(p * cdg_pack_bytes, cdg_pack_bytes);
        const usize slot = p % midi_window_packs;
        window -= recent[slot];
        recent[slot] = 0;
        if ((pack[0] & 0x3FU) == cdmidi_command && cdg_parity_ok(pack)) {
            recent[slot] = std::min<usize>(pack[1] & 0x0FU, midi_pack_max_bytes);
        }
        window += recent[slot];
        peak = std::max(peak, window);
    }
    return peak;
}

/// Makes the memories and sets the start state.
CdgScreen::CdgScreen() {
    reset();
}

/// Clears the memories, the borders, the tables and the offsets, and sets DM 1 and WM 1.
void CdgScreen::reset() {
    for (auto& plane : planes_) {
        plane.assign(plane_bytes, 0);
    }
    borders_ = {};
    clut16_ = {};
    clut256_ = {};
    pending256_ = {};
    offsets_ = {};
    dm_ = 1;  // Show and change the primary memory, as a CD+G player does.
    wm_ = 1;
}

/// Sends a CD+G pack to item1() and a CD+EG pack to item2().
void CdgScreen::apply(std::span<const u8> pack) noexcept {
    if (pack.size() < cdg_pack_bytes) {
        return;
    }
    const u8 command = static_cast<u8>(pack[0] & 0x3FU);
    if (command == cdg_command) {
        item1(pack);
    } else if (command == cdeg_command) {
        item2(pack);
    }
}

/// Applies the graphics packs with good parity, in order, and counts the bad graphics packs.
usize CdgScreen::apply_all(std::span<const u8> packs) noexcept {
    usize skipped = 0;
    const usize count = packs.size() / cdg_pack_bytes;
    for (usize p = 0; p < count; ++p) {
        const auto pack = packs.subspan(p * cdg_pack_bytes, cdg_pack_bytes);
        const u8 command = static_cast<u8>(pack[0] & 0x3FU);
        if (command != cdg_command && command != cdeg_command) {
            continue;
        }
        if (!cdg_parity_ok(pack)) {
            ++skipped;
            continue;
        }
        apply(pack);
    }
    return skipped;
}

/// Applies a CD+G instruction to the memories and tables that the state and WM select.
void CdgScreen::item1(std::span<const u8> pack) noexcept {
    const u8 instruction = static_cast<u8>(pack[1] & 0x3FU);
    const auto data = pack.subspan(4, 16);
    const u8 color = static_cast<u8>(data[0] & 0x0FU);
    if (dm_ == 0) {
        // The 1-plane state: the item 1 instructions work only with WM 11. The primary memory holds
        // the lower 4 bits of the pixel codes; the presets set the secondary memory to 0.
        if (wm_ != 3) {
            return;
        }
        switch (instruction) {
            case preset_memory:
                std::fill(planes_[0].begin(), planes_[0].end(), color);
                std::fill(planes_[1].begin(), planes_[1].end(), u8{0});
                break;
            case preset_border: borders_ = {color, 0}; break;
            case write_font:
            case xor_font: font(0, pack, instruction == xor_font); break;
            case scroll_preset:
            case scroll_copy:
                scroll(0, pack, instruction == scroll_copy, color);
                scroll(1, pack, instruction == scroll_copy, 0);
                break;
            case load_clut_low:
            case load_clut_high: {
                std::array<SubcodeColor, 8> colors{};
                load_colors(pack, colors.data());
                const usize first = instruction == load_clut_low ? 0 : 8;
                for (usize i = 0; i < 8; ++i) {
                    for (usize c = 0; c < 3; ++c) {
                        auto& v = pending256_[first + i][c];
                        v = static_cast<u8>((u32{colors[i][c]} << 2U) | (v & 0x03U));
                    }
                }
                break;
            }
            default: break;
        }
        return;
    }
    // The 2-plane state (and plain CD+G): the instructions change the memories that WM selects.
    for (usize plane = 0; plane < 2; ++plane) {
        if ((wm_ & (1U << plane)) == 0) {
            continue;
        }
        switch (instruction) {
            case preset_memory: std::fill(planes_[plane].begin(), planes_[plane].end(), color); break;
            case preset_border: borders_[plane] = color; break;
            case write_font:
            case xor_font: font(plane, pack, instruction == xor_font); break;
            case scroll_preset:
            case scroll_copy: scroll(plane, pack, instruction == scroll_copy, color); break;
            case load_clut_low:
            case load_clut_high:
                load_colors(pack, clut16_[plane].data() + (instruction == load_clut_low ? 0 : 8));
                break;
            default: break;
        }
    }
}

/// Applies a CD+EG instruction: memory control, the second-plane fonts, and the table loads.
void CdgScreen::item2(std::span<const u8> pack) noexcept {
    const u8 instruction = static_cast<u8>(pack[1] & 0x3FU);
    const auto data = pack.subspan(4, 16);
    if (instruction == memory_control) {
        const u8 dm = static_cast<u8>((data[0] >> 2U) & 0x03U);
        const u8 wm = static_cast<u8>(data[0] & 0x03U);
        if (dm == 0 && (wm == 1 || wm == 2)) {
            return;  // Not a valid 1-plane value: the last memory control stays.
        }
        dm_ = dm;
        wm_ = wm;
        if (dm == 0) {
            clut256_ = pending256_;  // The memory control activates the loaded 256-colour table.
        }
        return;
    }
    if (dm_ != 0) {
        // The 2-plane state: only Load CLUT 16 and 17 work, on the tables that WM selects.
        if (instruction == load_clut_first || instruction == load_clut_first + 1) {
            for (usize plane = 0; plane < 2; ++plane) {
                if ((wm_ & (1U << plane)) != 0) {
                    load_colors(pack, clut16_[plane].data() + (instruction == load_clut_first ? 0 : 8));
                }
            }
        }
        return;
    }
    if (instruction == write_font2 || instruction == xor_font2) {
        font(1, pack, instruction == xor_font2);
    } else if (instruction >= load_clut_first && instruction <= load_clut_last) {
        std::array<SubcodeColor, 8> colors{};
        load_colors(pack, colors.data());
        const usize first = static_cast<usize>(instruction - load_clut_first) * 8;
        for (usize i = 0; i < 8; ++i) {
            for (usize c = 0; c < 3; ++c) {
                auto& v = pending256_[first + i][c];
                v = static_cast<u8>((u32{colors[i][c]} << 2U) | (v & 0x03U));
            }
        }
    } else if (instruction >= load_low_bits_first && instruction <= load_low_bits_last) {
        const usize first = static_cast<usize>(instruction - load_low_bits_first) * 16;
        for (usize i = 0; i < 16; ++i) {
            const u8 bits = data[i];
            auto& entry = pending256_[first + i];
            entry[0] = static_cast<u8>((entry[0] & 0x3CU) | ((bits >> 4U) & 0x03U));
            entry[1] = static_cast<u8>((entry[1] & 0x3CU) | ((bits >> 2U) & 0x03U));
            entry[2] = static_cast<u8>((entry[2] & 0x3CU) | (bits & 0x03U));
        }
    }
}

/// Draws the 6 x 12 pixels of a font pack at its row and column, for channels 0 and 1.
void CdgScreen::font(usize plane, std::span<const u8> pack, bool exclusive_or) noexcept {
    const auto data = pack.subspan(4, 16);
    const u8 channel = static_cast<u8>((((data[0] >> 4U) & 0x03U) << 2U) | ((data[1] >> 4U) & 0x03U));
    if (channel > 1) {
        return;  // Only channels 0 and 1 are shown when no channel is selected.
    }
    const u8 color0 = static_cast<u8>(data[0] & 0x0FU);
    const u8 color1 = static_cast<u8>(data[1] & 0x0FU);
    const usize row = data[2] & 0x1FU;
    const usize column = data[3] & 0x3FU;
    if (row >= cdg_height / 12 || column >= cdg_width / 6) {
        return;
    }
    auto& memory = planes_[plane];
    for (usize y = 0; y < 12; ++y) {
        const u8 bits = data[4 + y];
        u8* line = memory.data() + (row * 12 + y) * cdg_width + column * 6;
        for (usize x = 0; x < 6; ++x) {
            const u8 value = ((bits >> (5 - x)) & 1U) != 0 ? color1 : color0;
            line[x] = exclusive_or ? static_cast<u8>((line[x] ^ value) & 0x0FU) : value;
        }
    }
}

/// Moves a memory by 6 or 12 pixels, fills or wraps the edge, and keeps the fine offsets.
void CdgScreen::scroll(usize plane, std::span<const u8> pack, bool copy, u8 fill) noexcept {
    const auto data = pack.subspan(4, 16);
    const u8 h = static_cast<u8>(data[1] & 0x3FU);
    const u8 v = static_cast<u8>(data[2] & 0x3FU);
    offsets_[plane][0] = static_cast<u8>(std::min(h & 0x07U, 5U));
    offsets_[plane][1] = static_cast<u8>(std::min(v & 0x0FU, 11U));
    const usize hcmd = (h >> 4U) & 0x03U;
    const usize vcmd = (v >> 4U) & 0x03U;
    // Command 1 moves the picture 6 pixels right or 12 pixels down; command 2 moves it left or up.
    usize dx = 0;
    usize dy = 0;
    if (hcmd == 1) {
        dx = 6;
    } else if (hcmd == 2) {
        dx = cdg_width - 6;
    }
    if (vcmd == 1) {
        dy = 12;
    } else if (vcmd == 2) {
        dy = cdg_height - 12;
    }
    if (dx == 0 && dy == 0) {
        return;
    }
    auto& memory = planes_[plane];
    std::vector<u8> moved(plane_bytes);
    for (usize y = 0; y < cdg_height; ++y) {
        const usize ty = (y + dy) % cdg_height;
        for (usize x = 0; x < cdg_width; ++x) {
            const usize tx = (x + dx) % cdg_width;
            moved[ty * cdg_width + tx] = memory[y * cdg_width + x];
        }
    }
    if (!copy) {
        // Preset: the pixels that came in from the other side get the fill colour.
        if (hcmd == 1) {
            for (usize y = 0; y < cdg_height; ++y) {
                std::fill_n(moved.begin() + static_cast<std::ptrdiff_t>(y * cdg_width), 6, fill);
            }
        } else if (hcmd == 2) {
            for (usize y = 0; y < cdg_height; ++y) {
                std::fill_n(moved.begin() + static_cast<std::ptrdiff_t>(y * cdg_width + cdg_width - 6), 6, fill);
            }
        }
        if (vcmd == 1) {
            std::fill_n(moved.begin(), 12 * cdg_width, fill);
        } else if (vcmd == 2) {
            std::fill_n(moved.begin() + static_cast<std::ptrdiff_t>((cdg_height - 12) * cdg_width), 12 * cdg_width,
                        fill);
        }
    }
    memory = std::move(moved);
}

/// Reads 8 colours of 4-bit red, green and blue from the data of a Load CLUT pack.
void CdgScreen::load_colors(std::span<const u8> pack, SubcodeColor* out) noexcept {
    const auto data = pack.subspan(4, 16);
    for (usize i = 0; i < 8; ++i) {
        const u8 hi = static_cast<u8>(data[2 * i] & 0x3FU);
        const u8 lo = static_cast<u8>(data[2 * i + 1] & 0x3FU);
        out[i] = {static_cast<u8>(hi >> 2U), static_cast<u8>(((hi & 0x03U) << 2U) | (lo >> 4U)),
                  static_cast<u8>(lo & 0x0FU)};
    }
}

/// Draws each pixel from the tables of the display mode, and the border outside the window.
void CdgScreen::render(std::span<u8> out) const noexcept {
    if (out.size() < plane_bytes * 3) {
        return;
    }
    // Gives the RGB of a primary code and a secondary code in the display mode.
    const auto color = [this](u8 p, u8 s) -> SubcodeColor {
        switch (dm_) {
            case 0: {
                const auto& c = clut256_[static_cast<usize>((s << 4U) | p)];
                return {expand6(c[0]), expand6(c[1]), expand6(c[2])};
            }
            case 1: {
                const auto& c = clut16_[0][p];
                return {expand4(c[0]), expand4(c[1]), expand4(c[2])};
            }
            case 2: {
                const auto& c = clut16_[1][s];
                return {expand4(c[0]), expand4(c[1]), expand4(c[2])};
            }
            default: {
                const auto& a = clut16_[0][p];
                const auto& b = clut16_[1][s];
                return {expand4(static_cast<u8>(std::min(15, a[0] + b[0]))),
                        expand4(static_cast<u8>(std::min(15, a[1] + b[1]))),
                        expand4(static_cast<u8>(std::min(15, a[2] + b[2])))};
            }
        }
    };
    const SubcodeColor border = color(borders_[0], borders_[1]);
    for (usize y = 0; y < cdg_height; ++y) {
        for (usize x = 0; x < cdg_width; ++x) {
            SubcodeColor c = border;
            if (x >= 6 && x < cdg_width - 6 && y >= 12 && y < cdg_height - 12) {
                const usize p = (y + offsets_[0][1]) * cdg_width + x + offsets_[0][0];
                const usize s = (y + offsets_[1][1]) * cdg_width + x + offsets_[1][0];
                c = color(planes_[0][p], planes_[1][s]);
            }
            u8* o = out.data() + (y * cdg_width + x) * 3;
            o[0] = c[0];
            o[1] = c[1];
            o[2] = c[2];
        }
    }
}

}  // namespace dc::cd
