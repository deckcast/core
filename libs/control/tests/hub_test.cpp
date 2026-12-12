// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/control/hub.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <memory>
#include <string>
#include <vector>

using dc::u8;

namespace {

using dc::ErrorCode;
using dc::control::Binding;
using dc::control::ControlKind;
using dc::control::ControllerHub;
using dc::control::Encoding;
using dc::control::EventKind;
using dc::control::HubEvent;
using dc::control::Light;
using dc::control::MidiPort;
using dc::control::PortDirection;
using dc::control::Preset;

/// The shared state of a back end in memory: the ports, the receivers and the sent bytes.
struct FakeState {
    std::vector<MidiPort> ports;                              ///< The connected ports.
    std::map<std::string, dc::control::MidiReceiver> inputs;  ///< The receiver of each open input.
    std::map<std::string, std::vector<u8>> sent;              ///< The bytes sent to each output.
    std::map<std::string, bool> dead;                         ///< Inputs that stopped working.
    std::vector<std::string> busy;                            ///< Inputs that cannot open.
};

/// A connection of the back end in memory.
class FakeConnection final : public dc::control::MidiConnection {
public:
    /// Makes a connection of a port.
    FakeConnection(std::shared_ptr<FakeState> state, MidiPort port)
        : state_(std::move(state)), port_(std::move(port)) {}

    /// Forgets the receiver of an input.
    ~FakeConnection() override {
        if (port_.direction == PortDirection::input) {
            state_->inputs.erase(port_.id);
        }
    }

    /// Copies are not permitted.
    FakeConnection(const FakeConnection&) = delete;
    /// Copies are not permitted.
    FakeConnection& operator=(const FakeConnection&) = delete;

    /// Keeps the bytes for the test.
    dc::Result<void> send(std::span<const u8> bytes) override {
        auto& out = state_->sent[port_.id];
        out.insert(out.end(), bytes.begin(), bytes.end());
        return {};
    }

    /// Tells if the test did not mark the input as dead.
    [[nodiscard]] bool alive() const noexcept override { return !state_->dead[port_.id]; }

private:
    std::shared_ptr<FakeState> state_;
    MidiPort port_;
};

/// A back end in memory.
class FakeBackend final : public dc::control::MidiBackend {
public:
    /// Uses a shared state that the test changes.
    explicit FakeBackend(std::shared_ptr<FakeState> state) : state_(std::move(state)) {}

    /// Gives the ports of the state.
    dc::Result<std::vector<MidiPort>> ports() override { return state_->ports; }

    /// Keeps the receiver of the input.
    dc::Result<std::unique_ptr<dc::control::MidiConnection>> open_input(const MidiPort& port,
                                                                        dc::control::MidiReceiver receiver) override {
        if (std::find(state_->busy.begin(), state_->busy.end(), port.id) != state_->busy.end()) {
            return dc::fail(ErrorCode::conflict, "busy");
        }
        state_->inputs[port.id] = std::move(receiver);
        return std::unique_ptr<dc::control::MidiConnection>(new FakeConnection(state_, port));
    }

