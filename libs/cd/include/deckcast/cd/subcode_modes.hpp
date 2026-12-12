// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// CD+EG and CD+MIDI: the other uses of the R to W sub-channel packs, next to CD+G.
///
/// Symbol 0 of a pack gives the mode (bits 5 to 3) and the item (bits 2 to 0). The values are:
/// - 0x09 (mode 1, item 1): TV graphics, which is CD+G, and the item 1 half of CD+EG.
/// - 0x0A (mode 1, item 2): the item 2 half of extended TV graphics, which is CD+EG.
/// - 0x18 (mode 3, item 0): MIDI, which is CD+MIDI.
///
/// A CD+EG stream has a second memory plane and a colour table of 256 entries with 6 bits for each
/// component. Its item 1 packs are a full CD+G stream, so a CD+G player shows a 16-colour picture.
/// A CD+MIDI pack holds up to 12 MIDI bytes. The time of a byte is the place of its pack: 300 packs
/// for each second. The parity and the interleave are the same as for CD+G (see cdg.hpp).

#include <deckcast/base/types.hpp>

#include <array>
#include <cstddef>
#include <span>
#include <vector>

namespace dc::cd {

/// Symbol 0 of a CD+EG item 2 pack: mode 1, item 2.
inline constexpr u8 cdeg_command = 0x0A;

/// Symbol 0 of a CD+MIDI pack: mode 3, item 0.
inline constexpr u8 cdmidi_command = 0x18;

/// The number of packs in one second of audio.
inline constexpr usize subcode_packs_per_second = 300;

/// The most MIDI bytes in one pack.
inline constexpr usize midi_pack_max_bytes = 12;

/// The length of the window of the MIDI rate rule, in packs (40 ms).
inline constexpr usize midi_window_packs = 12;

/// The most MIDI bytes in any 12 consecutive packs: the rate of a MIDI cable.
inline constexpr usize midi_window_max_bytes = 125;

/// The recommended most MIDI bytes in any 12 consecutive packs, for players with pitch control.
inline constexpr usize midi_window_safe_bytes = 110;

/// The width of a CD+G memory in pixels: 50 fonts of 6 pixels.
inline constexpr usize cdg_width = 300;

/// The height of a CD+G memory in pixels: 18 fonts of 12 pixels.
inline constexpr usize cdg_height = 216;

/// What scan_subcode() found in the packs of a track.
struct SubcodeScan {
    usize packs{0};                ///< All packs that were checked.
    usize bad_packs{0};            ///< The packs with bad parity.
    std::vector<usize> bad;        ///< The indices of the packs with bad parity, in order.
    std::array<usize, 64> good{};  ///< The packs with good parity, by the value of symbol 0.
    bool cdg{false};               ///< The track has CD+G graphics (0x09 packs and no 0x0A packs).
    bool cdeg{false};              ///< The track has CD+EG graphics (0x0A packs).
    bool midi{false};              ///< The track has CD+MIDI data (0x18 packs).
};

/// Checks the parity of each pack (24 bytes each), counts the good packs by symbol 0, and finds the
/// kinds of data. A kind counts only when it has at least min_packs good packs, so that noise is not
/// taken as data. A track can have graphics and MIDI.
[[nodiscard]] SubcodeScan scan_subcode(std::span<const u8> packs, usize min_packs = 4);

/// Gives the English name of the kinds of a scan: "CD+G", "CD+EG", "CD+MIDI", "CD+G and CD+MIDI",
/// "CD+EG and CD+MIDI", or an empty text when there are none.
[[nodiscard]] const char* subcode_kind(const SubcodeScan& scan) noexcept;

/// Gives the MIDI bytes of a CD+MIDI pack. The function writes them to out and gives their number,
/// 0 to 12. It does not check the parity or symbol 0.
usize midi_pack_bytes(std::span<const u8> pack, std::span<u8, midi_pack_max_bytes> out) noexcept;

/// Makes a CD+MIDI pack of 24 symbols with up to 12 MIDI bytes and good parity. The function uses
/// only the first 12 bytes. The unused bits are 0.
void make_midi_pack(std::span<const u8> bytes, std::span<u8> pack) noexcept;

/// One MIDI byte and the pack that holds it.
struct MidiByte {
    u64 pack{0};  ///< The index of the pack in the track. Its time is pack / 300 seconds.
    u8 value{0};  ///< The MIDI byte.
};

/// Gives the MIDI bytes of all CD+MIDI packs with good parity, in order. When bad is not null, the
/// function adds to it the indices of the CD+MIDI packs with bad parity, which it does not use.
[[nodiscard]] std::vector<MidiByte> extract_midi(std::span<const u8> packs, std::vector<usize>* bad = nullptr);

/// Makes a Standard MIDI File (format 0, one track) from a timed MIDI byte stream. One tick is one
/// pack: 300 ticks for each quarter note, at 1 000 000 microseconds for each quarter note. The
/// function parses the stream with the MIDI 1.0 rules (running status, SysEx, real-time bytes inside
/// messages). The time of an event is the pack of its last byte. The file keeps channel messages
/// and SysEx, and drops system common and real-time messages. The End of Track event is at
/// length_packs, or at the last event when that is later.
[[nodiscard]] std::vector<u8> midi_to_smf(std::span<const MidiByte> bytes, u64 length_packs);

/// Puts a timed MIDI byte stream into CD+MIDI packs: the reverse of extract_midi(). Each byte goes in
/// its pack or a later one, in order, with at most 12 bytes in a pack and at most window_limit bytes
/// in any 12 consecutive packs. The other packs are 0. The result has at least length_packs packs,
/// and more when the late bytes need them.
[[nodiscard]] std::vector<u8> pack_midi(std::span<const MidiByte> bytes, u64 length_packs,
                                        usize window_limit = midi_window_safe_bytes);

/// Gives the most MIDI bytes in any 12 consecutive packs, for the rate rule. The function counts
/// only the CD+MIDI packs with good parity.
[[nodiscard]] usize midi_window_peak(std::span<const u8> packs) noexcept;

/// A colour of a colour table: red, green and blue. The values have 4 bits in the 16-colour tables
/// and 6 bits in the 256-colour table.
using SubcodeColor = std::array<u8, 3>;

/// Decodes CD+G and CD+EG graphics packs into the two memories and the colour tables.
///
/// The screen starts in the state of a CD+G player: it shows and changes the primary memory. A CD+EG
/// memory control pack then selects the 1-plane state (256 colours: the secondary memory gives the
/// upper 4 bits of each pixel code) or the 2-plane state (two 16-colour pictures, shown one at a
/// time or mixed). In the 1-plane state the loads of the 256-colour table take effect at the next
/// memory control pack.
class CdgScreen {
public:
    /// Makes a screen with both memories, borders and colour tables at 0.
    CdgScreen();

