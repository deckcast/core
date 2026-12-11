// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/control/serato_import.hpp>

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>

namespace {

using dc::ErrorCode;
using dc::control::ButtonMode;
using dc::control::ControlId;
using dc::control::ControlKind;
using dc::control::Encoding;
using dc::control::import_serato_folder;
using dc::control::import_serato_xml;
using dc::control::SeratoImportOptions;

/// A small Serato MIDI preset, written for these tests.
constexpr const char* preset = R"(<midi app="test">
  <control channel="1" event_type="Note On" control="11">
    <userio event="click">
      <play deck_set="Default" deck_id="0" slot_id="0">
        <translation action_on="press" behaviour="toggle"/>
      </play>
    </userio>
    <userio event="output">
      <play deck_set="Default" deck_id="0" slot_id="0">
        <translation action_on="any"><alias name="on" value="100"/><alias name="off" value="1"/></translation>
      </play>
      <play deck_set="Default" deck_id="0" slot_id="0">
        <translation action_on="any"><alias name="on" value="100"/><alias name="off" value="1"/></translation>
      </play>
    </userio>
  </control>
  <control channel="2" event_type="Control Change" control="20">
    <userio event="click">
      <cue_point deck_set="Default" deck_id="1" slot_id="3">
        <translation action_on="any" behaviour="explicit"/>
      </cue_point>
    </userio>
  </control>
  <control channel="1" event_type="Note On" control="11">
    <userio event="click">
      <play deck_set="Default" deck_id="0" slot_id="0"><translation action_on="press" behaviour="toggle"/></play>
    </userio>
  </control>
  <control channel="1" event_type="Note On" control="11">
    <userio event="click">
      <censor deck_set="Default" deck_id="0" slot_id="0"><translation action_on="any" behaviour="explicit"/></censor>
    </userio>
  </control>
  <control channel="3" event_type="Pitch Bend" control="0"/>
  <control channel="0" event_type="Note On" control="5"/>
  <control channel="4" event_type="Control Change" control="7">
    <userio event="slider"><gain deck_id="0" slot_id="0"/></userio>
  </control>
</midi>)";

/// Reads buttons, toggles, slots, lights, repeated controls and the parts that are skipped.
TEST(SeratoImport, ReadsControls) {
    SeratoImportOptions options;
    options.actions = {{"play", "deck.play"}};
    const auto result = import_serato_xml(preset, "Test Mixer", options);
    ASSERT_TRUE(result) << result.error().message;
    const auto& p = result.value().preset;
    EXPECT_EQ(p.name, "Test Mixer");
    EXPECT_EQ(p.device, "Test Mixer");
    ASSERT_EQ(p.bindings.size(), 2U);
    EXPECT_EQ(p.bindings[0].action, "deck.play");
    EXPECT_EQ(p.bindings[0].target, 0);
    EXPECT_EQ(p.bindings[0].control, (ControlId{ControlKind::note, 0, 11}));
    EXPECT_EQ(p.bindings[0].encoding, Encoding::button);
    EXPECT_EQ(p.bindings[0].mode, ButtonMode::toggle);
    EXPECT_EQ(p.bindings[1].action, "serato.cue_point.3");
    EXPECT_EQ(p.bindings[1].target, 1);
    EXPECT_EQ(p.bindings[1].control, (ControlId{ControlKind::cc, 1, 20}));
    EXPECT_EQ(p.bindings[1].mode, ButtonMode::momentary);

    // The two equal outputs give one light.
    ASSERT_EQ(p.lights.size(), 1U);
    EXPECT_EQ(p.lights[0].action, "deck.play");
    EXPECT_EQ(p.lights[0].on, 100);
    EXPECT_EQ(p.lights[0].off, 1);

    // The equal repeat of play is skipped with no note. The others each give a note.
    const auto& notes = result.value().notes;
    ASSERT_EQ(notes.size(), 4U);
    EXPECT_NE(notes[0].find("Control 4"), std::string::npos);
    EXPECT_NE(notes[1].find("Pitch Bend"), std::string::npos);
    EXPECT_NE(notes[2].find("not valid"), std::string::npos);
    EXPECT_NE(notes[3].find("slider"), std::string::npos);
}

/// Skips unmapped functions and refuses text that is not a preset.
TEST(SeratoImport, OptionsAndErrors) {
    SeratoImportOptions options;
    options.actions = {{"play", "deck.play"}};
    options.keep_unmapped = false;
    const auto result = import_serato_xml(preset, "X", options);
    ASSERT_TRUE(result);
    EXPECT_EQ(result.value().preset.bindings.size(), 1U);

    EXPECT_EQ(import_serato_xml("not xml <", "X").error().code, ErrorCode::parse);
    EXPECT_EQ(import_serato_xml("<other/>", "X").error().code, ErrorCode::parse);
    const auto empty = import_serato_xml("<midi/>", "X");
    ASSERT_TRUE(empty);
    EXPECT_TRUE(empty.value().preset.bindings.empty());
}

/// Reads the XML files of a folder and names each preset after its file.
TEST(SeratoImport, Folder) {
    const auto dir = std::filesystem::path(::testing::TempDir()) / "serato_import_test";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    std::ofstream(dir / "B Mixer.xml") << preset;
    std::ofstream(dir / "A Pad.XML") << "<midi/>";
    std::ofstream(dir / "notes.txt") << "not a preset";

    const auto all = import_serato_folder(dir);
    ASSERT_TRUE(all);
    ASSERT_EQ(all.value().size(), 2U);
    EXPECT_EQ(all.value()[0].result.value().preset.device, "A Pad");
    EXPECT_EQ(all.value()[1].result.value().preset.device, "B Mixer");
    EXPECT_EQ(dc::control::import_serato_file(dir / "missing.xml").error().code, ErrorCode::not_found);
    EXPECT_EQ(import_serato_folder(dir / "missing").error().code, ErrorCode::not_found);
    std::filesystem::remove_all(dir);
}

}  // namespace
