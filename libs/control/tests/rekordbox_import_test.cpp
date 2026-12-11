// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/control/rekordbox_import.hpp>

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>

namespace {

using dc::ErrorCode;
using dc::control::ControlId;
using dc::control::ControlKind;
using dc::control::Encoding;
using dc::control::import_rekordbox_csv;
using dc::control::import_rekordbox_file;
using dc::control::import_rekordbox_folder;
using dc::control::RekordboxImportOptions;

/// A small mapping file in the format of rekordbox, written for these tests.
constexpr const char* mapping =
    "\xEF\xBB\xBF@file,1,TEST DJ-2\r\n"
    "#name,function,type,input,deck1,deck2,deck3,deck4,output,deck1,deck2,deck3,deck4,option,comment\r\n"
    "PlayPause,PlayPause,Button,900B,0,1,,,900B,0,1,,,Blink=500,Play\r\n"
    "Tempo,TempoSlider,KnobSliderHiRes,B000,0,1,,,,,,,,,\r\n"
    "Jog,JogPitchBend,JogRotate,B021,0,1,,,,,,,,RO,\r\n"
    "Browse,,Rotary,B640,,,,,,,,,,,\r\n"
    "Xfader,CrossFader,KnobSlider,B61F,,,,,,,,,,,\r\n"
    "Pad1,HotCue1,TestPad,9700,0,1,,,9700,0,1,,,,\r\n"
    "Meter,Level,Indicator,,,,,,B002,0,1,,,RO,\r\n"
    "Twice,Sync,Button,900B,0,,,,,,,,,,\r\n"
    "Odd,Odd,Strange,9001,0,,,,,,,,,,\r\n"
    "Bad,Bad,Button,ZZZZ,0,,,,,,,,,,\r\n";

/// Finds the binding of an action and a target, or null.
const dc::control::Binding* find(const dc::control::Preset& p, const std::string& action, int target) {
    for (const auto& b : p.bindings) {
        if (b.action == action && b.target == target) {
            return &b;
        }
    }
    return nullptr;
}

/// Reads the rows of each type, the deck columns, the lights and the skipped rows.
TEST(RekordboxImport, ReadsRows) {
    RekordboxImportOptions options;
    options.actions = {{"PlayPause", "deck.play"}, {"CrossFader", "mixer.crossfader"}};
    const auto result = import_rekordbox_csv(mapping, options);
    ASSERT_TRUE(result) << result.error().message;
    const auto& p = result.value().preset;
    EXPECT_EQ(p.name, "TEST DJ-2");
    EXPECT_EQ(p.device, "TEST DJ-2");

    const auto* play2 = find(p, "deck.play", 1);
    ASSERT_NE(play2, nullptr);
    EXPECT_EQ(play2->control, (ControlId{ControlKind::note, 1, 0x0B}));
    EXPECT_EQ(play2->encoding, Encoding::button);

    const auto* tempo = find(p, "rekordbox.TempoSlider", 0);
    ASSERT_NE(tempo, nullptr);
    EXPECT_EQ(tempo->control, (ControlId{ControlKind::cc14, 0, 0}));
    EXPECT_EQ(tempo->encoding, Encoding::absolute);

    const auto* jog = find(p, "rekordbox.JogPitchBend", 1);
    ASSERT_NE(jog, nullptr);
    EXPECT_EQ(jog->control, (ControlId{ControlKind::cc, 1, 0x21}));
    EXPECT_EQ(jog->encoding, Encoding::relative_offset);

    // No deck columns: the channel of the message, and no target. An empty function is the name.
    const auto* browse = find(p, "rekordbox.Browse", -1);
    ASSERT_NE(browse, nullptr);
    EXPECT_EQ(browse->control, (ControlId{ControlKind::cc, 6, 0x40}));
    EXPECT_EQ(browse->encoding, Encoding::relative_twos);
    ASSERT_NE(find(p, "mixer.crossfader", -1), nullptr);

    const auto* pad = find(p, "rekordbox.HotCue1", 0);
    ASSERT_NE(pad, nullptr);
    EXPECT_EQ(pad->control, (ControlId{ControlKind::note, 0, 0}));
    EXPECT_EQ(p.bindings.size(), 10U);

    // Lights: play and pad on two decks, and the meter with no input.
    ASSERT_EQ(p.lights.size(), 6U);
    EXPECT_EQ(p.lights[0].action, "deck.play");
    EXPECT_EQ(p.lights[0].control, (ControlId{ControlKind::note, 0, 0x0B}));
    EXPECT_EQ(p.lights[4].action, "rekordbox.Level");
    EXPECT_EQ(p.lights[5].control, (ControlId{ControlKind::cc, 1, 2}));

    // The second use of note 0B, the unknown type and the bad message are notes.
    const auto& notes = result.value().notes;
    ASSERT_EQ(notes.size(), 3U);
    EXPECT_NE(notes[0].find("Twice"), std::string::npos);
    EXPECT_NE(notes[1].find("Strange"), std::string::npos);
    EXPECT_NE(notes[2].find("Bad"), std::string::npos);
}

/// Skips unmapped functions, uses other encoder encodings, and refuses text that is not a mapping.
TEST(RekordboxImport, OptionsAndErrors) {
    RekordboxImportOptions options;
    options.actions = {{"PlayPause", "deck.play"}};
    options.keep_unmapped = false;
    options.rotary = Encoding::relative_sign;
    options.actions.emplace("Browse", "browser.scroll");
    const auto result = import_rekordbox_csv(mapping, options);
    ASSERT_TRUE(result);
    const auto& p = result.value().preset;
    EXPECT_EQ(p.bindings.size(), 3U);
    ASSERT_NE(find(p, "browser.scroll", -1), nullptr);
    EXPECT_EQ(find(p, "browser.scroll", -1)->encoding, Encoding::relative_sign);
    for (const auto& b : p.bindings) {
        EXPECT_EQ(b.action.rfind("rekordbox.", 0), std::string::npos);
    }

    EXPECT_EQ(import_rekordbox_csv("").error().code, ErrorCode::parse);
    EXPECT_EQ(import_rekordbox_csv("# only a comment\n").error().code, ErrorCode::parse);
    // A 14-bit control needs a controller of 0 to 31, and a fader cannot be a note.
    const auto odd =
        import_rekordbox_csv("@file,1,X\nA,A,KnobSliderHiRes,B040,0\nB,B,KnobSlider,9001,0\n,,Button,9002\n");
    ASSERT_TRUE(odd);
    EXPECT_TRUE(odd.value().preset.bindings.empty());
    EXPECT_EQ(odd.value().notes.size(), 3U);
    // A deck column that is not a channel.
    const auto deck = import_rekordbox_csv("@file,1,X\nA,A,Button,9001,16,1\n");
    ASSERT_TRUE(deck);
    EXPECT_EQ(deck.value().preset.bindings.size(), 1U);
    EXPECT_EQ(deck.value().notes.size(), 1U);
}

/// Reads deck columns with messages of their own, light ranges, settings and empty rows.
TEST(RekordboxImport, DeckMessagesAndLights) {
    const auto result = import_rekordbox_csv(
        "@file,1,X,,,\n"
        ",,,,,,,,,,,,,,\n"
        "Load,Load,Button,,9646,9647,,,,,,,,,\n"
        "Mono,Mono,Value,9F47,,,,,,,,,,RO,\n"
        "Level,Level,Value,B604,,,,,,,,,,RO,\n"
        "Interval,Interval,Parameter,FFF2,,,,,,,,,,Value=4,\n"
        "Ring,Ring,JogIndicator,,,,,,,BD00,BD01,,,RO;Min=1;Max=72,\n"
        "Fine,Fine,JogIndicatorHiRes,,,,,,,BB00,BB01,,,RO;Min=1;Max=135,\n");
    ASSERT_TRUE(result) << result.error().message;
    const auto& p = result.value().preset;
    EXPECT_EQ(p.name, "X");
    const auto* load2 = find(p, "rekordbox.Load", 1);
    ASSERT_NE(load2, nullptr);
    EXPECT_EQ(load2->control, (ControlId{ControlKind::note, 6, 0x47}));
    ASSERT_NE(find(p, "rekordbox.Mono", -1), nullptr);
    EXPECT_EQ(find(p, "rekordbox.Mono", -1)->encoding, Encoding::button);
    EXPECT_EQ(find(p, "rekordbox.Level", -1)->encoding, Encoding::absolute);
    EXPECT_EQ(p.bindings.size(), 4U);

    ASSERT_EQ(p.lights.size(), 2U);
    EXPECT_EQ(p.lights[1].control, (ControlId{ControlKind::cc, 13, 1}));
    EXPECT_EQ(p.lights[1].target, 1);
    EXPECT_TRUE(p.lights[1].scaled);
    EXPECT_EQ(p.lights[1].off, 1);
    EXPECT_EQ(p.lights[1].on, 72);

    // Only the 14-bit output is a note: the empty row and the setting are skipped with no note.
    ASSERT_EQ(result.value().notes.size(), 1U);
    EXPECT_NE(result.value().notes[0].find("14-bit"), std::string::npos);
}

/// Reads the files of a folder and names a preset with no device after its file.
TEST(RekordboxImport, Folder) {
    const auto dir = std::filesystem::path(::testing::TempDir()) / "rekordbox_import_test";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    std::ofstream(dir / "B DJ.midi.csv") << mapping;
    std::ofstream(dir / "A DJ.midi.csv") << "@file,1\nPlay,PlayPause,Button,9001,0\n";
    std::ofstream(dir / "notes.txt") << "not a mapping";
    std::ofstream(dir / "C DJ.midi.csv") << "";

    const auto all = import_rekordbox_folder(dir);
    ASSERT_TRUE(all);
    ASSERT_EQ(all.value().size(), 3U);
    EXPECT_EQ(all.value()[0].path.filename(), "A DJ.midi.csv");
    ASSERT_TRUE(all.value()[0].result);
    EXPECT_EQ(all.value()[0].result.value().preset.device, "A DJ");
    EXPECT_EQ(all.value()[1].result.value().preset.device, "TEST DJ-2");
    EXPECT_EQ(all.value()[2].result.error().code, ErrorCode::parse);

    EXPECT_EQ(import_rekordbox_file(dir / "missing.midi.csv").error().code, ErrorCode::not_found);
    EXPECT_EQ(import_rekordbox_folder(dir / "missing").error().code, ErrorCode::not_found);
    std::filesystem::remove_all(dir);
}

}  // namespace
