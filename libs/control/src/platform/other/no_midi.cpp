// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
// The MIDI back end of systems with no MIDI support in core.

#include <deckcast/control/device.hpp>

namespace dc::control {

namespace {

/// A back end with no ports.
class NoMidiBackend final : public MidiBackend {
public:
    /// Gives unsupported.
    Result<std::vector<MidiPort>> ports() override {
        return fail(ErrorCode::unsupported, "MIDI devices are not available on this system.");
    }

    /// Gives unsupported.
    Result<std::unique_ptr<MidiConnection>> open_input(const MidiPort&, MidiReceiver) override {
        return fail(ErrorCode::unsupported, "MIDI devices are not available on this system.");
    }

    /// Gives unsupported.
    Result<std::unique_ptr<MidiConnection>> open_output(const MidiPort&) override {
        return fail(ErrorCode::unsupported, "MIDI devices are not available on this system.");
    }
};

}  // namespace

/// Gives the back end with no ports.
std::unique_ptr<MidiBackend> make_system_backend() {
    return std::make_unique<NoMidiBackend>();
}

}  // namespace dc::control
