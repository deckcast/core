// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The part of a serial port that Linux and macOS share: a file descriptor of the device in raw mode,
/// with blocking writes and reads that wait with poll(). The back end of each system sets the line
/// settings and the baud rate, and drops the queued bytes, because each system has its own interface
/// for a baud rate that is not standard.

#include <deckcast/fs/serial_port.hpp>

#include <string>

namespace dc::fs::detail {

/// A serial port through a file descriptor of its device.
class PosixSerialPort : public SerialPort {
public:
    /// Keeps the path to open the port again, and the flags of open() after O_RDWR.
    PosixSerialPort(std::string path, int open_flags) : path_(std::move(path)), open_flags_(open_flags) {}

    /// Closes the port.
    ~PosixSerialPort() override;

    PosixSerialPort(const PosixSerialPort&) = delete;
    PosixSerialPort& operator=(const PosixSerialPort&) = delete;

    /// Opens the device, runs configure(), then sets the current baud rate.
    [[nodiscard]] Result<void> open_port();

    /// Writes until all bytes are sent.
    Result<void> write(std::span<const u8> bytes) override;

    /// Waits with poll(), then reads what is there.
    Result<usize> read(std::span<u8> out, u32 timeout_ms) override;

    /// Drops the received bytes.
    Result<void> flush_input() override { return drop(true); }

    /// Drops the bytes that are not sent.
    Result<void> flush_output() override { return drop(false); }

    /// Closes and opens the device.
    Result<void> reopen() override;

protected:
    /// Sets the line settings after open(). The default does nothing.
    [[nodiscard]] virtual Result<void> configure() { return {}; }

    /// Drops the received bytes (input) or the bytes that are not sent.
    [[nodiscard]] virtual Result<void> drop(bool input) = 0;

    /// Gives an io error with the path and the text of errno.
    [[nodiscard]] Error os_failure() const;

    std::string path_;  ///< The path of the device.
    int fd_{-1};        ///< The open descriptor, or -1.
    u32 baud_{9600};    ///< The baud rate that open_port() sets.

private:
    /// Closes the descriptor.
    void close_port() noexcept;

    int open_flags_;
};

}  // namespace dc::fs::detail
