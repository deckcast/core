// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/control/hid.hpp>
#include <deckcast/control/hub.hpp>
#include <deckcast/control/mapper.hpp>
#include <deckcast/control/preset.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace {

using dc::ErrorCode;
using dc::control::Binding;
using dc::control::ControlEvent;
using dc::control::ControlId;
using dc::control::ControlKind;
using dc::control::ControlMapper;
using dc::control::Encoding;
using dc::control::EventKind;
using dc::control::HidDeviceInfo;
using dc::control::HidReport;
using dc::control::Light;
using dc::control::Preset;

/// Gives a HID field control.
ControlId field(std::uint8_t report, std::uint16_t byte, std::uint8_t bit, std::uint8_t size) {
    return {ControlKind::hid, report, byte, bit, size};
}

/// Makes a binding of a HID field.
Binding bind(const char* action, ControlId control, Encoding encoding) {
    Binding b;
    b.action = action;
    b.target = 0;
    b.control = control;
    b.encoding = encoding;
    return b;
}

/// Makes a HID preset: a play button, a 12-bit fader, an 8-bit jog counter, a signed 4-bit
/// browse encoder, a shift button, and a play light in output report 0x80.
Preset deck_preset() {
    Preset p;
    p.name = "Example HID";
    p.device = "17cc:1710";
    p.bindings.push_back(bind("play", field(1, 0, 0, 1), Encoding::button));
    p.bindings.push_back(bind("volume", field(1, 2, 0, 12), Encoding::absolute));
    p.bindings.push_back(bind("jog", field(1, 4, 0, 8), Encoding::counter));
    p.bindings.push_back(bind("browse", field(1, 5, 0, 4), Encoding::relative_twos));
    Binding shifted = bind("cue", field(1, 0, 0, 1), Encoding::button);
    shifted.layer = "shift";
    p.bindings.push_back(shifted);
    p.modifiers.push_back({"shift", field(1, 0, 1, 1), dc::control::ButtonMode::momentary});
    p.output_reports.push_back({0x80, 8});
    p.lights.push_back(Light{"play", 0, field(0x80, 3, 0, 8), 0x7F, 0x00, false});
    p.lights.push_back(Light{"level", 0, field(0x80, 4, 4, 4), 15, 0, true});
    return p;
}

