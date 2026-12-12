// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/control/preset.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <vector>

using dc::u16;
using dc::u8;

namespace {

using dc::ErrorCode;
using dc::control::Binding;
using dc::control::ButtonMode;
using dc::control::ControlKind;
using dc::control::Encoding;
using dc::control::Preset;

/// Makes an absolute binding of a control.
Binding cc_binding(const char* action, ControlKind kind, u8 channel, u16 number) {
    Binding b;
    b.action = action;
    b.control = {kind, channel, number};
    return b;
}

/// A preset with a modifier, bindings in two layers and lights.
constexpr const char* example = R"({
  "format": 1,
  "name": "Two decks",
  "device": "Example DJ",
  "modifiers": [{"layer": "shift", "control": {"type": "note", "channel": 1, "number": 63}}],
  "bindings": [
    {"action": "deck.play", "target": 0, "control": {"type": "note", "channel": 1, "number": 11}, "encoding": "button"},
    {"action": "deck.cue", "target": 0, "control": {"type": "note", "channel": 1, "number": 11}, "encoding": "button", "layer": "shift"},
    {"action": "deck.tempo", "target": 0, "control": {"type": "cc14", "channel": 1, "number": 0}, "soft_takeover": true, "invert": true},
    {"action": "deck.jog", "target": 0, "control": {"type": "cc", "channel": 1, "number": 33}, "encoding": "relative_offset", "sensitivity": 0.5},
    {"action": "fx.toggle", "control": {"type": "cc", "channel": 2, "number": 20}, "encoding": "button", "mode": "toggle"},
    {"action": "fx.mix", "control": {"type": "nrpn", "channel": 2, "number": 1000}},
    {"action": "crossfader", "control": {"type": "pitch_bend", "channel": 16}}
  ],
  "lights": [
    {"action": "deck.play", "target": 0, "control": {"type": "note", "channel": 1, "number": 11}, "on": 127, "off": 1},
    {"action": "deck.level", "target": 0, "control": {"type": "cc", "channel": 1, "number": 2}, "on": 100, "scaled": true}
  ]
})";

/// The example preset reads, and its JSON reads back the same.
TEST(Preset, ReadAndWrite) {
    auto preset = dc::control::parse_preset(example);
    ASSERT_TRUE(preset.ok()) << preset.error().message;
    const auto& p = preset.value();
    EXPECT_EQ(p.name, "Two decks");
    ASSERT_EQ(p.modifiers.size(), 1U);
    EXPECT_EQ(p.modifiers[0].layer, "shift");
    ASSERT_EQ(p.bindings.size(), 7U);
    EXPECT_EQ(p.bindings[1].layer, "shift");
    EXPECT_EQ(p.bindings[2].control.kind, ControlKind::cc14);
    EXPECT_TRUE(p.bindings[2].soft_takeover);
    EXPECT_TRUE(p.bindings[2].invert);
    EXPECT_EQ(p.bindings[2].encoding, Encoding::absolute);
    EXPECT_DOUBLE_EQ(p.bindings[3].sensitivity, 0.5);
    EXPECT_EQ(p.bindings[4].mode, ButtonMode::toggle);
    EXPECT_EQ(p.bindings[4].target, -1);
    EXPECT_EQ(p.bindings[4].control.channel, 1);
    EXPECT_EQ(p.bindings[5].control.number, 1000);
    EXPECT_EQ(p.bindings[6].control.channel, 15);
    ASSERT_EQ(p.lights.size(), 2U);
    EXPECT_EQ(p.lights[0].off, 1);
    EXPECT_TRUE(p.lights[1].scaled);
    auto again = dc::control::parse_preset(dc::control::preset_json(p));
    ASSERT_TRUE(again.ok()) << again.error().message;
    EXPECT_EQ(dc::control::preset_json(again.value()), dc::control::preset_json(p));
}

