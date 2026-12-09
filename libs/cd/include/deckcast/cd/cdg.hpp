// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// CD+G: the karaoke graphics in the R to W sub-channels of an audio CD.
///
/// Each sector has 96 sub-channel symbols. Bits 5 to 0 of a symbol are the channels R to W. The
/// symbols of the program area form packs of 24 symbols: 4 packs in each sector. A .cdg file holds
/// the packs in order, 24 bytes each, with the 6 bits of each symbol in bits 5 to 0.
///
/// On the disc the packs are interleaved: three pairs of symbols are swapped (1 and 18, 2 and 5,
/// 3 and 23) and symbol n is delayed by n % 8 packs. A pack has Reed-Solomon parity over GF(64)
/// (x^6 + x + 1): Q parity in symbols 2 and 3 over symbols 0 to 3, and P parity in symbols 20 to 23
/// over the whole pack. A pack with command 9 (bits 5 to 0 of symbol 0) is a CD+G graphics pack.
///
/// Drives give the R to W data in different forms: some de-interleave and correct it (READ CD
/// sub-channel selection 100b), and some give the symbols as they come from the disc (raw P-W,
/// 001b). The public sources do not agree on the order of the swap and the delay. Thus
/// detect_rw_layout() tries each form and each order, and keeps the one whose packs have good parity.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace dc::cd {

/// The number of symbols (bytes in a .cdg file) in one pack.
inline constexpr std::size_t cdg_pack_bytes = 24;

/// The number of sub-channel bytes of one sector: 4 packs.
inline constexpr std::size_t subchannel_sector_bytes = 96;

/// The command (bits 5 to 0 of symbol 0) of a CD+G graphics pack.
inline constexpr std::uint8_t cdg_command = 9;

/// The largest delay of the interleave, in packs.
inline constexpr std::size_t rw_interleave_delay = 7;

/// The form of the R to W data that a drive gives, or a file holds.
enum class RwLayout : std::uint8_t {
    packs,               ///< De-interleaved packs, one symbol in bits 5 to 0 of each byte (as a .cdg file).
    swap_delay,          ///< One symbol in bits 5 to 0 of each byte, interleaved: the swap, then the delay.
    delay_swap,          ///< One symbol in bits 5 to 0 of each byte, interleaved: the delay, then the swap.
    channel_packs,       ///< 12 bytes for each channel P to W (as a .sub file), de-interleaved packs.
    channel_swap_delay,  ///< 12 bytes for each channel P to W, interleaved: the swap, then the delay.
    channel_delay_swap,  ///< 12 bytes for each channel P to W, interleaved: the delay, then the swap.
};

/// All layouts, in the order that detect_rw_layout() tries them.
inline constexpr RwLayout all_rw_layouts[] = {
    RwLayout::packs,         RwLayout::swap_delay,         RwLayout::delay_swap,
    RwLayout::channel_packs, RwLayout::channel_swap_delay, RwLayout::channel_delay_swap};

/// Gives the English name of a layout, for example "interleaved (swap, then delay)".
[[nodiscard]] const char* to_string(RwLayout layout) noexcept;

/// Tells if the Q and P parity of a pack of 24 symbols are good. The function accepts both symbol
/// orders of the parity weights, because the sources do not agree on it.
[[nodiscard]] bool cdg_parity_ok(std::span<const std::uint8_t> pack) noexcept;

/// Tells if a pack is a CD+G graphics pack: command 9.
[[nodiscard]] inline bool is_cdg_pack(std::span<const std::uint8_t> pack) noexcept {
    return !pack.empty() && (pack[0] & 0x3FU) == cdg_command;
}

/// Sets the Q parity (symbols 2 and 3) and the P parity (symbols 20 to 23) of a pack of 24 symbols,
/// so that cdg_parity_ok() is true. Bits 7 and 6 of each symbol are cleared.
void cdg_add_parity(std::span<std::uint8_t> pack) noexcept;

/// Converts the 96 bytes of one sector in channel form (12 bytes for each channel P to W) to the
/// symbol form (one byte for each symbol, P in bit 7 to W in bit 0).
void channels_to_symbols(std::span<const std::uint8_t> channels, std::span<std::uint8_t> symbols) noexcept;

/// Converts the 96 bytes of one sector in symbol form to the channel form.
void symbols_to_channels(std::span<const std::uint8_t> symbols, std::span<std::uint8_t> channels) noexcept;

/// Turns the R to W data of consecutive sectors into packs. Push the sectors in order; the decoder
/// gives each pack when the later packs that its delayed symbols are in have come.
class RwDecoder {
public:
    /// Makes a decoder for a layout.
    explicit RwDecoder(RwLayout layout) noexcept : layout_(layout) {}

    /// Gives the layout.
    [[nodiscard]] RwLayout layout() const noexcept { return layout_; }

    /// Adds the 96 sub-channel bytes of the next sector, and appends the packs that are complete to
    /// out: 24 bytes each, with the symbols in bits 5 to 0.
    void push(std::span<const std::uint8_t> sector, std::vector<std::uint8_t>& out);

    /// Appends the last packs, whose delayed symbols are after the last sector: those symbols are 0.
    /// After finish, out has 4 packs for each sector that was pushed.
    void finish(std::vector<std::uint8_t>& out);

private:
    /// Appends pack p of the raw packs, with the delays and swaps of the layout undone.
    void emit(std::size_t p, std::vector<std::uint8_t>& out) const;

    RwLayout layout_;
    std::vector<std::uint8_t> raw_;  ///< The raw packs that are not used up, in symbol form, 6 bits.
    std::size_t first_{0};           ///< The number of the first pack in raw_.
    std::size_t next_{0};            ///< The number of the next pack to emit.
};

/// Decodes all sectors at once: 96 bytes for each sector in, 96 bytes of packs for each sector out.
[[nodiscard]] std::vector<std::uint8_t> decode_rw(std::span<const std::uint8_t> sectors, RwLayout layout);

/// Puts packs in a layout, the reverse of RwDecoder: for tests, emulated discs and disc writers that
/// need raw data. The input has 96 bytes of packs for each sector. The delayed symbols of the last
/// packs fall after the end and are lost; P and Q (bits 7 and 6) are 0.
[[nodiscard]] std::vector<std::uint8_t> encode_rw(std::span<const std::uint8_t> packs, RwLayout layout);

/// The result of detect_rw_layout().
struct RwDetection {
    RwLayout layout{RwLayout::packs};  ///< The layout with the most good CD+G packs.
    std::size_t cdg_packs{0};          ///< The CD+G packs with good parity in that layout.
    std::size_t packs{0};              ///< All packs that were checked.
};

/// Tries each layout on the sub-channel data of consecutive sectors (96 bytes each), and gives the
/// layout with the most CD+G packs with good parity. Gives nothing when no layout has at least
/// min_cdg_packs of them: the sectors then have no CD+G graphics.
[[nodiscard]] std::optional<RwDetection> detect_rw_layout(std::span<const std::uint8_t> sectors,
                                                          std::size_t min_cdg_packs = 8);

}  // namespace dc::cd
