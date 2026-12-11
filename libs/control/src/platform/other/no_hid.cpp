// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
// The HID back end of systems with no HID support in core.

#include <deckcast/control/hid.hpp>

namespace dc::control {

namespace {

/// A back end with no devices.
class NoHidBackend final : public HidBackend {
public:
    /// Gives unsupported.
    Result<std::vector<HidDeviceInfo>> devices() override {
        return fail(ErrorCode::unsupported, "HID devices are not available on this system.");
    }

    /// Gives unsupported.
    Result<std::unique_ptr<HidConnection>> open(const HidDeviceInfo&, HidReceiver) override {
        return fail(ErrorCode::unsupported, "HID devices are not available on this system.");
    }
};

}  // namespace

/// Gives the back end with no devices.
std::unique_ptr<HidBackend> make_system_hid_backend() {
    return std::make_unique<NoHidBackend>();
}

}  // namespace dc::control
