// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "rawmidi.hpp"

#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cstring>
#include <fstream>
#include <regex>
#include <thread>
#include <tuple>
#include <utility>

namespace dc::control {

namespace detail {

namespace {

/// Reads the bytes of a raw MIDI input on a thread of its own.
class RawInput final : public MidiConnection {
public:
    /// Starts the thread that reads the open device file fd. The connection owns fd.
    RawInput(int fd, int wake_read, int wake_write, MidiReceiver receiver)
        : fd_(fd), wake_read_(wake_read), wake_write_(wake_write), receiver_(std::move(receiver)) {
        thread_ = std::thread([this] { run(); });
    }

    /// Stops the thread and closes the device file.
    ~RawInput() override {
        const char byte = 1;
        [[maybe_unused]] const auto n = ::write(wake_write_, &byte, 1);
        thread_.join();
        ::close(fd_);
        ::close(wake_read_);
        ::close(wake_write_);
    }

    RawInput(const RawInput&) = delete;
    RawInput& operator=(const RawInput&) = delete;

    /// Refuses to write to an input.
    Result<void> send(std::span<const std::uint8_t>) override {
        return fail(ErrorCode::unsupported, "A MIDI input port cannot send.");
    }

    /// Tells if the device still gives data.
    [[nodiscard]] bool alive() const noexcept override { return alive_.load(); }

private:
    /// Reads until the wake pipe has a byte, the device is removed or a read fails.
    void run() {
        std::array<std::uint8_t, 1024> buffer{};
        while (true) {
            std::array<pollfd, 2> fds{{{fd_, POLLIN, 0}, {wake_read_, POLLIN, 0}}};
            const int ready = ::poll(fds.data(), fds.size(), -1);
            if (ready < 0) {
                if (errno == EINTR) {
                    continue;
                }
                alive_ = false;
                return;
            }
            if ((fds[1].revents & POLLIN) != 0) {
                return;
            }
            if ((fds[0].revents & POLLIN) != 0) {
                const auto n = ::read(fd_, buffer.data(), buffer.size());
                if (n > 0) {
                    receiver_(std::span<const std::uint8_t>(buffer.data(), static_cast<std::size_t>(n)));
                    continue;
                }
                if (n < 0 && (errno == EAGAIN || errno == EINTR)) {
                    continue;
                }
                alive_ = false;
                return;
            }
            if ((fds[0].revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) {
                alive_ = false;
                return;
            }
        }
    }

    int fd_;
    int wake_read_;
    int wake_write_;
    MidiReceiver receiver_;
    std::atomic<bool> alive_{true};
    std::thread thread_;
};

/// Writes bytes to a raw MIDI output.
class RawOutput final : public MidiConnection {
public:
    /// Uses the open device file fd. The connection owns fd.
    explicit RawOutput(int fd) : fd_(fd) {}

    /// Closes the device file.
    ~RawOutput() override { ::close(fd_); }

    RawOutput(const RawOutput&) = delete;
    RawOutput& operator=(const RawOutput&) = delete;

    /// Writes all bytes. A failed write marks the connection as not alive.
    Result<void> send(std::span<const std::uint8_t> bytes) override {
        std::size_t done = 0;
        while (done < bytes.size()) {
            const auto n = ::write(fd_, bytes.data() + done, bytes.size() - done);
            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }
                alive_ = false;
                return fail(ErrorCode::io, std::string("A MIDI write failed: ") + std::strerror(errno));
            }
            done += static_cast<std::size_t>(n);
        }
        return {};
    }

    /// Tells if the last write worked.
    [[nodiscard]] bool alive() const noexcept override { return alive_.load(); }

private:
    int fd_;
    std::atomic<bool> alive_{true};
};

/// Reads the first line of a file, or gives empty text.
std::string first_line(const std::filesystem::path& path) {
    std::ifstream in(path);
    std::string line;
    std::getline(in, line);
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
        line.pop_back();
    }
    return line;
}

/// The raw MIDI device files of the kernel.
class RawMidiBackend final : public MidiBackend {
public:
    /// Uses the folder of the device files and the folder of the card information.
    RawMidiBackend(std::filesystem::path dev_dir, std::filesystem::path proc_dir)
        : dev_dir_(std::move(dev_dir)), proc_dir_(std::move(proc_dir)) {}