/// Checks the bit fields: little-endian bits across bytes, signed values and writes.
TEST(Hid, Fields) {
    const std::vector<std::uint8_t> data{0b1010'0001, 0xFF, 0x0F};
    EXPECT_EQ(dc::control::hid_field(data, 0, 0, 1), 1U);
    EXPECT_EQ(dc::control::hid_field(data, 0, 5, 3), 0b101U);
    EXPECT_EQ(dc::control::hid_field(data, 1, 0, 12), 0xFFFU);
    EXPECT_EQ(dc::control::hid_field(data, 0, 4, 8), 0xFAU);  // High nibble of byte 0, low nibble of byte 1.
    EXPECT_EQ(dc::control::hid_field(data, 2, 4, 8), 0U);     // After the end.
    EXPECT_EQ(dc::control::hid_signed(0xF, 4), -1);
    EXPECT_EQ(dc::control::hid_signed(0x7, 4), 7);
    EXPECT_EQ(dc::control::hid_signed(0x80, 8), -128);
    std::vector<std::uint8_t> out(3, 0);
    dc::control::set_hid_field(out, 0, 4, 8, 0xAB);
    EXPECT_EQ(out, (std::vector<std::uint8_t>{0xB0, 0x0A, 0x00}));
    dc::control::set_hid_field(out, 0, 4, 4, 0);
    EXPECT_EQ(out, (std::vector<std::uint8_t>{0x00, 0x0A, 0x00}));
    dc::control::set_hid_field(out, 2, 0, 16, 0xFFFF);  // Only the byte that exists is written.
    EXPECT_EQ(out, (std::vector<std::uint8_t>{0x00, 0x0A, 0xFF}));
}

/// Checks the descriptor reader: the top-level usage and the report IDs.
TEST(Hid, Descriptor) {
    // Usage Page (vendor 0xFF01), Usage (1), Collection (Application), Report ID (1),
    // Report Size (8), Report Count (2), Input, End Collection.
    const std::vector<std::uint8_t> vendor{0x06, 0x01, 0xFF, 0x09, 0x01, 0xA1, 0x01, 0x85,
                                           0x01, 0x75, 0x08, 0x95, 0x02, 0x81, 0x02, 0xC0};
    const auto info = dc::control::parse_hid_descriptor(vendor);
    EXPECT_TRUE(info.report_ids);
    EXPECT_EQ(info.usage_page, 0xFF01);
    EXPECT_EQ(info.usage, 1);
    // A keyboard: Usage Page (Generic Desktop), Usage (Keyboard), Collection, no report IDs.
    const std::vector<std::uint8_t> keyboard{0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x05, 0x07, 0xC0};
    const auto k = dc::control::parse_hid_descriptor(keyboard);
    EXPECT_FALSE(k.report_ids);
    EXPECT_EQ(k.usage_page, 1);
    EXPECT_EQ(k.usage, 6);
    // A cut-off item stops the reader.
    const std::vector<std::uint8_t> cut{0x06, 0x01};
    EXPECT_FALSE(dc::control::parse_hid_descriptor(cut).report_ids);
}

/// Checks the device name with the vendor and product IDs.
TEST(Hid, DeviceName) {
    EXPECT_EQ(dc::control::hid_device_name("DJ Controller  ", 0x17CC, 0x1710), "DJ Controller (17cc:1710)");
    EXPECT_EQ(dc::control::hid_device_name("", 1, 2), "HID device (0001:0002)");
}

/// Checks the HID rules of validate_preset() and the JSON round trip.
TEST(HidPreset, ValidateAndJson) {
    const Preset good = deck_preset();
    ASSERT_TRUE(dc::control::validate_preset(good).ok()) << dc::control::validate_preset(good).error().message;
    EXPECT_TRUE(dc::control::is_hid_preset(good));

    auto parsed = dc::control::parse_preset(dc::control::preset_json(good));
    ASSERT_TRUE(parsed.ok()) << parsed.error().message;
    EXPECT_EQ(parsed.value().bindings.size(), good.bindings.size());
    EXPECT_EQ(parsed.value().bindings[1].control, good.bindings[1].control);
    EXPECT_EQ(parsed.value().bindings[2].encoding, Encoding::counter);
    EXPECT_EQ(parsed.value().output_reports, good.output_reports);
    EXPECT_EQ(parsed.value().lights[1].control, good.lights[1].control);

    Preset overlap = good;
    overlap.bindings.push_back(bind("x", field(1, 2, 4, 4), Encoding::absolute));  // Inside the fader bits.
    EXPECT_EQ(dc::control::validate_preset(overlap).error().code, ErrorCode::conflict);

    Preset mixed = good;
    mixed.bindings.push_back(bind("y", {ControlKind::note, 0, 1}, Encoding::button));
    EXPECT_EQ(dc::control::validate_preset(mixed).error().code, ErrorCode::invalid_argument);

    Preset counter_on_cc;
    counter_on_cc.bindings.push_back(bind("z", {ControlKind::cc, 0, 1}, Encoding::counter));
    EXPECT_FALSE(dc::control::validate_preset(counter_on_cc).ok());

    Preset no_report = good;
    no_report.output_reports.clear();
    EXPECT_FALSE(dc::control::validate_preset(no_report).ok());

    Preset too_far = good;
    too_far.lights.push_back(Light{"z", 0, field(0x80, 8, 0, 1), 1, 0, false});
    EXPECT_FALSE(dc::control::validate_preset(too_far).ok());

    Preset big_value = good;
    big_value.lights[1].on = 16;  // A 4-bit field holds 0 to 15.
    EXPECT_FALSE(dc::control::validate_preset(big_value).ok());

    const auto json_field = dc::control::parse_preset(R"({"bindings":[{"action":"a","encoding":"button",
        "control":{"type":"hid","report":2,"byte":7,"bit":3,"size":1}}]})");
    ASSERT_TRUE(json_field.ok()) << json_field.error().message;
    EXPECT_EQ(json_field.value().bindings[0].control, field(2, 7, 3, 1));
    EXPECT_FALSE(dc::control::parse_preset(R"({"bindings":[{"action":"a",
        "control":{"type":"hid","report":2,"byte":7,"bit":8}}]})")
                     .ok());
}

