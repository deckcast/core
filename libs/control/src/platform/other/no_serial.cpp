// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
// The serial ports of systems with no support for them in core.

#include <deckcast/control/serial.hpp>

namespace dc::control {

namespace {

/// A back end with no ports.
class NoSerialBackend final : public SerialBackend {
public:
    /// Gives unsupported.
    Result<std::vector<SerialPortInfo>> ports() override { return error(); }

    /// Gives unsupported.
    Result<std::unique_ptr<SerialConnection>> open(const std::string&) override { return error(); }

private:
    /// Gives the error of both functions.
    static Error error() { return {ErrorCode::unsupported, "Serial ports are not available on this system."}; }
};

}  // namespace

/// Gives the back end with no ports.
std::unique_ptr<SerialBackend> make_system_serial_backend() {
    return std::make_unique<NoSerialBackend>();
}

}  // namespace dc::control