    /// Gives a port for each direction of each device file midiCxDy.
    Result<std::vector<MidiPort>> ports() override {
        std::error_code ec;
        if (!std::filesystem::is_directory(dev_dir_, ec)) {
            return std::vector<MidiPort>{};  // No sound devices.
        }
        static const std::regex pattern("midiC([0-9]+)D([0-9]+)");
        std::vector<std::tuple<int, int, std::string>> found;
        for (const auto& entry : std::filesystem::directory_iterator(dev_dir_, ec)) {
            const auto file = entry.path().filename().string();
            std::smatch m;
            if (std::regex_match(file, m, pattern)) {
                found.emplace_back(std::stoi(m[1].str()), std::stoi(m[2].str()), file);
            }
        }
        if (ec) {
            return fail(ErrorCode::io, "Cannot read " + dev_dir_.string() + ": " + ec.message());
        }
        std::sort(found.begin(), found.end());
        std::vector<MidiPort> out;
        for (const auto& [card, device, file] : found) {
            const auto info = proc_dir_ / ("card" + std::to_string(card)) / ("midi" + std::to_string(device));
            std::string name = first_line(info);
            bool input = true;
            bool output = true;
            if (!name.empty()) {
                std::ifstream in(info);
                std::string line;
                input = false;
                output = false;
                while (std::getline(in, line)) {
                    input = input || line.rfind("Input", 0) == 0;
                    output = output || line.rfind("Output", 0) == 0;
                }
            } else {
                name = first_line(proc_dir_ / ("card" + std::to_string(card)) / "id");
            }
            if (name.empty()) {
                name = "MIDI " + std::to_string(card) + "-" + std::to_string(device);
            }
            const std::string id = "rawmidi:" + file;
            if (input) {
                out.push_back({id, name, PortDirection::input});
            }
            if (output) {
                out.push_back({id, name, PortDirection::output});
            }
        }
        return out;
    }

    /// Opens the device file for reading and starts the reader thread.
    Result<std::unique_ptr<MidiConnection>> open_input(const MidiPort& port, MidiReceiver receiver) override {
        auto path = path_of(port);
        if (!path) {
            return path.error();
        }
        const int fd = ::open(path.value().c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) {
            return open_error(port, errno);
        }
        std::array<int, 2> wake{};
        if (::pipe2(wake.data(), O_CLOEXEC) != 0) {
            ::close(fd);
            return fail(ErrorCode::io, "Cannot make a pipe for the MIDI reader.");
        }
        return std::unique_ptr<MidiConnection>(new RawInput(fd, wake[0], wake[1], std::move(receiver)));
    }

    /// Opens the device file for writing, with blocking writes.
    Result<std::unique_ptr<MidiConnection>> open_output(const MidiPort& port) override {
        auto path = path_of(port);
        if (!path) {
            return path.error();
        }
        const int fd = ::open(path.value().c_str(), O_WRONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) {
            return open_error(port, errno);
        }
        const int flags = ::fcntl(fd, F_GETFL);
        if (flags >= 0) {
            ::fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);
        }
        return std::unique_ptr<MidiConnection>(new RawOutput(fd));
    }

private:
    /// Gives the device file of a port.
    Result<std::filesystem::path> path_of(const MidiPort& port) const {
        constexpr std::string_view prefix = "rawmidi:";
        if (port.id.rfind(prefix, 0) != 0 || port.id.find('/') != std::string::npos) {
            return fail(ErrorCode::invalid_argument, "The port " + port.id + " is not a raw MIDI port.");
        }
        return dev_dir_ / port.id.substr(prefix.size());
    }

    /// Gives the error of a failed open.
    static Error open_error(const MidiPort& port, int error) {
        const auto code = error == ENOENT || error == ENODEV || error == ENXIO ? ErrorCode::not_found
                          : error == EBUSY                                     ? ErrorCode::conflict
                                                                               : ErrorCode::io;
        return fail(code, "Cannot open the MIDI port " + port.name + ": " + std::strerror(error));
    }

    std::filesystem::path dev_dir_;
    std::filesystem::path proc_dir_;
};

}  // namespace

/// Makes the raw MIDI back end with the given folders.
std::unique_ptr<MidiBackend> make_rawmidi_backend(std::filesystem::path dev_dir, std::filesystem::path proc_dir) {
    return std::make_unique<RawMidiBackend>(std::move(dev_dir), std::move(proc_dir));
}

}  // namespace detail

/// Gives the raw MIDI back end of /dev/snd and /proc/asound.
std::unique_ptr<MidiBackend> make_system_backend() {
    return detail::make_rawmidi_backend("/dev/snd", "/proc/asound");
}

}  // namespace dc::control
