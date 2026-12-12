// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/control/mapper.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <string>
#include <vector>

using dc::f64;
using dc::u16;
using dc::u8;
using dc::usize;

namespace {

using dc::control::Binding;
using dc::control::ButtonMode;
using dc::control::ControlEvent;
using dc::control::ControlKind;
using dc::control::ControlMapper;
using dc::control::Encoding;
using dc::control::EventKind;
using dc::control::Light;
using dc::control::MidiMessage;
using dc::control::Preset;

/// Makes a mapper for a preset, and stops the test when the preset is not valid.
ControlMapper make(Preset preset) {
    auto mapper = ControlMapper::make(std::move(preset));
    EXPECT_TRUE(mapper.ok()) << mapper.error().message;
    return std::move(mapper).value();
}

/// Gives the events of messages.
std::vector<ControlEvent> run(ControlMapper& mapper, const std::vector<MidiMessage>& messages) {
    std::vector<ControlEvent> events;
    for (const auto& m : messages) {
        mapper.process(m, events);
    }
    return events;
}

/// Makes a binding.
Binding bind(const char* action, ControlKind kind, u8 channel, u16 number, Encoding encoding) {
    Binding b;
    b.action = action;
    b.target = 0;
    b.control = {kind, channel, number};
    b.encoding = encoding;
    return b;
}

/// A momentary button gives a press and a release. A note on with velocity 0 is a release, and a
/// second press with no release gives nothing.
TEST(Mapper, MomentaryButton) {
    Preset p;
    p.bindings.push_back(bind("play", ControlKind::note, 0, 11, Encoding::button));
    p.bindings.push_back(bind("cue", ControlKind::cc, 0, 12, Encoding::button));
    auto mapper = make(p);
    const auto events = run(mapper, {dc::control::note_on(0, 11, 127), dc::control::note_on(0, 11, 100),
                                     dc::control::note_on(0, 11, 0), dc::control::control_change(0, 12, 64),
                                     dc::control::control_change(0, 12, 63), dc::control::note_on(1, 11, 127)});
    ASSERT_EQ(events.size(), 4U);
    EXPECT_EQ(events[0].action, "play");
    EXPECT_EQ(events[0].kind, EventKind::press);
    EXPECT_DOUBLE_EQ(events[0].value, 1.0);
    EXPECT_EQ(events[1].kind, EventKind::release);
    EXPECT_EQ(events[2].action, "cue");
    EXPECT_EQ(events[2].kind, EventKind::press);
    EXPECT_EQ(events[3].kind, EventKind::release);
}

/// A toggle button changes its value on each press only.
TEST(Mapper, ToggleButton) {
    Preset p;
    auto b = bind("fx", ControlKind::note, 2, 5, Encoding::button);
    b.mode = ButtonMode::toggle;
    p.bindings.push_back(b);
    auto mapper = make(p);
    const auto events = run(mapper, {dc::control::note_on(2, 5, 127), dc::control::note_off(2, 5),
                                     dc::control::note_on(2, 5, 127), dc::control::note_off(2, 5)});
    ASSERT_EQ(events.size(), 2U);
    EXPECT_EQ(events[0].kind, EventKind::value);
    EXPECT_DOUBLE_EQ(events[0].value, 1.0);
    EXPECT_DOUBLE_EQ(events[1].value, 0.0);
}

/// Absolute 7-bit, 14-bit CC, pitch bend, pressure and pad velocity values are 0 to 1. Invert gives
/// 1 - value.
TEST(Mapper, AbsoluteValues) {
    Preset p;
    p.bindings.push_back(bind("volume", ControlKind::cc, 0, 7, Encoding::absolute));
    p.bindings.push_back(bind("tempo", ControlKind::cc14, 0, 0, Encoding::absolute));
    p.bindings.push_back(bind("xfade", ControlKind::pitch_bend, 3, 0, Encoding::absolute));
    p.bindings.push_back(bind("pressure", ControlKind::channel_pressure, 3, 0, Encoding::absolute));
    p.bindings.push_back(bind("pad", ControlKind::note, 4, 36, Encoding::absolute));
    p.bindings[0].invert = true;
    auto mapper = make(p);
    const auto events = run(mapper, {dc::control::control_change(0, 7, 127),
                                     dc::control::control_change(0, 0, 64),
                                     dc::control::control_change(0, 32, 127),
                                     dc::control::pitch_bend(3, 16383),
                                     {dc::control::MessageType::channel_pressure, 3, 127, 0},
                                     dc::control::note_on(4, 36, 127),
                                     dc::control::note_off(4, 36)});
    ASSERT_EQ(events.size(), 7U);
    EXPECT_DOUBLE_EQ(events[0].value, 0.0);
    EXPECT_DOUBLE_EQ(events[1].value, 8192.0 / 16383.0);
    EXPECT_DOUBLE_EQ(events[2].value, 8319.0 / 16383.0);
    EXPECT_DOUBLE_EQ(events[3].value, 1.0);
    EXPECT_DOUBLE_EQ(events[4].value, 1.0);
    EXPECT_DOUBLE_EQ(events[5].value, 1.0);
    EXPECT_DOUBLE_EQ(events[6].value, 0.0);
}

/// The three encoder encodings give the same steps, with the sensitivity.
TEST(Mapper, Encoders) {
    Preset p;
    p.bindings.push_back(bind("twos", ControlKind::cc, 0, 1, Encoding::relative_twos));
    p.bindings.push_back(bind("offset", ControlKind::cc, 0, 2, Encoding::relative_offset));
    p.bindings.push_back(bind("sign", ControlKind::cc, 0, 3, Encoding::relative_sign));
    p.bindings[2].sensitivity = 0.5;
    p.bindings[2].invert = true;
    auto mapper = make(p);
    const auto events = run(mapper, {dc::control::control_change(0, 1, 3), dc::control::control_change(0, 1, 125),
                                     dc::control::control_change(0, 2, 67), dc::control::control_change(0, 2, 61),
                                     dc::control::control_change(0, 2, 64), dc::control::control_change(0, 3, 3),
                                     dc::control::control_change(0, 3, 67)});
    ASSERT_EQ(events.size(), 6U);
    const f64 expected[] = {3, -3, 3, -3, -1.5, 1.5};
    for (usize i = 0; i < events.size(); ++i) {
        EXPECT_EQ(events[i].kind, EventKind::delta);
        EXPECT_DOUBLE_EQ(events[i].value, expected[i]) << i;
    }
}

/// NRPN: the parameter number, data entry MSB and LSB, and increment and decrement.
TEST(Mapper, Nrpn) {
    Preset p;
    p.bindings.push_back(bind("mix", ControlKind::nrpn, 1, 1000, Encoding::absolute));
    p.bindings.push_back(bind("browse", ControlKind::nrpn, 1, 1001, Encoding::relative_twos));
    p.bindings.push_back(bind("other", ControlKind::cc, 1, 7, Encoding::absolute));
    auto mapper = make(p);
    const auto cc = [](u8 n, u8 v) { return dc::control::control_change(1, n, v); };
    auto events = run(mapper, {cc(6, 10), cc(99, 7), cc(98, 104), cc(6, 64), cc(38, 1), cc(98, 105), cc(96, 0),
                               cc(97, 0), cc(6, 2), cc(101, 0), cc(6, 9), cc(7, 127)});
    ASSERT_EQ(events.size(), 6U);
    EXPECT_EQ(events[0].action, "mix");
    EXPECT_DOUBLE_EQ(events[0].value, 8192.0 / 16383.0);
    EXPECT_DOUBLE_EQ(events[1].value, 8193.0 / 16383.0);
    EXPECT_EQ(events[2].action, "browse");
    EXPECT_DOUBLE_EQ(events[2].value, 1.0);
    EXPECT_DOUBLE_EQ(events[3].value, -1.0);
    EXPECT_DOUBLE_EQ(events[4].value, 2.0);
    EXPECT_EQ(events[5].action, "other");
}

/// A momentary modifier selects its layer while it is held. A toggle modifier changes it on each
/// press. A control with no binding in the layer uses the base layer.
TEST(Mapper, Layers) {
    Preset p;
    p.modifiers.push_back({"shift", {ControlKind::note, 0, 63}, ButtonMode::momentary});
    p.modifiers.push_back({"bank", {ControlKind::cc, 0, 64}, ButtonMode::toggle});
    p.bindings.push_back(bind("play", ControlKind::note, 0, 11, Encoding::button));
    p.bindings.push_back(bind("cue", ControlKind::note, 0, 12, Encoding::button));
    auto shifted = bind("stutter", ControlKind::note, 0, 11, Encoding::button);
    shifted.layer = "shift";
    p.bindings.push_back(shifted);
    auto banked = bind("sample", ControlKind::note, 0, 11, Encoding::button);
    banked.layer = "bank";
    p.bindings.push_back(banked);
    auto mapper = make(p);
    const auto press = [](u8 key) { return dc::control::note_on(0, key, 127); };
    const auto release = [](u8 key) { return dc::control::note_off(0, key); };
    auto events = run(mapper, {press(63), press(11), release(11), press(12), release(12), release(63), press(11)});
    ASSERT_EQ(events.size(), 5U);
    EXPECT_EQ(events[0].action, "stutter");
    EXPECT_EQ(events[0].layer, "shift");
    EXPECT_EQ(events[1].action, "stutter");
    EXPECT_EQ(events[2].action, "cue");
    EXPECT_EQ(events[4].action, "play");
    EXPECT_TRUE(mapper.active_layers().empty());
    events = run(mapper, {release(11), dc::control::control_change(0, 64, 127), dc::control::control_change(0, 64, 0),
                          press(11), release(11), press(63)});
    ASSERT_EQ(events.size(), 3U);
    EXPECT_EQ(events[1].action, "sample");
    ASSERT_EQ(mapper.active_layers().size(), 2U);
    EXPECT_EQ(mapper.active_layers()[0], "shift");
    EXPECT_EQ(mapper.active_layers()[1], "bank");
    mapper.clear_layers();
    EXPECT_TRUE(mapper.active_layers().empty());
}

/// With soft takeover, a fader that is away from the value of the application gives nothing until
/// it reaches the value or crosses it.
TEST(Mapper, SoftTakeover) {
    Preset p;
    auto b = bind("volume", ControlKind::cc, 0, 7, Encoding::absolute);
    b.soft_takeover = true;
    p.bindings.push_back(b);
    auto mapper = make(p);
    const auto cc = [](u8 v) { return dc::control::control_change(0, 7, v); };
    // No value from the application: the fader works at once.
    EXPECT_EQ(run(mapper, {cc(10)}).size(), 1U);
    // The application sets 0.8. The fader at 10 waits; it crosses 0.8 between 90 and 104.
    mapper.set_value("volume", 0, 0.8);
    EXPECT_TRUE(run(mapper, {cc(20), cc(60), cc(90)}).empty());
    auto events = run(mapper, {cc(104), cc(110)});
    ASSERT_EQ(events.size(), 2U);
    EXPECT_DOUBLE_EQ(events[0].value, 104.0 / 127.0);
    // The same value from the application keeps the fader caught.
    mapper.set_value("volume", 0, 110.0 / 127.0);
    EXPECT_EQ(run(mapper, {cc(111)}).size(), 1U);
    // A value that is near the fader is caught at once, within the threshold.
    mapper.set_value("volume", 0, 0.0);
    EXPECT_TRUE(run(mapper, {cc(100)}).empty());
    EXPECT_EQ(run(mapper, {cc(2)}).size(), 1U);
    mapper.set_takeover_threshold(0.0);
    mapper.set_value("volume", 0, 0.5);
    EXPECT_TRUE(run(mapper, {cc(62)}).empty());
    EXPECT_EQ(run(mapper, {cc(66)}).size(), 1U);
}

/// Lights get a message only when their value changes. A scaled light sends a value between its
/// off and on values. refresh() sends every light again.
TEST(Mapper, Lights) {
    Preset p;
    p.lights.push_back(Light{"play", 0, {ControlKind::note, 0, 11}, 127, 1, false});
    p.lights.push_back(Light{"play", 1, {ControlKind::note, 1, 11}, 127, 0, false});
    p.lights.push_back(Light{"level", 0, {ControlKind::cc, 0, 2}, 100, 0, true});
    auto mapper = make(p);
    std::vector<MidiMessage> out;
    mapper.refresh(out);
    ASSERT_EQ(out.size(), 3U);
    EXPECT_EQ(out[0], dc::control::note_on(0, 11, 1));
    out.clear();
    mapper.feedback("play", 0, 1.0, out);
    mapper.feedback("play", 0, 0.9, out);
    mapper.feedback("play", 0, 0.0, out);
    mapper.feedback("level", 0, 0.5, out);
    mapper.feedback("level", 0, 0.5, out);
    mapper.feedback("missing", 0, 1.0, out);
    ASSERT_EQ(out.size(), 3U);
    EXPECT_EQ(out[0], dc::control::note_on(0, 11, 127));
    EXPECT_EQ(out[1], dc::control::note_on(0, 11, 1));
    EXPECT_EQ(out[2], dc::control::control_change(0, 2, 50));
    out.clear();
    mapper.refresh(out);
    EXPECT_EQ(out[2], dc::control::control_change(0, 2, 50));
}

/// A preset that is not valid gives an error.
TEST(Mapper, InvalidPreset) {
    Preset p;
    p.bindings.push_back(bind("", ControlKind::note, 0, 1, Encoding::button));
    EXPECT_FALSE(ControlMapper::make(p).ok());
}

}  // namespace
