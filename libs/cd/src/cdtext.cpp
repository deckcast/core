// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/cd/cdtext.hpp>
#include <deckcast/cd/crc.hpp>

#include <algorithm>
#include <array>
#include <map>
#include <numeric>

namespace dc::cd {

namespace {

/// The size of one pack.
constexpr std::size_t pack_size = 18;

/// One pack with a good CRC.
struct Pack {
    int type{0};                          ///< The pack type, 80h to 8Fh.
    int track{0};                         ///< The track number of the first character, or the extension flag for 8Fh.
    int sequence{0};                      ///< The sequence number.
    int block{0};                         ///< The block number.
    bool dbcc{false};                     ///< True when the block uses double-byte characters.
    std::array<std::uint8_t, 12> text{};  ///< The 12 data bytes.
};

/// Converts ISO 8859-1 text to UTF-8.
std::string latin1_to_utf8(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    for (const char c : text) {
        const auto u = static_cast<unsigned char>(c);
        if (u < 0x80) {
            out += c;
        } else {
            out += static_cast<char>(0xC0U | (u >> 6U));
            out += static_cast<char>(0x80U | (u & 0x3FU));
        }
    }
    return out;
}

/// Gives the field of an entry for a text pack type, or nullptr for other types.
std::string* field_of(CdTextEntry& entry, int type) noexcept {
    switch (type) {
        case 0x80: return &entry.title;
        case 0x81: return &entry.performer;
        case 0x82: return &entry.songwriter;
        case 0x83: return &entry.composer;
        case 0x84: return &entry.arranger;
        case 0x85: return &entry.message;
        case 0x8E: return &entry.code;
        default: return nullptr;
    }
}

/// Gives the entry of a track number in a block: 0 is the album. It adds track entries when necessary.
CdTextEntry& entry_of(CdTextBlock& block, int track) {
    if (track <= 0) {
        return block.album;
    }
    const auto index = static_cast<std::size_t>(std::max(track - block.first_track, 0));
    if (block.tracks.size() <= index) {
        block.tracks.resize(index + 1);
    }
    return block.tracks[index];
}

/// Converts UTF-8 text to ISO 8859-1. A character that ISO 8859-1 does not have becomes "?".
std::string utf8_to_latin1(const std::string& text) {
    std::string out;
    for (std::size_t i = 0; i < text.size();) {
        const auto c = static_cast<unsigned char>(text[i]);
        std::uint32_t code = c;
        std::size_t length = 1;
        if (c >= 0xF0) {
            length = 4;
        } else if (c >= 0xE0) {
            length = 3;
        } else if (c >= 0xC0) {
            length = 2;
            if (i + 1 < text.size()) {
                code = ((c & 0x1FU) << 6U) | (static_cast<unsigned char>(text[i + 1]) & 0x3FU);
            }
        } else if (c >= 0x80) {
            code = '?';  // A continuation byte without a lead byte.
        }
        out += code <= 0xFF && length <= 2 ? static_cast<char>(code) : '?';
        i += length;
    }
    return out;
}

/// The packs of one block before the sequence numbers are set.
struct BlockPacks {
    const CdTextBlock* block{nullptr};                ///< The block.
    std::vector<std::array<std::uint8_t, 18>> packs;  ///< The text packs, without the size information.
    std::array<int, 16> counts{};                     ///< The number of packs of each type 80h to 8Fh.
};

/// Adds the packs of one text stream: the strings of the album (track 0) and of the tracks from first_track.
void add_stream(BlockPacks& out, int type, const std::vector<std::string>& strings, int first_track) {
    std::string stream;
    std::vector<std::size_t> starts;
    for (const auto& text : strings) {
        starts.push_back(stream.size());
        stream += text;
        stream += '\0';
    }
    for (std::size_t offset = 0; offset < stream.size(); offset += 12) {
        const auto k =
            static_cast<std::size_t>(std::upper_bound(starts.begin(), starts.end(), offset) - starts.begin()) - 1;
        std::array<std::uint8_t, 18> pack{};
        pack[0] = static_cast<std::uint8_t>(type);
        pack[1] = static_cast<std::uint8_t>(k == 0 ? 0 : first_track + static_cast<int>(k) - 1);
        pack[3] = static_cast<std::uint8_t>((out.block->block << 4) |
                                            static_cast<int>(std::min<std::size_t>(offset - starts[k], 15)));
        for (std::size_t b = 0; b < 12 && offset + b < stream.size(); ++b) {
            pack[4 + b] = static_cast<std::uint8_t>(stream[offset + b]);
        }
        out.packs.push_back(pack);
        ++out.counts[static_cast<std::size_t>(type - 0x80)];
    }
}

/// Sets the sequence number and the CRC of a pack, and adds it to the output.
void finish_pack(std::array<std::uint8_t, 18> pack, int sequence, std::vector<std::uint8_t>& out) {
    pack[2] = static_cast<std::uint8_t>(sequence);
    const auto crc = static_cast<std::uint16_t>(~crc16_ccitt(std::span<const std::uint8_t>(pack.data(), 16)));
    pack[16] = static_cast<std::uint8_t>(crc >> 8U);
    pack[17] = static_cast<std::uint8_t>(crc & 0xFFU);
    out.insert(out.end(), pack.begin(), pack.end());
}

}  // namespace

/// Makes the CD-TEXT packs of a disc, for writing.
Result<std::vector<std::uint8_t>> encode_cd_text(const CdText& text) {
    if (text.blocks.empty() || text.blocks.size() > 8) {
        return fail(ErrorCode::invalid_argument, "CD-TEXT needs 1 to 8 blocks");
    }
    std::vector<BlockPacks> blocks;
    for (const auto& block : text.blocks) {
        if (block.block < 0 || block.block > 7 || block.tracks.empty() || block.first_track < 1 ||
            block.first_track + static_cast<int>(block.tracks.size()) - 1 > 99) {
            return fail(ErrorCode::invalid_argument, "A CD-TEXT block has a bad block number or track count");
        }
        for (const auto& other : blocks) {
            if (other.block->block == block.block) {
                return fail(ErrorCode::invalid_argument, "Two CD-TEXT blocks have the same block number");
            }
        }
        BlockPacks out;
        out.block = &block;
        const bool ascii = block.charset == 0x01;
        for (const int type : {0x80, 0x81, 0x82, 0x83, 0x84, 0x85, 0x8E}) {
            std::vector<std::string> strings;
            bool any = false;
            for (std::size_t k = 0; k <= block.tracks.size(); ++k) {
                CdTextEntry entry = k == 0 ? block.album : block.tracks[k - 1];
                std::string value = *field_of(entry, type);
                if (type != 0x8E && !ascii) {
                    value = utf8_to_latin1(value);
                }
                any = any || !value.empty();
                strings.push_back(std::move(value));
            }
            if (any) {
                add_stream(out, type, strings, block.first_track);
            }
        }
        if (!block.disc_id.empty()) {
            add_stream(out, 0x86, {utf8_to_latin1(block.disc_id)}, block.first_track);
        }
        if (block.genre_code != 0 || !block.genre_text.empty()) {
            std::string genre;
            genre += static_cast<char>((block.genre_code >> 8) & 0xFF);
            genre += static_cast<char>(block.genre_code & 0xFF);
            genre += utf8_to_latin1(block.genre_text);
            add_stream(out, 0x87, {genre}, block.first_track);
        }
        out.counts[15] = 3;
        blocks.push_back(std::move(out));
    }
    std::sort(blocks.begin(), blocks.end(),
              [](const BlockPacks& a, const BlockPacks& b) { return a.block->block < b.block->block; });

    // The sequence numbers run over all blocks. The size information of each block gives the last
    // sequence number and the language of every block.
    std::array<std::uint8_t, 8> last_sequence{};
    std::array<std::uint8_t, 8> languages{};
    int sequence = 0;
    for (const auto& block : blocks) {
        sequence += static_cast<int>(block.packs.size()) + 3;
        if (sequence > 256) {
            return fail(ErrorCode::invalid_argument, "The CD-TEXT needs more than 256 packs");
        }
        last_sequence[static_cast<std::size_t>(block.block->block)] = static_cast<std::uint8_t>(sequence - 1);
        languages[static_cast<std::size_t>(block.block->block)] = static_cast<std::uint8_t>(block.block->language);
    }
    std::vector<std::uint8_t> out;
    sequence = 0;
    for (const auto& block : blocks) {
        for (const auto& pack : block.packs) {
            finish_pack(pack, sequence++, out);
        }
        std::array<std::uint8_t, 36> info{};
        info[0] = static_cast<std::uint8_t>(block.block->charset);
        info[1] = static_cast<std::uint8_t>(block.block->first_track);
        info[2] =
            static_cast<std::uint8_t>(block.block->first_track + static_cast<int>(block.block->tracks.size()) - 1);
        for (std::size_t t = 0; t < 16; ++t) {
            info[4 + t] = static_cast<std::uint8_t>(block.counts[t]);
        }
        std::copy(last_sequence.begin(), last_sequence.end(), info.begin() + 20);
        std::copy(languages.begin(), languages.end(), info.begin() + 28);
        for (std::size_t part = 0; part < 3; ++part) {
            std::array<std::uint8_t, 18> pack{};
            pack[0] = 0x8F;
            pack[1] = static_cast<std::uint8_t>(part);
            pack[3] = static_cast<std::uint8_t>(block.block->block << 4);
            std::copy_n(info.begin() + static_cast<std::ptrdiff_t>(part * 12), 12, pack.begin() + 4);
            finish_pack(pack, sequence++, out);
        }
    }
    return out;
}

/// Makes the R-W sub-channel data of the lead-in from CD-TEXT packs.
std::vector<std::uint8_t> cd_text_lead_in(std::span<const std::uint8_t> packs) {
    const std::size_t count = packs.size() / pack_size;
    if (count == 0) {
        return {};
    }
    const std::size_t sectors = std::lcm(count, std::size_t{4}) / 4;
    std::vector<std::uint8_t> out(sectors * 96);
    std::size_t next = 0;
    for (std::size_t s = 0; s < sectors; ++s) {
        std::array<std::uint8_t, 72> data{};
        for (std::size_t j = 0; j < 4; ++j) {
            std::copy_n(packs.begin() + static_cast<std::ptrdiff_t>(next * pack_size), pack_size,
                        data.begin() + static_cast<std::ptrdiff_t>(j * pack_size));
            next = (next + 1) % count;
        }
        // Each 3 bytes (24 bits) become 4 symbols of 6 bits, in bits 5 to 0 of 4 bytes.
        std::uint8_t* sector = out.data() + s * 96;
        for (std::size_t i = 0; i < 24; ++i) {
            const std::uint8_t a = data[i * 3];
            const std::uint8_t b = data[i * 3 + 1];
            const std::uint8_t c = data[i * 3 + 2];
            sector[i * 4] = static_cast<std::uint8_t>(a >> 2U);
            sector[i * 4 + 1] = static_cast<std::uint8_t>(((a & 0x03U) << 4U) | (b >> 4U));
            sector[i * 4 + 2] = static_cast<std::uint8_t>(((b & 0x0FU) << 2U) | (c >> 6U));
            sector[i * 4 + 3] = static_cast<std::uint8_t>(c & 0x3FU);
        }
    }
    return out;
}

/// Reads the response of READ TOC format 5.
Result<CdText> parse_cd_text(std::span<const std::uint8_t> response) {
    if (response.size() < 4) {
        return fail(ErrorCode::parse, "The CD-TEXT response is shorter than its header");
    }
    const std::size_t length =
        std::min<std::size_t>(((std::size_t{response[0]} << 8U) | response[1]) + 2U, response.size());
    if (length < 4) {
        return fail(ErrorCode::parse, "The CD-TEXT response has a bad length");
    }
    CdText out;
    std::vector<Pack> packs;
    for (std::size_t i = 4; i + pack_size <= length; i += pack_size) {
        const auto p = response.subspan(i, pack_size);
        const auto stored = static_cast<std::uint16_t>(~((unsigned{p[16]} << 8U) | p[17]));
        if (crc16_ccitt(p.first(16)) != stored) {
            ++out.bad_packs;
            continue;
        }
        Pack pack;
        pack.type = p[0];
        pack.track = p[1] & 0x7F;
        pack.sequence = p[2];
        pack.block = (p[3] >> 4U) & 0x07;
        pack.dbcc = (p[3] & 0x80U) != 0;
        std::copy(p.begin() + 4, p.begin() + 16, pack.text.begin());
        packs.push_back(pack);
    }
    std::stable_sort(packs.begin(), packs.end(), [](const Pack& a, const Pack& b) { return a.sequence < b.sequence; });

    std::map<int, CdTextBlock> blocks;
    // The size information (8Fh): three packs of 12 bytes in each block.
    std::map<int, std::array<std::uint8_t, 36>> size_info;
    for (const auto& pack : packs) {
        if (pack.type == 0x8F && pack.track <= 2) {
            auto& info = size_info[pack.block];
            std::copy(pack.text.begin(), pack.text.end(), info.begin() + static_cast<std::ptrdiff_t>(pack.track) * 12);
        }
    }
    for (const auto& [number, info] : size_info) {
        CdTextBlock& block = blocks[number];
        block.block = number;
        block.charset = info[0];
        block.first_track = std::max<int>(info[1], 1);
        block.language = info[static_cast<std::size_t>(28 + number)];
    }

    // The text of each pack type is one stream of NUL-terminated strings, from the track of its first pack.
    std::map<std::pair<int, int>, std::pair<int, std::string>> streams;  // (block, type) -> (first track, bytes)
    std::map<int, bool> dbcc;
    for (const auto& pack : packs) {
        if (pack.type < 0x80 || pack.type > 0x8E) {
            continue;
        }
        dbcc[pack.block] = dbcc[pack.block] || pack.dbcc;
        auto [it, added] = streams.try_emplace({pack.block, pack.type}, pack.track, std::string{});
        it->second.second.append(reinterpret_cast<const char*>(pack.text.data()), pack.text.size());
    }
    for (auto& [key, stream] : streams) {
        const auto [number, type] = key;
        if (dbcc[number]) {
            continue;
        }
        CdTextBlock& block = blocks[number];
        block.block = number;
        const std::string& bytes = stream.second;
        if (type == 0x86) {
            block.disc_id = latin1_to_utf8(bytes.substr(0, bytes.find('\0')));
            continue;
        }
        if (type == 0x87) {
            if (bytes.size() >= 2) {
                block.genre_code = (static_cast<unsigned char>(bytes[0]) << 8U) | static_cast<unsigned char>(bytes[1]);
                const std::string rest = bytes.substr(2);
                block.genre_text = latin1_to_utf8(rest.substr(0, rest.find('\0')));
            }
            continue;
        }
        int track = stream.first;
        std::string previous;
        std::size_t start = 0;
        while (start < bytes.size()) {
            const std::size_t end = bytes.find('\0', start);
            if (end == std::string::npos) {
                break;  // Padding or a cut string at the end.
            }
            std::string text = bytes.substr(start, end - start);
            if (text == "\t") {
                text = previous;
            }
            if (text.empty()) {
                ++track;  // No text for this track, or padding after the last string.
                start = end + 1;
                continue;
            }
            if (std::string* target = field_of(entry_of(block, track), type)) {
                *target = block.charset == 0x01 || type == 0x8E ? text : latin1_to_utf8(text);
            }
            previous = text;
            start = end + 1;
            ++track;
        }
    }
    for (auto& [number, block] : blocks) {
        if (!dbcc[number]) {
            out.blocks.push_back(std::move(block));
        }
    }
    return out;
}

}  // namespace dc::cd