/// Makes report 1: the button bits, the 12-bit fader, the jog counter and the browse encoder.
std::vector<std::uint8_t> report(bool play, bool shift, std::uint16_t fader, std::uint8_t jog, std::uint8_t browse) {
    std::vector<std::uint8_t> r(6, 0);
    r[0] = static_cast<std::uint8_t>((play ? 1 : 0) | (shift ? 2 : 0));
    r[2] = static_cast<std::uint8_t>(fader & 0xFF);
    r[3] = static_cast<std::uint8_t>(fader >> 8U);
    r[4] = jog;
    r[5] = browse;
    return r;
}

/// Checks the events of HID input reports: the first report is the start value, then changes give
/// events, the counter wraps and the encoder gives a delta for each report.
TEST(HidMapper, InputReports) {
    auto mapper = ControlMapper::make(deck_preset());
    ASSERT_TRUE(mapper.ok());
    auto& m = mapper.value();
    std::vector<ControlEvent> events;
    EXPECT_EQ(m.process_report(1, report(false, false, 2048, 250, 0), events), 0U);
    EXPECT_EQ(m.process_report(1, report(true, false, 2048, 250, 0), events), 1U);
    EXPECT_EQ(events.back().action, "play");
    EXPECT_EQ(events.back().kind, EventKind::press);
    events.clear();
    EXPECT_EQ(m.process_report(1, report(true, false, 4095, 4, 0), events), 2U);
    EXPECT_EQ(events[0].action, "volume");
    EXPECT_DOUBLE_EQ(events[0].value, 1.0);
    EXPECT_EQ(events[1].action, "jog");
    EXPECT_DOUBLE_EQ(events[1].value, 10.0);  // 250 to 4 wraps: +10.
    events.clear();
    EXPECT_EQ(m.process_report(1, report(true, false, 4095, 0, 0x0F), events), 2U);
    EXPECT_DOUBLE_EQ(events[0].value, -4.0);  // Jog 4 to 0.
    EXPECT_EQ(events[1].action, "browse");
    EXPECT_DOUBLE_EQ(events[1].value, -1.0);
    events.clear();
    EXPECT_EQ(m.process_report(1, report(true, false, 4095, 0, 0x0F), events), 1U);  // The encoder repeats.
    EXPECT_EQ(events[0].action, "browse");
    events.clear();
    // Another report ID gives nothing. A short report reads only the fields that it holds.
    EXPECT_EQ(m.process_report(2, report(false, false, 0, 0, 0), events), 0U);
    EXPECT_EQ(m.process_report(1, std::vector<std::uint8_t>{1}, events), 0U);
    EXPECT_EQ(m.process_report(1, std::vector<std::uint8_t>{0}, events), 1U);
    EXPECT_EQ(events.back().kind, EventKind::release);
}

/// Checks that a HID modifier selects its layer.
TEST(HidMapper, Modifier) {
    auto mapper = ControlMapper::make(deck_preset());
    ASSERT_TRUE(mapper.ok());
    auto& m = mapper.value();
    std::vector<ControlEvent> events;
    m.process_report(1, report(false, false, 0, 0, 0), events);
    m.process_report(1, report(false, true, 0, 0, 0), events);
    ASSERT_EQ(m.active_layers().size(), 1U);
    m.process_report(1, report(true, true, 0, 0, 0), events);
    ASSERT_EQ(events.size(), 1U);
    EXPECT_EQ(events[0].action, "cue");
}

