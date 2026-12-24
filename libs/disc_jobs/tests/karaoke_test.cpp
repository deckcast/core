// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/disc_jobs/karaoke.hpp>
#include "raw_disc.hpp"
#include "test_files.hpp"

#include <algorithm>
#include <atomic>

namespace dc::disc_jobs {
namespace {

using test::RawDisc;
using test::TestDir;

constexpr s32 kSectors = 3000;

/// Makes a TOC of two audio tracks: 0 to 1500 and 1500 to the end.
cd::Toc two_tracks() {
    cd::Toc toc;
    cd::TocTrack t1;
    t1.number = 1;
    cd::TocTrack t2;
    t2.number = 2;
    t2.lba = 1500;
    toc.tracks = {t1, t2};
    toc.leadout = kSectors;
    return toc;
}

/// Gives the packs of sectors first to end of all packs.
std::vector<u8> packs_of(const std::vector<u8>& packs, s32 first, s32 end) {
    return {packs.begin() + first * 96, packs.begin() + end * 96};
}

/// Checks the detection in the raw sub-channel, the fallback to R-W data, and a disc with no CD+G.
TEST(Karaoke, DetectsCdg) {
    const auto packs = test::make_cdg_packs(kSectors);
    RawDisc raw(kSectors);
    raw.set_subchannel(cd::encode_rw(packs, cd::RwLayout::swap_delay));
    auto found = detect_cdg(raw, two_tracks());
    ASSERT_TRUE(found.has_value());
    EXPECT_EQ(found->subchannel, cd::SubchannelMode::raw);
    EXPECT_EQ(found->layout, cd::RwLayout::swap_delay);
    EXPECT_GT(found->cdg_packs, 100U);

    RawDisc rw_only(kSectors);
    rw_only.refuse_raw_subchannel();
    rw_only.set_subchannel({}, packs);
    found = detect_cdg(rw_only, two_tracks());
    ASSERT_TRUE(found.has_value());
    EXPECT_EQ(found->subchannel, cd::SubchannelMode::rw);
    EXPECT_EQ(found->layout, cd::RwLayout::packs);

    RawDisc plain(kSectors);
    EXPECT_FALSE(detect_cdg(plain, two_tracks()).has_value());
    RawDisc no_sub(kSectors);
    no_sub.refuse_raw_subchannel();
    EXPECT_FALSE(detect_cdg(no_sub, two_tracks()).has_value());
}

/// Checks that the .cdg file of each track holds the packs of its sectors.
TEST(Karaoke, WritesACdgFileForEachTrack) {
    TestDir dir;
    const auto packs = test::make_cdg_packs(kSectors);
    RawDisc raw(kSectors);
    raw.set_subchannel(cd::encode_rw(packs, cd::RwLayout::channel_delay_swap));
    const auto format = detect_cdg(raw, two_tracks());
    ASSERT_TRUE(format.has_value());
    EXPECT_EQ(format->layout, cd::RwLayout::channel_delay_swap);
    // Track 2 has a pregap of 100 sectors at the end of the file of track 1.
    const std::vector<TrackFile> files{{0, 1, 0, 1400, 0, 0}, {1, 2, 1400, kSectors, 1500, 100}};
    const std::vector<std::filesystem::path> outputs{cdg_file_for(dir.path() / "01 One.flac"),
                                                     cdg_file_for(dir.path() / "02 Two.flac")};
    EXPECT_EQ(outputs[0].filename(), "01 One.cdg");
    std::vector<f64> last(2, 0.0);
    auto report = rip_cdg(raw, two_tracks(), *format, files, outputs, {}, [&](usize f, f64 p) { last[f] = p; });
    ASSERT_TRUE(report.ok()) << report.error().message;
    ASSERT_EQ(report.value().tracks.size(), 2U);
    EXPECT_EQ(report.value().dropped(), 0);
    EXPECT_EQ(report.value().tracks[0].packs, 1400 * 4);
    EXPECT_GT(report.value().tracks[0].cdg_packs, 1000);
    EXPECT_EQ(test::read_file(outputs[0]), packs_of(packs, 0, 1400));
    // The last 7 packs of the disc have their delayed symbols in the lead-out, so they are zero.
    auto expected = packs_of(packs, 1400, kSectors);
    std::fill(expected.end() - 7 * 24, expected.end(), u8{0});
    EXPECT_EQ(test::read_file(outputs[1]), expected);
    EXPECT_DOUBLE_EQ(last[0], 1.0);
    EXPECT_DOUBLE_EQ(last[1], 1.0);
}

/// Checks that a bad read of the sub-channel is repaired by a new read, and that a sub-channel that
/// is always bad gives zero packs.
TEST(Karaoke, RepairsAndDropsBadPacks) {
    TestDir dir;
    const auto packs = test::make_cdg_packs(kSectors);
    RawDisc raw(kSectors);
    raw.set_subchannel(cd::encode_rw(packs, cd::RwLayout::packs));
    const CdgFormat format{cd::SubchannelMode::raw, cd::RwLayout::packs, 0};
    raw.wrong_subchannel(100, 1);
    raw.wrong_subchannel(800, -1);
    const std::vector<TrackFile> files{{0, 1, 0, 1500, 0, 0}};
    const std::vector<std::filesystem::path> outputs{dir.path() / "01.cdg"};
    auto report = rip_cdg(raw, two_tracks(), format, files, outputs);
    ASSERT_TRUE(report.ok()) << report.error().message;
    const auto& t = report.value().tracks[0];
    EXPECT_EQ(t.repaired, 1);
    EXPECT_EQ(t.dropped, 1);
    const auto file = test::read_file(outputs[0]);
    ASSERT_EQ(file.size(), 1500U * 96);
    EXPECT_TRUE(std::equal(file.begin(), file.begin() + 800 * 96, packs.begin()));
    // Byte 30 of the sector is in pack 1 of sector 800.
    const usize bad = (800 * 4 + 1) * 24;
    EXPECT_TRUE(std::all_of(file.begin() + static_cast<ssize>(bad), file.begin() + static_cast<ssize>(bad + 24),
                            [](u8 b) { return b == 0; }));
}

/// Makes MIDI packs for sectors sectors: a note on and a note off every 30 packs (0.1 s), with
/// running status, and zero packs between them.
std::vector<u8> make_midi_packs(s32 sectors) {
    std::vector<cd::MidiByte> bytes;
    const auto count = static_cast<u64>(sectors) * 4;
    for (u64 p = 0; p + 30 < count; p += 30) {
        const auto note = static_cast<u8>(48 + p / 30 % 24);
        bytes.push_back({p, 0x90});
        bytes.push_back({p, note});
        bytes.push_back({p, 100});
        bytes.push_back({p + 15, note});
        bytes.push_back({p + 15, 0});
    }
    return cd::pack_midi(bytes, count);
}

/// Checks that the detection finds CD+EG and CD+MIDI packs among CD+G packs, and a disc with only
/// MIDI data.
TEST(Karaoke, DetectsEgAndMidi) {
    auto packs = test::make_cdg_packs(kSectors);
    const auto midi = make_midi_packs(kSectors);
    for (usize p = 0; p < packs.size() / cd::cdg_pack_bytes; ++p) {
        auto pack = std::span<u8>(packs).subspan(p * cd::cdg_pack_bytes, cd::cdg_pack_bytes);
        if (midi[p * cd::cdg_pack_bytes] != 0) {
            std::copy_n(midi.begin() + static_cast<ssize>(p * cd::cdg_pack_bytes), cd::cdg_pack_bytes, pack.begin());
        } else if (p % 8 == 0) {
            std::fill(pack.begin(), pack.end(), u8{0});
            pack[0] = cd::cdeg_command;
            pack[1] = 3;  // Memory control: the 1-plane state.
            pack[4] = 3;
            pack[5] = 3;
            cd::cdg_add_parity(pack);
        }
    }
    RawDisc raw(kSectors);
    raw.set_subchannel(cd::encode_rw(packs, cd::RwLayout::swap_delay));
    auto found = detect_cdg(raw, two_tracks());
    ASSERT_TRUE(found.has_value());
    EXPECT_EQ(found->layout, cd::RwLayout::swap_delay);
    EXPECT_GT(found->cdg_packs, 0U);
    EXPECT_GT(found->eg_packs, 0U);
    EXPECT_GT(found->midi_packs, 0U);
    EXPECT_TRUE(found->graphics());
    EXPECT_EQ(found->kind(), "CD+EG and CD+MIDI");

    RawDisc midi_only(kSectors);
    midi_only.set_subchannel(cd::encode_rw(midi, cd::RwLayout::delay_swap));
    found = detect_cdg(midi_only, two_tracks());
    ASSERT_TRUE(found.has_value());
    EXPECT_EQ(found->layout, cd::RwLayout::delay_swap);
    EXPECT_EQ(found->cdg_packs + found->eg_packs, 0U);
    EXPECT_FALSE(found->graphics());
    EXPECT_EQ(found->kind(), "CD+MIDI");
    EXPECT_EQ(CdgFormat{}.kind(), "CD+G");
}

/// Checks that a CD+MIDI disc gives a .mid file for each track and no .cdg files, with the time of
/// the first sector of each track file at 0.
TEST(Karaoke, WritesAMidiFileForEachTrack) {
    TestDir dir;
    const auto packs = make_midi_packs(kSectors);
    RawDisc raw(kSectors);
    raw.set_subchannel(cd::encode_rw(packs, cd::RwLayout::swap_delay));
    const auto format = detect_cdg(raw, two_tracks());
    ASSERT_TRUE(format.has_value());
    const std::vector<TrackFile> files{{0, 1, 0, 1400, 0, 0}, {1, 2, 1400, kSectors, 1500, 100}};
    const std::vector<std::filesystem::path> outputs{cdg_file_for(dir.path() / "01 One.flac"),
                                                     cdg_file_for(dir.path() / "02 Two.flac")};
    auto report = rip_cdg(raw, two_tracks(), *format, files, outputs);
    ASSERT_TRUE(report.ok()) << report.error().message;
    ASSERT_EQ(report.value().tracks.size(), 2U);
    EXPECT_EQ(report.value().cdg_files(), 0U);
    EXPECT_EQ(report.value().midi_files(), 2U);
    EXPECT_EQ(report.value().dropped(), 0);
    EXPECT_FALSE(std::filesystem::exists(outputs[0]));
    for (usize f = 0; f < 2; ++f) {
        const auto& t = report.value().tracks[f];
        EXPECT_EQ(t.midi_file, midi_file_for(dir.path() / (f == 0 ? "01 One.flac" : "02 Two.flac")));
        EXPECT_GT(t.midi_packs, 0);
        EXPECT_EQ(t.cdg_packs, 0);
        auto track_packs = packs_of(packs, files[f].first, files[f].end);
        if (f == 1) {
            // The last 7 packs of the disc have their delayed symbols in the lead-out.
            std::fill(track_packs.end() - 7 * 24, track_packs.end(), u8{0});
        }
        const auto bytes = cd::extract_midi(track_packs);
        EXPECT_EQ(t.midi_bytes, static_cast<s64>(bytes.size()));
        EXPECT_EQ(test::read_file(t.midi_file), cd::midi_to_smf(bytes, track_packs.size() / cd::cdg_pack_bytes));
    }
    // The .mid files exist now: a second rip without overwrite fails.
    EXPECT_EQ(rip_cdg(raw, two_tracks(), *format, files, outputs).error().code, ErrorCode::conflict);
}

/// Checks the errors: files that exist, a wrong number of outputs, a read error, and cancel.
TEST(Karaoke, Errors) {
    TestDir dir;
    RawDisc raw(kSectors);
    const CdgFormat format{};
    const std::vector<TrackFile> files{{0, 1, 0, 1500, 0, 0}};
    const std::vector<std::filesystem::path> outputs{dir.path() / "01.cdg"};
    EXPECT_EQ(rip_cdg(raw, two_tracks(), format, files, {}).error().code, ErrorCode::invalid_argument);
    std::ofstream(outputs[0]) << "old";
    EXPECT_EQ(rip_cdg(raw, two_tracks(), format, files, outputs).error().code, ErrorCode::conflict);
    CdgSettings overwrite;
    overwrite.overwrite = true;
    raw.fail_always(10);
    EXPECT_EQ(rip_cdg(raw, two_tracks(), format, files, outputs, overwrite).error().code, ErrorCode::io);
    std::atomic<bool> cancel{true};
    EXPECT_EQ(rip_cdg(raw, two_tracks(), format, files, outputs, overwrite, {}, &cancel).error().code,
              ErrorCode::conflict);
}

}  // namespace
}  // namespace dc::disc_jobs