    /// Sets the screen to its start state.
    void reset();

    /// Applies one pack of 24 symbols. The function uses CD+G (0x09) and CD+EG (0x0A) packs and
    /// ignores the other packs. It does not check the parity.
    void apply(std::span<const u8> pack) noexcept;

    /// Applies all packs in order, and skips the packs with bad parity. Gives the number of packs that
    /// were skipped.
    usize apply_all(std::span<const u8> packs) noexcept;

    /// Gives the display memory value (DM): 0 is the 1-plane state, 1 shows the primary memory, 2 shows
    /// the secondary memory and 3 shows the additive mix.
    [[nodiscard]] u8 display_mode() const noexcept { return dm_; }

    /// Gives the working memory value (WM): bit 0 selects the primary memory and bit 1 the secondary
    /// memory for the item 1 instructions.
    [[nodiscard]] u8 work_mode() const noexcept { return wm_; }

    /// Gives the primary memory: 300 x 216 pixels, row by row, one 4-bit value in each byte.
    [[nodiscard]] std::span<const u8> primary() const noexcept { return planes_[0]; }

    /// Gives the secondary memory, in the same form as primary().
    [[nodiscard]] std::span<const u8> secondary() const noexcept { return planes_[1]; }

    /// Gives the border colour of the primary memory (0) or the secondary memory (1).
    [[nodiscard]] u8 border(usize plane) const noexcept { return borders_[plane & 1U]; }

    /// Gives the 16-colour table of the primary memory (0) or the secondary memory (1), 4 bits for
    /// each component.
    [[nodiscard]] const std::array<SubcodeColor, 16>& clut16(usize plane) const noexcept { return clut16_[plane & 1U]; }

    /// Gives the 256-colour table that is in use, 6 bits for each component.
    [[nodiscard]] const std::array<SubcodeColor, 256>& clut256() const noexcept { return clut256_; }

    /// Draws the screen as 8-bit RGB: 300 x 216 pixels, 3 bytes each, row by row. The border colour
    /// fills all pixels outside the font rows 1 to 16 and the font columns 1 to 48. A 4-bit component
    /// becomes v * 17, and a 6-bit component becomes (v << 2) | (v >> 4). The mix adds the 4-bit
    /// components of both memories, with 15 as the largest value. out must have 194 400 bytes.
    void render(std::span<u8> out) const noexcept;

private:
    /// Applies an item 1 (CD+G) instruction.
    void item1(std::span<const u8> pack) noexcept;

    /// Applies an item 2 (CD+EG) instruction.
    void item2(std::span<const u8> pack) noexcept;

    /// Writes (or XORs) one font of 6 x 12 pixels into a memory.
    void font(usize plane, std::span<const u8> pack, bool exclusive_or) noexcept;

    /// Scrolls a memory, and fills the new pixels with a colour (preset) or the pixels that move out
    /// (copy).
    void scroll(usize plane, std::span<const u8> pack, bool copy, u8 fill) noexcept;

    /// Loads 8 colours of 4 bits for each component from a Load CLUT pack.
    static void load_colors(std::span<const u8> pack, SubcodeColor* out) noexcept;

    std::array<std::vector<u8>, 2> planes_;                 ///< The primary and the secondary memory.
    std::array<u8, 2> borders_{};                           ///< The border colours.
    std::array<std::array<SubcodeColor, 16>, 2> clut16_{};  ///< CLUT-P and CLUT-S, 4 bits.
    std::array<SubcodeColor, 256> clut256_{};               ///< The 256-colour table in use, 6 bits.
    std::array<SubcodeColor, 256> pending256_{};            ///< The 256-colour table that the loads change.
    std::array<std::array<u8, 2>, 2> offsets_{};  ///< The horizontal and vertical scroll offsets of each memory.
    u8 dm_{1};                                    ///< The display memory value.
    u8 wm_{1};                                    ///< The working memory value.
};

}  // namespace dc::cd