/// Checks the HID lights: changed reports, then a full refresh.
TEST(HidMapper, Lights) {
    auto mapper = ControlMapper::make(deck_preset());
    ASSERT_TRUE(mapper.ok());
    auto& m = mapper.value();
    std::vector<dc::control::MidiMessage> midi;
    std::vector<HidReport> reports;
    m.feedback("play", 0, 1.0, midi);
    m.feedback("level", 0, 1.0, midi);
    EXPECT_TRUE(midi.empty());
    m.take_reports(reports);
    ASSERT_EQ(reports.size(), 1U);
    EXPECT_EQ(reports[0].id, 0x80);
    EXPECT_EQ(reports[0].data, (std::vector<std::uint8_t>{0, 0, 0, 0x7F, 0xF0, 0, 0, 0}));
    reports.clear();
    m.feedback("play", 0, 1.0, midi);  // No change.
    m.take_reports(reports);
    EXPECT_TRUE(reports.empty());
    m.feedback("play", 0, 0.0, midi);
    m.refresh_reports(reports);
    ASSERT_EQ(reports.size(), 1U);
    EXPECT_EQ(reports[0].data, (std::vector<std::uint8_t>{0, 0, 0, 0, 0xF0, 0, 0, 0}));
}

/// The shared state of a HID back end in memory.
struct FakeHidState {
    std::vector<HidDeviceInfo> devices;                    ///< The connected devices.
    std::map<std::string, dc::control::HidReceiver> open;  ///< The receiver of each open device.
    std::map<std::string, std::vector<HidReport>> sent;    ///< The reports sent to each device.
    std::vector<std::string> refused;                      ///< Devices that cannot open.
};

/// A connection of the HID back end in memory.
class FakeHidConnection final : public dc::control::HidConnection {
public:
    /// Makes a connection of a device.
    FakeHidConnection(std::shared_ptr<FakeHidState> state, std::string id)
        : state_(std::move(state)), id_(std::move(id)) {}

    /// Forgets the receiver.
    ~FakeHidConnection() override { state_->open.erase(id_); }

    /// Copies are not permitted.
    FakeHidConnection(const FakeHidConnection&) = delete;
    /// Copies are not permitted.
    FakeHidConnection& operator=(const FakeHidConnection&) = delete;

    /// Keeps the report for the test.
    dc::Result<void> send(std::uint8_t report_id, std::span<const std::uint8_t> data) override {
        state_->sent[id_].push_back({report_id, std::vector<std::uint8_t>(data.begin(), data.end())});
        return {};
    }

    /// Always works.
    [[nodiscard]] bool alive() const noexcept override { return true; }

private:
    std::shared_ptr<FakeHidState> state_;
    std::string id_;
};

/// A HID back end in memory.
class FakeHidBackend final : public dc::control::HidBackend {
public:
    /// Uses a shared state that the test changes.
    explicit FakeHidBackend(std::shared_ptr<FakeHidState> state) : state_(std::move(state)) {}

    /// Gives the devices of the state.
    dc::Result<std::vector<HidDeviceInfo>> devices() override { return state_->devices; }

    /// Keeps the receiver of the device.
    dc::Result<std::unique_ptr<dc::control::HidConnection>> open(const HidDeviceInfo& device,
                                                                 dc::control::HidReceiver receiver) override {
        if (std::find(state_->refused.begin(), state_->refused.end(), device.id) != state_->refused.end()) {
            return dc::fail(ErrorCode::conflict, "no permission");
        }
        state_->open[device.id] = std::move(receiver);
        return std::unique_ptr<dc::control::HidConnection>(new FakeHidConnection(state_, device.id));
    }

private:
    std::shared_ptr<FakeHidState> state_;
};

