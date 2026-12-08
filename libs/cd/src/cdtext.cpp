// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/cd/cdtext.hpp>
#include <deckcast/cd/crc.hpp>

#include <algorithm>
#include <array>
#include <map>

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

}  // namespace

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
