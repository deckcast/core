// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/serial_port.hpp>

#include <gtest/gtest.h>

#if defined(__linux__)
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

#include <array>
#include <cstdlib>
#endif

namespace {

#if defined(__linux__)

/// A pseudo terminal: the test talks on the main side, and the port opens the other side.
class PseudoTerminal {
public:
    /// Opens the main side and unlocks the other side.
    PseudoTerminal() : fd_(::posix_openpt(O_RDWR | O_NOCTTY)) {
        if (fd_ >= 0 && (::grantpt(fd_) != 0 || ::unlockpt(fd_) != 0)) {
            ::close(fd_);
            fd_ = -1;
        }
    }

    /// Closes the main side.
    ~PseudoTerminal() {
        if (fd_ >= 0) {
            ::close(fd_);
        }
    }

    PseudoTerminal(const PseudoTerminal&) = delete;
    PseudoTerminal& operator=(const PseudoTerminal&) = delete;

    /// Gives the descriptor of the main side, or -1.
    [[nodiscard]] int fd() const noexcept { return fd_; }

    /// Gives the path of the other side.
    [[nodiscard]] std::string path() const { return ::ptsname(fd_); }

private:
    int fd_;
};

/// Bytes go both ways through a port on a pseudo terminal, and a read with no bytes ends at the time.
TEST(SerialPort, PseudoTerminal) {
    PseudoTerminal pty;
    if (pty.fd() < 0) {
        GTEST_SKIP() << "This system has no pseudo terminals.";
    }
    auto port = dc::fs::open_serial_port(pty.path());
    ASSERT_TRUE(port.ok()) << port.error().message;
    auto& p = *port.value();
    ASSERT_TRUE(p.set_baud(115200).ok());

    const std::array<dc::u8, 3> sent{1, 2, 3};
    ASSERT_EQ(::write(pty.fd(), sent.data(), sent.size()), 3);
    std::array<dc::u8, 8> got{};
    auto n = p.read(got, 1000);
    ASSERT_TRUE(n.ok()) << n.error().message;
    ASSERT_EQ(n.value(), 3U);
    EXPECT_EQ(got[2], 3);

    ASSERT_TRUE(p.write(sent).ok());
    pollfd ready{pty.fd(), POLLIN, 0};
    ASSERT_EQ(::poll(&ready, 1, 1000), 1);
    EXPECT_EQ(::read(pty.fd(), got.data(), got.size()), 3);

    auto none = p.read(got, 10);
    ASSERT_TRUE(none.ok());
    EXPECT_EQ(none.value(), 0U);
    EXPECT_TRUE(p.flush_input().ok());
    EXPECT_TRUE(p.flush_output().ok());
    EXPECT_TRUE(p.reopen().ok());
}

#endif

/// A port that does not exist gives not_found.
TEST(SerialPort, MissingPort) {
    auto port = dc::fs::open_serial_port("/dev/dc-no-such-port");
    ASSERT_FALSE(port.ok());
}

}  // namespace