/// Wrong JSON and wrong values give errors.
TEST(Preset, Errors) {
    EXPECT_EQ(dc::control::parse_preset("[").error().code, ErrorCode::parse);
    EXPECT_EQ(dc::control::parse_preset(R"({"format": 2})").error().code, ErrorCode::unsupported);
    EXPECT_EQ(dc::control::parse_preset(R"({"name": 5})").error().code, ErrorCode::parse);
    EXPECT_EQ(dc::control::parse_preset(R"({"bindings": {}})").error().code, ErrorCode::parse);
    const auto binding = [](const char* body) {
        return std::string(R"({"bindings": [{"action": "a", )") + body + "}]}";
    };
    EXPECT_EQ(dc::control::parse_preset(binding(R"("control": {"type": "knob"})")).error().code, ErrorCode::parse);
    EXPECT_EQ(dc::control::parse_preset(binding(R"("control": {"type": "note", "channel": 17})")).error().code,
              ErrorCode::invalid_argument);
    EXPECT_EQ(dc::control::parse_preset(binding(R"("control": {"type": "note", "number": 128})")).error().code,
              ErrorCode::invalid_argument);
    EXPECT_EQ(dc::control::parse_preset(binding(R"("control": {"type": "cc14", "number": 32})")).error().code,
              ErrorCode::invalid_argument);
    EXPECT_EQ(
        dc::control::parse_preset(binding(R"("control": {"type": "note"}, "encoding": "relative_twos")")).error().code,
        ErrorCode::invalid_argument);
    EXPECT_EQ(dc::control::parse_preset(binding(R"("control": {"type": "cc"}, "encoding": "spin")")).error().code,
              ErrorCode::parse);
    EXPECT_EQ(dc::control::parse_preset(binding(R"("control": {"type": "cc"}, "sensitivity": 0)")).error().code,
              ErrorCode::invalid_argument);
    EXPECT_EQ(
        dc::control::parse_preset(binding(R"("control": {"type": "cc"}, "encoding": "button", "soft_takeover": true)"))
            .error()
            .code,
        ErrorCode::invalid_argument);
    EXPECT_EQ(dc::control::parse_preset(binding(R"("control": {"type": "cc"}, "mode": "latch")")).error().code,
              ErrorCode::parse);
    EXPECT_EQ(
        dc::control::parse_preset(R"({"lights": [{"action": "a", "control": {"type": "pitch_bend"}}]})").error().code,
        ErrorCode::invalid_argument);
    EXPECT_EQ(dc::control::parse_preset(R"({"lights": [{"action": "a", "control": {"type": "cc"}, "on": 128}]})")
                  .error()
                  .code,
              ErrorCode::invalid_argument);
}

/// Two bindings of one control in one layer, a 14-bit control over a 7-bit CC, or a modifier that a
/// binding uses, are conflicts.
TEST(Preset, Conflicts) {
    Preset p;
    p.bindings.push_back(cc_binding("a", ControlKind::cc, 0, 39));
    p.bindings.push_back(cc_binding("b", ControlKind::cc, 1, 39));
    EXPECT_TRUE(dc::control::validate_preset(p).ok());
    p.bindings.push_back(cc_binding("c", ControlKind::cc14, 0, 7));
    EXPECT_EQ(dc::control::validate_preset(p).error().code, ErrorCode::conflict);
    p.bindings.back().layer = "shift";
    EXPECT_TRUE(dc::control::validate_preset(p).ok());
    p.modifiers.push_back({"shift", {ControlKind::cc, 1, 39}, ButtonMode::momentary});
    EXPECT_EQ(dc::control::validate_preset(p).error().code, ErrorCode::conflict);
    p.modifiers.back().control.number = 40;
    EXPECT_TRUE(dc::control::validate_preset(p).ok());
    p.modifiers.push_back({"", {ControlKind::cc, 1, 41}, ButtonMode::momentary});
    EXPECT_EQ(dc::control::validate_preset(p).error().code, ErrorCode::invalid_argument);
}

/// The preset with the longest matching device text wins, without case.
TEST(Preset, ChooseForDevice) {
    std::vector<Preset> presets(3);
    presets[0].device = "dj";
    presets[1].device = "Example DJ";
    presets[2].device = "";
    EXPECT_EQ(dc::control::choose_preset(presets, "EXAMPLE DJ MIDI 1"), 1);
    EXPECT_EQ(dc::control::choose_preset(presets, "Other DJ"), 0);
    EXPECT_EQ(dc::control::choose_preset(presets, "Keyboard"), -1);
    EXPECT_FALSE(dc::control::preset_matches(presets[2], "Keyboard"));
}

}  // namespace
