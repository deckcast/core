// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Tests of CD+EG and CD+MIDI: the clean-room test vectors in tests/subcode, and the MIDI writer.

#include <gtest/gtest.h>

#include <deckcast/base/crypto.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/cd/cdg.hpp>
#include <deckcast/cd/subcode_modes.hpp>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace dc::cd {
namespace {

/// Reads a file of the test vectors.
std::vector<u8> vector_file(const std::string& name) {
    std::ifstream in(std::string(DC_CD_SUBCODE_VECTORS) + "/" + name, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

/// Gives the SHA-256 of bytes as lower-case hex.
std::string sha(std::span<const u8> data) {
    Sha256 h;
    h.update(data);
    const auto digest = h.finish();
    return to_hex(digest);
}

/// Gives the SHA-256 of a colour table, 3 bytes for each entry.
template <usize N>
std::string clut_sha(const std::array<SubcodeColor, N>& clut) {
    std::vector<u8> bytes;
    for (const auto& c : clut) {
        bytes.insert(bytes.end(), c.begin(), c.end());
    }
    return sha(bytes);
}

/// Decodes the raw R-W of a vector (interleaved: the swap, then the delay), and counts the packs
/// that differ from those of its .cdg file, which has no errors.
std::vector<u8> vector_packs(const std::string& name, usize changed = 0) {
    const auto raw = vector_file(name + ".rw96");
    const auto cdg = vector_file(name + ".packs.cdg");
    EXPECT_FALSE(raw.empty()) << name;
    auto packs = decode_rw(raw, RwLayout::swap_delay);
    EXPECT_EQ(packs.size(), cdg.size()) << name;
    usize differ = 0;
    for (usize p = 0; p + cdg_pack_bytes <= std::min(packs.size(), cdg.size()); p += cdg_pack_bytes) {
        differ += std::equal(packs.begin() + static_cast<std::ptrdiff_t>(p),
                             packs.begin() + static_cast<std::ptrdiff_t>(p + cdg_pack_bytes),
                             cdg.begin() + static_cast<std::ptrdiff_t>(p))
                      ? 0U
                      : 1U;
    }
    EXPECT_EQ(differ, changed) << name;
    return packs;
}

/// Gives the timed bytes as pairs, for comparison.
std::vector<std::pair<u64, u8>> pairs(const std::vector<MidiByte>& bytes) {
    std::vector<std::pair<u64, u8>> out;
    for (const auto& b : bytes) {
        out.emplace_back(b.pack, b.value);
    }
    return out;
}

/// The MIDI stream of the MIDI vector: the pack and the value of each byte.
const std::vector<std::pair<u64, u8>> v3_stream = {
    {0, 192},  {0, 5},    {0, 144},  {0, 60},   {0, 100},   {0, 64},   {0, 100},  {0, 67},   {0, 100},  {30, 128},
    {30, 60},  {30, 0},   {30, 144}, {30, 64},  {30, 0},    {30, 144}, {30, 67},  {30, 0},   {60, 176}, {60, 7},
    {60, 90},  {60, 240}, {61, 126}, {61, 127}, {61, 9},    {61, 1},   {61, 247}, {61, 145}, {61, 72},  {61, 80},
    {90, 225}, {90, 248}, {90, 0},   {90, 72},  {120, 129}, {120, 72}, {120, 64}};

/// Checks the 256-colour picture: the 1-plane state with both memories and the full colour table.
TEST(SubcodeModes, EgOnePlaneVector) {
    const auto packs = vector_packs("v1_eg_1plane");
    const auto scan = scan_subcode(packs);
    EXPECT_EQ(scan.packs, 312U);
    EXPECT_EQ(scan.bad_packs, 0U);
    EXPECT_EQ(scan.good[0x00], 8U);
    EXPECT_EQ(scan.good[0x09], 126U);
    EXPECT_EQ(scan.good[0x0A], 178U);
    EXPECT_TRUE(scan.cdeg);
    EXPECT_FALSE(scan.cdg);
    EXPECT_FALSE(scan.midi);
    EXPECT_STREQ(subcode_kind(scan), "CD+EG");

    CdgScreen screen;
    EXPECT_EQ(screen.apply_all(packs), 0U);
    EXPECT_EQ(screen.display_mode(), 0);
    EXPECT_EQ(screen.work_mode(), 3);
    EXPECT_EQ(screen.border(0), 5);
    EXPECT_EQ(screen.border(1), 0);
    EXPECT_EQ(sha(screen.primary()), "d2bc218d4b105848b0eef999df642154092e943286045bbe300b397e26d81030");
    EXPECT_EQ(sha(screen.secondary()), "73ab9ecde27b0a0d3b2f31180051afac055ab3764dfd6fb4c5638e970b81e090");
    EXPECT_EQ(clut_sha(screen.clut256()), "276d43793b21f334cfad74f7473fa5e09d670c4c8944485a439b1d3c3f84ec01");

    std::vector<u8> rgb(cdg_width * cdg_height * 3);
    screen.render(rgb);
    EXPECT_EQ(sha(rgb).substr(0, 16), "01a13e82ac20e760");
}

/// Checks the 2-plane state: two pictures and tables, the mix, and the item 2 packs that the state
/// must ignore.
TEST(SubcodeModes, EgTwoPlaneMixVector) {
    const auto packs = vector_packs("v2_eg_2plane_mix");
    const auto scan = scan_subcode(packs);
    EXPECT_EQ(scan.good[0x09], 328U);
    EXPECT_EQ(scan.good[0x0A], 14U);
    EXPECT_STREQ(subcode_kind(scan), "CD+EG");

    CdgScreen screen;
    screen.apply_all(packs);
    EXPECT_EQ(screen.display_mode(), 3);
    EXPECT_EQ(screen.work_mode(), 2);
    EXPECT_EQ(screen.border(0), 1);
    EXPECT_EQ(screen.border(1), 3);
    EXPECT_EQ(sha(screen.primary()), "f86f020fd21b93df73f951214e401f3625e1ac411b031ba5c468742c4c8157ab");
    EXPECT_EQ(sha(screen.secondary()), "ab9ac1377c83eca27da6ea660e318409ba728380efb14e35f4e22b001f5ffff3");
    const std::array<SubcodeColor, 16> primary = {{{0, 7, 0},
                                                   {0, 7, 1},
                                                   {1, 6, 3},
                                                   {1, 6, 4},
                                                   {2, 5, 6},
                                                   {2, 5, 7},
                                                   {3, 4, 1},
                                                   {3, 4, 2},
                                                   {4, 3, 4},
                                                   {4, 3, 5},
                                                   {5, 2, 7},
                                                   {5, 2, 0},
                                                   {6, 1, 2},
                                                   {6, 1, 3},
                                                   {7, 0, 5},
                                                   {7, 0, 6}}};
    const std::array<SubcodeColor, 16> secondary = {{{0, 0, 8},
                                                     {5, 1, 8},
                                                     {10, 2, 8},
                                                     {15, 3, 8},
                                                     {4, 4, 8},
                                                     {9, 5, 8},
                                                     {14, 6, 8},
                                                     {3, 7, 8},
                                                     {8, 8, 8},
                                                     {13, 9, 8},
                                                     {2, 10, 8},
                                                     {7, 11, 8},
                                                     {12, 12, 8},
                                                     {1, 13, 8},
                                                     {6, 14, 8},
                                                     {11, 15, 8}}};
    EXPECT_EQ(screen.clut16(0), primary);
    EXPECT_EQ(screen.clut16(1), secondary);

    std::vector<u8> rgb(cdg_width * cdg_height * 3);
    screen.render(rgb);
    EXPECT_EQ(sha(rgb).substr(0, 16), "2683383e9f752119");
}

/// Checks the MIDI vector: the timed bytes and the Standard MIDI File.
TEST(SubcodeModes, MidiVector) {
    const auto packs = vector_packs("v3_midi");
    const auto scan = scan_subcode(packs);
    EXPECT_EQ(scan.good[0x18], 6U);
    EXPECT_EQ(scan.good[0x00], 162U);
    EXPECT_STREQ(subcode_kind(scan), "CD+MIDI");

    std::vector<usize> bad;
    const auto bytes = extract_midi(packs, &bad);
    EXPECT_TRUE(bad.empty());
    EXPECT_EQ(pairs(bytes), v3_stream);
    EXPECT_EQ(midi_to_smf(bytes, scan.packs), vector_file("v3_midi.expect.mid"));
    EXPECT_LE(midi_window_peak(packs), midi_window_safe_bytes);
}

/// Checks the mixed vector: graphics and MIDI on one track, with one pack that has bad parity.
TEST(SubcodeModes, EgAndMidiVector) {
    const auto packs = vector_packs("v4_eg_midi_mixed", 1);
    const auto scan = scan_subcode(packs);
    EXPECT_EQ(scan.packs, 424U);
    EXPECT_EQ(scan.bad, std::vector<usize>{412});
    EXPECT_EQ(scan.good[0x00], 114U);
    EXPECT_EQ(scan.good[0x18], 5U);
    EXPECT_STREQ(subcode_kind(scan), "CD+EG and CD+MIDI");

    CdgScreen screen;
    EXPECT_EQ(screen.apply_all(packs), 0U);  // The bad pack is a zero pack, not a graphics pack.
    EXPECT_EQ(sha(screen.primary()), "d2bc218d4b105848b0eef999df642154092e943286045bbe300b397e26d81030");
    EXPECT_EQ(sha(screen.secondary()), "73ab9ecde27b0a0d3b2f31180051afac055ab3764dfd6fb4c5638e970b81e090");

    const auto bytes = extract_midi(packs);
    EXPECT_EQ(bytes.size(), 37U);
    EXPECT_EQ(midi_to_smf(bytes, scan.packs), vector_file("v4_eg_midi_mixed.expect.mid"));
}

/// Checks that pack_midi() gives packs that extract_midi() reads back, within the rate rule, and
/// that a burst moves to later packs.
TEST(SubcodeModes, PackMidiRoundTrip) {
    std::vector<MidiByte> bytes;
    for (const auto& [pack, value] : v3_stream) {
        bytes.push_back({pack, value});
    }
    auto packs = pack_midi(bytes, 168);
    EXPECT_EQ(packs.size(), 168U * cdg_pack_bytes);
    EXPECT_EQ(pairs(extract_midi(packs)), v3_stream);
    EXPECT_EQ(midi_to_smf(extract_midi(packs), 168), vector_file("v3_midi.expect.mid"));

    // 300 bytes due at pack 0: 12 bytes per pack at most, and 110 in any 12 packs.
    std::vector<MidiByte> burst;
    for (usize i = 0; i < 300; ++i) {
        burst.push_back({0, static_cast<u8>(0xF8)});
    }
    packs = pack_midi(burst, 10);
    const auto back = extract_midi(packs);
    ASSERT_EQ(back.size(), 300U);
    EXPECT_LE(midi_window_peak(packs), midi_window_safe_bytes);
    EXPECT_GT(packs.size(), 10U * cdg_pack_bytes);
    for (usize i = 1; i < back.size(); ++i) {
        EXPECT_LE(back[i - 1].pack, back[i].pack);
    }
}

/// Checks the bit packing of a MIDI pack, and that a changed symbol makes the pack bad.
TEST(SubcodeModes, MidiPackLayout) {
    const std::vector<u8> bytes = {0x90, 0x3C, 0x64, 0xFF, 0x00, 0x81, 0x7F};
    std::vector<u8> pack(cdg_pack_bytes);
    make_midi_pack(bytes, pack);
    EXPECT_EQ(pack[0], cdmidi_command);
    EXPECT_EQ(pack[1], 7);
    // 0x90 0x3C 0x64 is 100100 000011 110001 100100.
    EXPECT_EQ(pack[4], 0x24);
    EXPECT_EQ(pack[5], 0x03);
    EXPECT_EQ(pack[6], 0x31);
    EXPECT_EQ(pack[7], 0x24);
    EXPECT_TRUE(cdg_parity_ok(pack));
    std::array<u8, midi_pack_max_bytes> out{};
    ASSERT_EQ(midi_pack_bytes(pack, out), bytes.size());
    EXPECT_TRUE(std::equal(bytes.begin(), bytes.end(), out.begin()));

    pack[9] ^= 0x04;
    std::vector<usize> bad;
    EXPECT_TRUE(extract_midi(pack, &bad).empty());
    EXPECT_EQ(bad, std::vector<usize>{0});
}

/// Checks the MIDI parser of the file writer: running status, a real-time byte inside a message,
/// a system common message, which ends running status, and a data byte without a status.
TEST(SubcodeModes, SmfParser) {
    const std::vector<MidiByte> bytes = {{0, 0x45}, {1, 0x90}, {1, 0x3C}, {2, 0xF8}, {2, 0x40}, {3, 0x3E}, {3, 0x41},
                                         {4, 0xF2}, {4, 0x01}, {4, 0x02}, {5, 0x40}, {6, 0xC1}, {6, 0x07}};
    const auto smf = midi_to_smf(bytes, 10);
    const std::vector<u8> track = {0x00, 0xFF, 0x51, 0x03, 0x0F, 0x42, 0x40, 0x02, 0x90, 0x3C, 0x40,
                                   0x01, 0x90, 0x3E, 0x41, 0x03, 0xC1, 0x07, 0x04, 0xFF, 0x2F, 0x00};
    ASSERT_EQ(smf.size(), 22U + track.size());
    EXPECT_TRUE(std::equal(track.begin(), track.end(), smf.begin() + 22));
}

/// Checks that a plain CD+G stream draws on the primary memory, with the 16-colour table, and that
/// a CD+G scroll moves the picture.
TEST(SubcodeModes, PlainCdgAndScroll) {
    CdgScreen screen;
    std::vector<u8> pack(cdg_pack_bytes, 0);
    pack[0] = cdg_command;
    pack[1] = 6;  // Write font.
    pack[4] = 2;  // Colour 0.
    pack[5] = 9;  // Colour 1.
    pack[6] = 1;  // Row.
    pack[7] = 1;  // Column.
    for (usize i = 8; i < 20; ++i) {
        pack[i] = 0x20;  // The leftmost pixel of each line.
    }
    screen.apply(pack);
    EXPECT_EQ(screen.primary()[12 * cdg_width + 6], 9);
    EXPECT_EQ(screen.primary()[12 * cdg_width + 7], 2);
    EXPECT_EQ(screen.secondary()[12 * cdg_width + 6], 0);

    std::fill(pack.begin(), pack.end(), u8{0});
    pack[0] = cdg_command;
    pack[1] = 20;    // Scroll with preset.
    pack[4] = 4;     // Fill colour.
    pack[5] = 0x10;  // 6 pixels right.
    screen.apply(pack);
    EXPECT_EQ(screen.primary()[12 * cdg_width + 12], 9);
    EXPECT_EQ(screen.primary()[12 * cdg_width + 0], 4);

    // An item 2 font does nothing before a memory control selects the 1-plane state.
    std::fill(pack.begin(), pack.end(), u8{0});
    pack[0] = cdeg_command;
    pack[1] = 6;
    pack[5] = 7;
    pack[8] = 0x3F;
    screen.apply(pack);
    EXPECT_EQ(screen.secondary()[0], 0);
}

}  // namespace
}  // namespace dc::cd
