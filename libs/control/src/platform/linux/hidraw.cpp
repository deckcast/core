// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "hidraw.hpp"

#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cstring>
#include <fstream>
#include <iterator>
#include <mutex>
#include <regex>
#include <thread>
#include <utility>

namespace dc::control {

namespace detail {

namespace {

/// The largest report that the reader takes, with its report ID.
constexpr std::size_t max_report = 4097;

/// Reads the input reports of an open hidraw device on a thread of its own, and writes its output
/// reports.
class HidrawConnection final : public HidConnection {
public:
    /// Starts the thread that reads the open device file fd. The connection owns fd and the pipe.
    HidrawConnection(int fd, int wake_read, int wake_write, bool report_ids, HidReceiver receiver)
        : fd_(fd),
          wake_read_(wake_read),
          wake_write_(wake_write),
          report_ids_(report_ids),
          receiver_(std::move(receiver)) {
        thread_ = std::thread([this] { run(); });
    }

    /// Stops the thread and closes the device file.
    ~HidrawConnection() override {
        const char byte = 1;
        [[maybe_unused]] const auto n = ::write(wake_write_, &byte, 1);
        thread_.join();
        ::close(fd_);
        ::close(wake_read_);
        ::close(wake_write_);
    }

    HidrawConnection(const HidrawConnection&) = delete;
    HidrawConnection& operator=(const HidrawConnection&) = delete;

    /// Writes one output report: the report ID (0 for a device with no IDs), then the data.
    Result<void> send(std::uint8_t report_id, std::span<const std::uint8_t> data) override {
        std::vector<std::uint8_t> bytes(data.size() + 1, 0);
        bytes[0] = report_id;
        std::copy(data.begin(), data.end(), bytes.begin() + 1);
        std::lock_guard lock(write_mutex_);
        for (int attempt = 0; attempt < 50; ++attempt) {
            const auto n = ::write(fd_, bytes.data(), bytes.size());
            if (n >= 0) {
                return {};
            }
            if (errno == EINTR) {
                continue;
            }
            if (errno == EAGAIN) {
                pollfd p{fd_, POLLOUT, 0};
                ::poll(&p, 1, 10);
                continue;
            }
            alive_ = false;
            return fail(ErrorCode::io, std::string("A HID write failed: ") + std::strerror(errno));
        }
        return fail(ErrorCode::io, "A HID write timed out.");
    }

