// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "cd_test_util.hpp"

#include <deckcast/cd/cdtext.hpp>

#include <gtest/gtest.h>

#include <string>

namespace dc::cd {
namespace {

/// Makes CD-TEXT responses pack by pack.
class PackWriter {
public:
    /// Adds the packs of one text type: the text is cut into packs of 12 bytes.
    void text(int type, int first_track, const std::string& stream, int block = 0, bool dbcc = false) {
        int track = first_track;
        std::size_t consumed = 0;
        for (std::size_t i = 0; i < stream.size(); i += 12) {
            std::string part = stream.substr(i, 12);
            part.resize(12, '\0');
            add(type, track, block, dbcc, part);
            // The track of the next pack is the track of its first character.
            for (std::size_t k = i; k < i + 12 && k < stream.size(); ++k, ++consumed) {
                if (stream[k] == '\0') {
                    ++track;
                }
            }
        }
    }

    /// Adds the three size information packs of a block.
    void size_info(int block, int charset, int first, int last, int language) {
        std::string info(36, '\0');
        info[0] = static_cast<char>(charset);
        info[1] = static_cast<char>(first);
        info[2] = static_cast<char>(last);
        info[static_cast<std::size_t>(28 + block)] = static_cast<char>(language);
        for (int p = 0; p < 3; ++p) {
            add(0x8F, p, block, false, info.substr(static_cast<std::size_t>(p) * 12, 12));
        }
    }

    /// Gives the response with its header. A pack index in corrupt gets a bad CRC.
    std::vector<std::uint8_t> response(int corrupt = -1) const {
        std::vector<std::uint8_t> out{0, 0, 0, 0};
        for (std::size_t i = 0; i < packs_.size(); ++i) {
            auto pack = packs_[i];
            if (static_cast<int>(i) == corrupt) {
                pack[5] ^= 0xFF;
            }
            out.insert(out.end(), pack.begin(), pack.end());
        }
        test::set_length(out);
        return out;
    }

private:
    /// Adds one pack with its CRC.
    void add(int type, int track, int block, bool dbcc, const std::string& text12) {
        std::vector<std::uint8_t> pack{static_cast<std::uint8_t>(type), static_cast<std::uint8_t>(track),
                                       static_cast<std::uint8_t>(sequence_++),
                                       static_cast<std::uint8_t>((dbcc ? 0x80 : 0) | (block << 4))};
        pack.insert(pack.end(), text12.begin(), text12.end());
        test::put_crc(pack);
        packs_.push_back(pack);
    }

    int sequence_{0};
    std::vector<std::vector<std::uint8_t>> packs_;
};

/// Titles and performers of the album and the tracks, with a TAB for a repeated performer.
TEST(CdText, ReadsAlbumAndTracks) {
    PackWriter writer;
    writer.text(0x80, 0, std::string("Night Signals\0Opening\0Static\0", 29));
    writer.text(0x81, 0, std::string("Ada Vale\0Ada Vale\0\t\0", 20));
    writer.text(0x8E, 0, std::string("5012345678900\0GBAAA9800001\0\0", 29));
    writer.size_info(0, 0x00, 1, 2, 0x09);
    const auto text = parse_cd_text(writer.response());
    ASSERT_TRUE(text.ok()) << text.error().message;
    EXPECT_EQ(text.value().bad_packs, 0);
    ASSERT_EQ(text.value().blocks.size(), 1U);
    const CdTextBlock& block = text.value().blocks[0];
    EXPECT_EQ(block.language, 0x09);
    EXPECT_EQ(block.album.title, "Night Signals");
    EXPECT_EQ(block.album.performer, "Ada Vale");
    EXPECT_EQ(block.album.code, "5012345678900");
    ASSERT_EQ(block.tracks.size(), 2U);
    EXPECT_EQ(block.tracks[0].title, "Opening");
    EXPECT_EQ(block.tracks[1].title, "Static");
    EXPECT_EQ(block.tracks[1].performer, "Ada Vale");
    EXPECT_EQ(block.tracks[0].code, "GBAAA9800001");
}

/// ISO 8859-1 text becomes UTF-8.
TEST(CdText, ConvertsLatin1) {
    PackWriter writer;
    writer.text(0x80, 0, std::string("Caf\xE9\0", 5));
    writer.size_info(0, 0x00, 1, 1, 0x09);
    const auto text = parse_cd_text(writer.response());
    ASSERT_TRUE(text.ok());
    EXPECT_EQ(text.value().blocks[0].album.title, "Caf\xC3\xA9");
}

/// Packs with a bad CRC are counted and skipped; double-byte blocks are skipped.
TEST(CdText, SkipsBadPacksAndDoubleByteBlocks) {
    PackWriter writer;
    writer.text(0x80, 0, std::string("Album\0", 6));
    writer.text(0x81, 0, std::string("Artist\0", 7));
    writer.text(0x80, 0, std::string("\x82\xA0\0\0", 4), 1, true);
    const auto text = parse_cd_text(writer.response(1));
    ASSERT_TRUE(text.ok());
    EXPECT_EQ(text.value().bad_packs, 1);
    ASSERT_EQ(text.value().blocks.size(), 1U);
    EXPECT_EQ(text.value().blocks[0].album.title, "Album");
    EXPECT_EQ(text.value().blocks[0].album.performer, "");
}

/// The genre pack gives a code and text; an empty response has no blocks.
TEST(CdText, ReadsGenre) {
    PackWriter writer;
    writer.text(0x87, 0,
                std::string("\x00\x19"
                            "Electronic\0",
                            13));
    const auto text = parse_cd_text(writer.response());
    ASSERT_TRUE(text.ok());
    EXPECT_EQ(text.value().blocks[0].genre_code, 0x19);
    EXPECT_EQ(text.value().blocks[0].genre_text, "Electronic");
    EXPECT_TRUE(parse_cd_text(std::vector<std::uint8_t>{0, 2, 0, 0}).value().blocks.empty());
    EXPECT_FALSE(parse_cd_text(std::vector<std::uint8_t>{0}).ok());
}

}  // namespace
}  // namespace dc::cd