/// The hub opens only the HID devices that a HID preset matches, sends their lights, gives their
/// events and closes them when they are removed.
TEST(HidHub, OpensMatchedDevices) {
    auto state = std::make_shared<FakeHidState>();
    state->devices = {{"hid:1", "Example DJ (17cc:1710)", 0x17CC, 0x1710, 0xFF01, 1},
                      {"hid:2", "Keyboard (046d:c31c)", 0x046D, 0xC31C, 1, 6}};
    Preset midi;
    midi.name = "MIDI";
    midi.device = "Keyboard";  // A MIDI preset never opens a HID device.
    midi.bindings.push_back(bind("x", {ControlKind::note, 0, 1}, Encoding::button));
    auto hub = dc::control::ControllerHub::make(nullptr, std::make_unique<FakeHidBackend>(state), {deck_preset(), midi},
                                                {true, 4096});
    ASSERT_TRUE(hub.ok()) << hub.error().message;
    auto& h = *hub.value();
    h.feedback("play", 0, 1.0);
    auto changes = h.scan();
    ASSERT_TRUE(changes.ok());
    ASSERT_EQ(changes.value().size(), 1U);
    EXPECT_EQ(changes.value()[0].device.id, "hid:1");
    EXPECT_TRUE(changes.value()[0].device.hid);
    EXPECT_TRUE(changes.value()[0].device.has_output);
    EXPECT_EQ(state->open.count("hid:2"), 0U);
    ASSERT_EQ(state->sent["hid:1"].size(), 1U);  // The lights after the open.
    EXPECT_EQ(state->sent["hid:1"][0].data[3], 0x7F);

    state->open["hid:1"](1, report(false, false, 0, 0, 0));
    state->open["hid:1"](1, report(true, false, 0, 0, 0));
    std::vector<dc::control::HubEvent> events;
    ASSERT_EQ(h.take_events(events), 1U);
    EXPECT_EQ(events[0].device, "hid:1");
    EXPECT_EQ(events[0].action, "play");

    h.feedback("play", 0, 0.0);
    ASSERT_EQ(state->sent["hid:1"].size(), 2U);
    EXPECT_EQ(state->sent["hid:1"][1].data[3], 0x00);

    EXPECT_EQ(h.set_preset("hid:1", midi).error().code, ErrorCode::invalid_argument);

    state->devices.erase(state->devices.begin());
    changes = h.scan();
    ASSERT_TRUE(changes.ok());
    ASSERT_EQ(changes.value().size(), 1U);
    EXPECT_FALSE(changes.value()[0].added);
    EXPECT_TRUE(state->open.empty());
}

/// The hub tries a refused HID device again at the next scan, and a hub needs a back end.
TEST(HidHub, RefusedAndNoBackend) {
    auto state = std::make_shared<FakeHidState>();
    state->devices = {{"hid:1", "Example DJ (17cc:1710)", 0x17CC, 0x1710, 0xFF01, 1}};
    state->refused = {"hid:1"};
    auto hub = dc::control::ControllerHub::make(nullptr, std::make_unique<FakeHidBackend>(state), {deck_preset()});
    ASSERT_TRUE(hub.ok());
    auto changes = hub.value()->scan();
    ASSERT_TRUE(changes.ok());
    EXPECT_TRUE(changes.value().empty());
    state->refused.clear();
    changes = hub.value()->scan();
    ASSERT_TRUE(changes.ok());
    EXPECT_EQ(changes.value().size(), 1U);

    EXPECT_FALSE(dc::control::ControllerHub::make(nullptr, nullptr, {}).ok());

    Preset wrong_page = deck_preset();
    wrong_page.hid_usage_page = 0xFF00;
    auto other = dc::control::ControllerHub::make(nullptr, std::make_unique<FakeHidBackend>(state), {wrong_page});
    ASSERT_TRUE(other.ok());
    changes = other.value()->scan();
    ASSERT_TRUE(changes.ok());
    EXPECT_TRUE(changes.value().empty());
}

}  // namespace
