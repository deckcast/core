// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/control/mapper.hpp>
#include <deckcast/control/midi.hpp>

#include <benchmark/benchmark.h>

#include <cstdint>
#include <string>
#include <vector>

using dc::f64;
using dc::s64;
using dc::u16;
using dc::u8;

namespace {

/// Makes a preset of a controller with 4 decks: 32 buttons, 8 faders, 8 knobs and 1 jog wheel on
/// each deck, and a light for each button.
dc::control::Preset four_decks() {
    dc::control::Preset p;
    for (u8 deck = 0; deck < 4; ++deck) {
        for (u16 n = 0; n < 32; ++n) {
            dc::control::Binding b;
            b.action = "button." + std::to_string(n);
            b.target = deck;
            b.control = {dc::control::ControlKind::note, deck, n};
            b.encoding = dc::control::Encoding::button;
            p.bindings.push_back(b);
            p.lights.push_back({b.action, deck, b.control, 127, 0, false});
        }
        for (u16 n = 0; n < 16; ++n) {
            dc::control::Binding b;
            b.action = "knob." + std::to_string(n);
            b.target = deck;
            b.control = {dc::control::ControlKind::cc, deck, static_cast<u16>(64 + n)};
            b.soft_takeover = n < 8;
            p.bindings.push_back(b);
        }
        dc::control::Binding jog;
        jog.action = "jog";
        jog.target = deck;
        jog.control = {dc::control::ControlKind::cc, deck, 100};
        jog.encoding = dc::control::Encoding::relative_offset;
        p.bindings.push_back(jog);
    }
    return p;
}

/// Measures the parse and the mapping of 1000 messages of a busy controller: jog, knobs and
/// buttons on 4 decks.
void BM_MapMessages(benchmark::State& state) {
    auto mapper = dc::control::ControlMapper::make(four_decks()).value();
    std::vector<u8> bytes;
    for (int i = 0; i < 1000; ++i) {
        const auto deck = static_cast<u8>(i % 4);
        dc::control::MidiMessage m;
        switch (i % 3) {
            case 0: m = dc::control::control_change(deck, 100, static_cast<u8>(i % 2 == 0 ? 65 : 63)); break;
            case 1:
                m = dc::control::control_change(deck, static_cast<u8>(64 + i % 16), static_cast<u8>(i % 128));
                break;
            default: m = dc::control::note_on(deck, static_cast<u8>(i % 32), static_cast<u8>(i % 2 * 127)); break;
        }
        const auto e = dc::control::encode(m);
        bytes.insert(bytes.end(), e.view().begin(), e.view().end());
    }
    dc::control::MidiParser parser;
    std::vector<dc::control::ControlEvent> events;
    events.reserve(2000);
    for (auto _ : state) {
        events.clear();
        parser.feed(bytes, [&](const dc::control::MidiMessage& m) { mapper.process(m, events); });
        benchmark::DoNotOptimize(events.data());
    }
    state.SetItemsProcessed(static_cast<s64>(state.iterations()) * 1000);
}
BENCHMARK(BM_MapMessages);

/// Measures the light messages for the play state of 4 decks that change on each call.
void BM_Feedback(benchmark::State& state) {
    auto mapper = dc::control::ControlMapper::make(four_decks()).value();
    std::vector<dc::control::MidiMessage> out;
    out.reserve(64);
    f64 value = 0.0;
    for (auto _ : state) {
        out.clear();
        value = 1.0 - value;
        for (int deck = 0; deck < 4; ++deck) {
            mapper.feedback("button.0", deck, value, out);
        }
        benchmark::DoNotOptimize(out.data());
    }
}
BENCHMARK(BM_Feedback);

}  // namespace
