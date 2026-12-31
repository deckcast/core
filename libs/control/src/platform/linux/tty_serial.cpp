// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "tty_serial.hpp"

#include <algorithm>
#include <charconv>
#include <fstream>
#include <utility>

#include "platform/posix/posix_serial.hpp"

namespace dc::control {

namespace detail {

namespace {

/// Reads the first line of a file, or gives empty text.
std::string first_line(const std::filesystem::path& path) {
    std::ifstream in(path);
    std::string line;
    std::getline(in, line);
    return line;
}

/// Reads a file with a hexadecimal number, or gives 0.
u16 hex_file(const std::filesystem::path& path) {
    const std::string line = first_line(path);
    u16 value = 0;
    std::from_chars(line.data(), line.data() + line.size(), value, 16);
    return value;
}

/// The tty files of USB devices. The fixed serial ports of a computer are not in the list, because Linux also shows the
/// ones that do not exist.
class TtyBackend final : public SerialBackend {
public:
    /// Uses the folder of the device information and the folder of the device files.
    TtyBackend(std::filesystem::path sys_dir, std::filesystem::path dev_dir)
        : sys_dir_(std::move(sys_dir)), dev_dir_(std::move(dev_dir)) {}

    /// Gives the ttyUSB and ttyACM files, in name order.
    Result<std::vector<SerialPortInfo>> ports() override {
        std::vector<SerialPortInfo> out;
        std::error_code ec;
        for (const auto& entry : std::filesystem::directory_iterator(sys_dir_, ec)) {
            const auto file = entry.path().filename().string();
            if (file.starts_with("ttyUSB") || file.starts_with("ttyACM")) {
                out.push_back(info(entry.path(), (dev_dir_ / file).string()));
            }
        }
        std::ranges::sort(out, {}, &SerialPortInfo::path);
        return out;
    }

    /// Opens the device file.
    Result<std::unique_ptr<SerialConnection>> open(const std::string& path) override { return open_posix_serial(path); }

private:
    /// Goes up from the interface of the tty to the USB device, which has the IDs and the name.
    static SerialPortInfo info(const std::filesystem::path& folder, std::string path) {
        SerialPortInfo out{path, path, {}};
        std::error_code ec;
        auto at = std::filesystem::canonical(folder / "device", ec);
        for (int i = 0; i < 4 && !ec && !at.empty(); ++i, at = at.parent_path()) {
            if (const u16 vendor = hex_file(at / "idVendor"); vendor != 0) {
                out.usb = {vendor, hex_file(at / "idProduct")};
                if (const auto product = first_line(at / "product"); !product.empty()) {
                    out.name = product;
                }
                break;
            }
        }
        return out;
    }

    std::filesystem::path sys_dir_;
    std::filesystem::path dev_dir_;
};

}  // namespace

/// Makes the back end with the given folders.
std::unique_ptr<SerialBackend> make_tty_backend(std::filesystem::path sys_dir, std::filesystem::path dev_dir) {
    return std::make_unique<TtyBackend>(std::move(sys_dir), std::move(dev_dir));
}

}  // namespace detail

/// Gives the back end of /sys/class/tty and /dev.
std::unique_ptr<SerialBackend> make_system_serial_backend() {
    return detail::make_tty_backend("/sys/class/tty", "/dev");
}

}  // namespace dc::control
