// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// CD-TEXT: the album and track text in the lead-in of a CD, read with READ TOC format 5.

#include <deckcast/base/result.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace dc::cd {

/// The text of the album (track 0) or of one track.
struct CdTextEntry {
    std::string title;       ///< Pack type 80h.
    std::string performer;   ///< Pack type 81h.
    std::string songwriter;  ///< Pack type 82h.
    std::string composer;    ///< Pack type 83h.
    std::string arranger;    ///< Pack type 84h.
    std::string message;     ///< Pack type 85h.
    std::string code;        ///< Pack type 8Eh: the UPC or EAN for the album, the ISRC for a track.
};

/// One language block of CD-TEXT. A disc has up to 8 blocks.
struct CdTextBlock {
    int block{0};                     ///< The block number, 0 to 7.
    int language{0};                  ///< The language code of the block (EBU Tech 3258), for example 09h for English.
    int charset{0};                   ///< The character code: 00h ISO 8859-1, 01h ASCII, 80h MS-JIS.
    CdTextEntry album;                ///< The album text.
    std::vector<CdTextEntry> tracks;  ///< The text of each track. Index 0 is the first track of the block.
    int first_track{1};               ///< The number of the first track of the block.
    std::string disc_id;              ///< Pack type 86h: the catalogue number of the publisher.
    int genre_code{0};                ///< Pack type 87h: the genre code.
    std::string genre_text;           ///< Pack type 87h: the genre text.
};

/// The result of reading CD-TEXT.
struct CdText {
    std::vector<CdTextBlock> blocks;  ///< The language blocks that have text.
    int bad_packs{0};                 ///< The number of packs with a bad CRC. They are skipped.
};

/// Reads the response of READ TOC format 5: a 4-byte header and 18-byte packs. Text in ISO 8859-1
/// becomes UTF-8. Blocks with double-byte characters (MS-JIS) are skipped. A TAB character in
/// place of text means the same text as the previous track.
[[nodiscard]] Result<CdText> parse_cd_text(std::span<const std::uint8_t> response);

/// The size of one CD-TEXT pack, in bytes.
inline constexpr std::size_t cd_text_pack_size = 18;

/// Makes the CD-TEXT packs of a disc, for writing: 18 bytes for each pack, with sequence numbers, the
/// size information (8Fh) of each block and CRCs. Each block must have a track entry for each track.
/// UTF-8 text becomes ISO 8859-1; a character that ISO 8859-1 does not have becomes "?". It fails with
/// invalid_argument for a bad block number or track count, and when the text needs more than 256 packs.
[[nodiscard]] Result<std::vector<std::uint8_t>> encode_cd_text(const CdText& text);

/// Makes the R-W sub-channel data of the lead-in from CD-TEXT packs: 96 bytes for each sector, 4 packs
/// in each sector, 6 bits in each byte. The packs repeat, so that the sectors repeat without a break.
[[nodiscard]] std::vector<std::uint8_t> cd_text_lead_in(std::span<const std::uint8_t> packs);

}  // namespace dc::cd