    /// Makes an output that keeps its bytes.
    dc::Result<std::unique_ptr<dc::control::MidiConnection>> open_output(const MidiPort& port) override {
        return std::unique_ptr<dc::control::MidiConnection>(new FakeConnection(state_, port));
    }

private:
    std::shared_ptr<FakeState> state_;
};

/// Makes a preset for a device with a play button and its light.
Preset play_preset(const char* device) {
    Preset p;
    p.name = std::string(device) + " preset";
    p.device = device;
    Binding b;
    b.action = "play";
    b.target = 0;
    b.control = {ControlKind::note, 0, 11};
    b.encoding = Encoding::button;
    p.bindings.push_back(b);
    p.lights.push_back(Light{"play", 0, {ControlKind::note, 0, 11}, 127, 0, false});
    return p;
}

/// Sends bytes to an open input of the fake back end.
void play(FakeState& state, const std::string& id, std::vector<u8> bytes) {
    ASSERT_TRUE(state.inputs.count(id) == 1) << id;
    state.inputs[id](bytes);
}

/// The hub opens a controller with a preset and its paired output, sends its lights, gives its
/// events and closes it when it is removed. It skips system ports and devices with no preset.
TEST(Hub, OpenEventsLightsAndRemove) {
    auto state = std::make_shared<FakeState>();
    state->ports = {{"in1", "Example DJ MIDI In", PortDirection::input},
                    {"out1", "Example DJ MIDI Out", PortDirection::output},
                    {"thru", "Midi Through Port-0", PortDirection::input},
                    {"kbd", "Keyboard", PortDirection::input}};
    auto hub = ControllerHub::make(std::make_unique<FakeBackend>(state), {play_preset("Example DJ")});
    ASSERT_TRUE(hub.ok()) << hub.error().message;
    auto& h = *hub.value();
    auto changes = h.scan();
    ASSERT_TRUE(changes.ok());
    ASSERT_EQ(changes.value().size(), 1U);
    EXPECT_TRUE(changes.value()[0].added);
    EXPECT_EQ(changes.value()[0].device.name, "Example DJ MIDI");
    EXPECT_EQ(changes.value()[0].device.preset, "Example DJ preset");
    EXPECT_TRUE(changes.value()[0].device.has_output);
    EXPECT_EQ(state->sent["out1"], (std::vector<u8>{0x90, 11, 0}));
    EXPECT_TRUE(h.scan().value().empty());

    // The bytes of one message can come in two parts.
    play(*state, "in1", {0x90});
    play(*state, "in1", {11, 127, 0x80, 11, 0});
    std::vector<HubEvent> events;
    EXPECT_EQ(h.take_events(events), 2U);
    EXPECT_EQ(events[0].device, "in1");
    EXPECT_EQ(events[0].action, "play");
    EXPECT_EQ(events[0].kind, EventKind::press);
    EXPECT_EQ(events[1].kind, EventKind::release);
    EXPECT_EQ(h.take_events(events), 0U);

    h.feedback("play", 0, 1.0);
    h.feedback("play", 0, 1.0);
    EXPECT_EQ(state->sent["out1"], (std::vector<u8>{0x90, 11, 0, 0x90, 11, 127}));

    state->ports.erase(state->ports.begin());
    changes = h.scan();
    ASSERT_EQ(changes.value().size(), 1U);
    EXPECT_FALSE(changes.value()[0].added);
    EXPECT_TRUE(h.devices().empty());
    EXPECT_TRUE(state->inputs.empty());
}

/// A busy device opens on a later scan. A device that stops working is closed and opened again.
/// Its lights get their last values again.
TEST(Hub, ReconnectAndBusy) {
    auto state = std::make_shared<FakeState>();
    state->ports = {{"in1", "Example DJ", PortDirection::input}, {"out1", "Example DJ", PortDirection::output}};
    state->busy = {"in1"};
    auto hub = ControllerHub::make(std::make_unique<FakeBackend>(state), {play_preset("Example DJ")}).value();
    EXPECT_TRUE(hub->scan().value().empty());
    state->busy.clear();
    EXPECT_EQ(hub->scan().value().size(), 1U);
    hub->feedback("play", 0, 1.0);
    state->dead["in1"] = true;
    state->sent.clear();
    // The port is still listed: the same scan closes the device and opens it again.
    auto changes = hub->scan().value();
    ASSERT_EQ(changes.size(), 2U);
    EXPECT_FALSE(changes[0].added);
    EXPECT_TRUE(changes[1].added);
    EXPECT_EQ(state->sent["out1"], (std::vector<u8>{0x90, 11, 127}));
    state->dead["in1"] = false;
    EXPECT_TRUE(hub->scan().value().empty());
}

/// With open_unmatched, a device with no preset opens. MIDI learn finds its control, and a new
/// preset then gives events. Events over the limit drop the oldest.
TEST(Hub, LearnAndSetPreset) {
    auto state = std::make_shared<FakeState>();
    state->ports = {{"in1", "New Pad", PortDirection::input}};
    dc::control::HubOptions options;
    options.open_unmatched = true;
    options.max_events = 2;
    auto hub = ControllerHub::make(std::make_unique<FakeBackend>(state), {}, options).value();
    const auto changes = hub->scan().value();
    ASSERT_EQ(changes.size(), 1U);
    EXPECT_EQ(changes[0].device.preset, "");
    EXPECT_FALSE(changes[0].device.has_output);
    EXPECT_FALSE(hub->learn_result());
    hub->start_learn();
    play(*state, "in1", {0xF8, 0x93, 40, 100});
    const auto learned = hub->learn_result();
    ASSERT_TRUE(learned);
    EXPECT_EQ(learned->device, "in1");
    EXPECT_EQ(learned->control.control, (dc::control::ControlId{ControlKind::note, 3, 40}));
    EXPECT_EQ(learned->control.encoding, Encoding::button);
    EXPECT_TRUE(hub->finish_learn());
    EXPECT_FALSE(hub->finish_learn());

    Preset p;
    p.name = "Learned";
    Binding b;
    b.action = "pad";
    b.control = learned->control.control;
    b.encoding = learned->control.encoding;
    p.bindings.push_back(b);
    ASSERT_TRUE(hub->set_preset("in1", p).ok());
    EXPECT_EQ(hub->set_preset("nope", p).error().code, ErrorCode::not_found);
    EXPECT_EQ(hub->devices()[0].preset, "Learned");
    play(*state, "in1", {0x93, 40, 100, 0x93, 40, 0, 0x93, 40, 90});
    std::vector<HubEvent> events;
    EXPECT_EQ(hub->take_events(events), 2U);
    EXPECT_EQ(hub->dropped_events(), 1U);
    EXPECT_EQ(events[0].kind, EventKind::release);
}

/// A preset that is not valid, or no back end, gives an error.
TEST(Hub, MakeErrors) {
    Preset bad;
    bad.bindings.push_back(Binding{});
    EXPECT_EQ(ControllerHub::make(std::make_unique<FakeBackend>(std::make_shared<FakeState>()), {bad}).error().code,
              ErrorCode::invalid_argument);
    EXPECT_EQ(ControllerHub::make(nullptr, {}).error().code, ErrorCode::invalid_argument);
}

/// Port names without direction words pair the inputs and outputs of a device.
TEST(Device, Names) {
    EXPECT_EQ(dc::control::device_name("DJ Controller MIDI In "), "DJ Controller MIDI");
    EXPECT_EQ(dc::control::device_name("Pad OUTPUT"), "Pad");
    EXPECT_EQ(dc::control::device_name("In"), "In");
    EXPECT_EQ(dc::control::device_name("Mixer"), "Mixer");
    const std::vector<MidiPort> ports = {{"a", "Pad In", PortDirection::input},
                                         {"b", "Other Out", PortDirection::output},
                                         {"c", "pad out", PortDirection::output},
                                         {"d", "Same", PortDirection::output}};
    EXPECT_EQ(dc::control::find_paired_output(ports[0], ports), 2);
    EXPECT_EQ(dc::control::find_paired_output({"e", "Same", PortDirection::input}, ports), 3);
    EXPECT_EQ(dc::control::find_paired_output({"f", "None", PortDirection::input}, ports), -1);
    EXPECT_TRUE(dc::control::is_system_port("Midi Through Port-0"));
    EXPECT_TRUE(dc::control::is_system_port("Microsoft GS Wavetable Synth"));
    EXPECT_FALSE(dc::control::is_system_port("Pad"));
}

}  // namespace
