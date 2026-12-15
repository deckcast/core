// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/serial_port.hpp>

namespace dc::fs {

/// Reads parts until the buffer is full, and fails when a part does not come in time.
Result<void> read_exact(SerialPort& port, std::span<u8> out, u32 timeout_ms) {
    usize done = 0;
    while (done < out.size()) {
        auto n = port.read(out.subspan(done), timeout_ms);
        if (!n.ok()) {
            return n.error();
        }
        if (n.value() == 0) {
            return fail(ErrorCode::io, "The serial device did not answer in time");
        }
        done += n.value();
    }
    return {};
}

}  // namespace dc::fs