    /// Tells if the device still gives data.
    [[nodiscard]] bool alive() const noexcept override { return alive_.load(); }

private:
    /// Reads reports until the wake pipe has a byte, the device is removed or a read fails.
    void run() {
        std::array<std::uint8_t, max_report> buffer{};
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
                    const auto size = static_cast<std::size_t>(n);
                    if (report_ids_) {
                        receiver_(buffer[0], std::span<const std::uint8_t>(buffer.data() + 1, size - 1));
                    } else {
                        receiver_(0, std::span<const std::uint8_t>(buffer.data(), size));
                    }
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
    bool report_ids_;
    HidReceiver receiver_;
    std::mutex write_mutex_;
    std::atomic<bool> alive_{true};
    std::thread thread_;
};

/// Reads all bytes of a file, or gives no bytes.
std::vector<std::uint8_t> read_bytes(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

/// The facts of a device folder in sysfs.
struct SysInfo {
    std::uint16_t vendor{0};
    std::uint16_t product{0};
    std::string name;
    HidDescriptorInfo descriptor;
};

/// Reads the uevent file and the report descriptor of a device folder.
SysInfo read_sys_info(const std::filesystem::path& folder) {
    SysInfo info;
    std::ifstream uevent(folder / "device" / "uevent");
    std::string line;
    static const std::regex id_pattern("HID_ID=([0-9A-Fa-f]+):([0-9A-Fa-f]+):([0-9A-Fa-f]+)");
    while (std::getline(uevent, line)) {
        std::smatch m;
        if (std::regex_match(line, m, id_pattern)) {
            info.vendor = static_cast<std::uint16_t>(std::stoul(m[2].str(), nullptr, 16) & 0xFFFFU);
            info.product = static_cast<std::uint16_t>(std::stoul(m[3].str(), nullptr, 16) & 0xFFFFU);
        } else if (line.rfind("HID_NAME=", 0) == 0) {
            info.name = line.substr(9);
        }
    }
    const auto descriptor = read_bytes(folder / "device" / "report_descriptor");
    info.descriptor = parse_hid_descriptor(descriptor);
    return info;
}

/// The HID device files of the kernel.
class HidrawBackend final : public HidBackend {
public:
    /// Uses the folder of the device information and the folder of the device files.
    HidrawBackend(std::filesystem::path sys_dir, std::filesystem::path dev_dir)
        : sys_dir_(std::move(sys_dir)), dev_dir_(std::move(dev_dir)) {}

    /// Gives a device for each hidrawN folder, in number order.
    Result<std::vector<HidDeviceInfo>> devices() override {
        std::error_code ec;
        if (!std::filesystem::is_directory(sys_dir_, ec)) {
            return std::vector<HidDeviceInfo>{};  // No HID devices, or no hidraw driver.
        }
        static const std::regex pattern("hidraw([0-9]+)");
        std::vector<std::pair<int, std::string>> found;
        for (const auto& entry : std::filesystem::directory_iterator(sys_dir_, ec)) {
            const auto file = entry.path().filename().string();
            std::smatch m;
            if (std::regex_match(file, m, pattern)) {
                found.emplace_back(std::stoi(m[1].str()), file);
            }
        }
        if (ec) {
            return fail(ErrorCode::io, "Cannot read " + sys_dir_.string() + ": " + ec.message());
        }
        std::sort(found.begin(), found.end());
        std::vector<HidDeviceInfo> out;
        for (const auto& [number, file] : found) {
            const auto info = read_sys_info(sys_dir_ / file);
            out.push_back({"hidraw:" + file, hid_device_name(info.name, info.vendor, info.product), info.vendor,
                           info.product, info.descriptor.usage_page, info.descriptor.usage});
        }
        return out;
    }

    /// Opens the device file for reading and writing, and starts the reader thread.
    Result<std::unique_ptr<HidConnection>> open(const HidDeviceInfo& device, HidReceiver receiver) override {
        constexpr std::string_view prefix = "hidraw:";
        if (device.id.rfind(prefix, 0) != 0 || device.id.find('/') != std::string::npos) {
            return fail(ErrorCode::invalid_argument, "The device " + device.id + " is not a hidraw device.");
        }
        const auto file = device.id.substr(prefix.size());
        const bool report_ids = read_sys_info(sys_dir_ / file).descriptor.report_ids;
        const auto path = dev_dir_ / file;
        const int fd = ::open(path.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) {
            const int error = errno;
            const auto code = error == ENOENT || error == ENODEV || error == ENXIO  ? ErrorCode::not_found
                              : error == EACCES || error == EPERM || error == EBUSY ? ErrorCode::conflict
                                                                                    : ErrorCode::io;
            return fail(code, "Cannot open the HID device " + device.name + ": " + std::strerror(error));
        }
        std::array<int, 2> wake{};
        if (::pipe2(wake.data(), O_CLOEXEC) != 0) {
            ::close(fd);
            return fail(ErrorCode::io, "Cannot make a pipe for the HID reader.");
        }
        return std::unique_ptr<HidConnection>(
            new HidrawConnection(fd, wake[0], wake[1], report_ids, std::move(receiver)));
    }

private:
    std::filesystem::path sys_dir_;
    std::filesystem::path dev_dir_;
};

}  // namespace

/// Makes the hidraw back end with the given folders.
std::unique_ptr<HidBackend> make_hidraw_backend(std::filesystem::path sys_dir, std::filesystem::path dev_dir) {
    return std::make_unique<HidrawBackend>(std::move(sys_dir), std::move(dev_dir));
}

}  // namespace detail

/// Gives the hidraw back end of /sys/class/hidraw and /dev.
std::unique_ptr<HidBackend> make_system_hid_backend() {
    return detail::make_hidraw_backend("/sys/class/hidraw", "/dev");
}

}  // namespace dc::control
