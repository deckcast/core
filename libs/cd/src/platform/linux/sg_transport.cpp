// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/cd/drive.hpp>

#include <fcntl.h>
#include <scsi/sg.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <limits>

namespace dc::cd {

namespace {

/// Sends SCSI commands through the SG_IO ioctl of Linux. It works with /dev/sr* and /dev/sg* devices.
class SgTransport final : public ScsiTransport {
public:
    /// Takes an open file descriptor.
    explicit SgTransport(int fd) noexcept : fd_(fd) {}

    /// Closes the device.
    ~SgTransport() override { ::close(fd_); }

    SgTransport(const SgTransport&) = delete;
    SgTransport& operator=(const SgTransport&) = delete;

    /// Sends a command with SG_IO.
    Result<ScsiStatus> execute(const Cdb& cdb, std::span<std::uint8_t> data, DataDirection direction,
                               std::chrono::milliseconds timeout) override {
        if (data.size() > std::numeric_limits<unsigned int>::max()) {
            return fail(ErrorCode::invalid_argument, "The SCSI data buffer is too large");
        }
        std::array<std::uint8_t, 64> sense{};
        std::array<unsigned char, 16> command{};
        std::memcpy(command.data(), cdb.bytes.data(), cdb.size);
        sg_io_hdr_t io{};
        io.interface_id = 'S';
        io.cmdp = command.data();
        io.cmd_len = static_cast<unsigned char>(cdb.size);
        io.sbp = sense.data();
        io.mx_sb_len = static_cast<unsigned char>(sense.size());
        io.dxferp = data.empty() ? nullptr : data.data();
        io.dxfer_len = static_cast<unsigned int>(data.size());
        io.dxfer_direction = direction == DataDirection::from_device ? SG_DXFER_FROM_DEV
                             : direction == DataDirection::to_device ? SG_DXFER_TO_DEV
                                                                     : SG_DXFER_NONE;
        io.timeout = static_cast<unsigned int>(timeout.count());
        if (::ioctl(fd_, SG_IO, &io) < 0) {
            return fail(ErrorCode::io, std::string("SG_IO failed: ") + std::strerror(errno));
        }
        // DRIVER_SENSE (08h) comes with a CHECK CONDITION and is not an error; the low bits are.
        if (io.host_status != 0 || (io.driver_status & 0x07U) != 0) {
            return fail(ErrorCode::io, "The SCSI host or driver reported an error");
        }
        ScsiStatus status;
        status.status = io.status;
        status.transferred = data.size() - static_cast<std::size_t>(std::max(io.resid, 0));
        if (io.status != 0 && io.sb_len_wr > 0) {
            if (auto parsed = parse_sense(std::span<const std::uint8_t>(sense.data(), io.sb_len_wr)); parsed.ok()) {
                status.sense = parsed.value();
            }
        }
        return status;
    }

private:
    int fd_;
};

}  // namespace

/// Opens the SG_IO transport of a device such as /dev/sr0.
Result<std::unique_ptr<ScsiTransport>> open_scsi_transport(const std::string& device) {
    // O_NONBLOCK opens a drive without a disc. Commands need read and write access on some kernels.
    int fd = ::open(device.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0 && (errno == EACCES || errno == EROFS)) {
        fd = ::open(device.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    }
    if (fd < 0) {
        const int error = errno;
        return fail(error == ENOENT ? ErrorCode::not_found : ErrorCode::io,
                    "Cannot open " + device + ": " + std::strerror(error));
    }
    int version = 0;
    if (::ioctl(fd, SG_GET_VERSION_NUM, &version) < 0 || version < 30000) {
        ::close(fd);
        return fail(ErrorCode::unsupported, device + " does not support SG_IO");
    }
    return std::unique_ptr<ScsiTransport>(std::make_unique<SgTransport>(fd));
}

/// Lists the CD drives: the /dev/sr devices that exist.
std::vector<std::string> list_cd_drives() {
    std::vector<std::string> drives;
    for (int i = 0; i < 32; ++i) {
        const std::string path = "/dev/sr" + std::to_string(i);
        struct stat info {};
        if (::stat(path.c_str(), &info) == 0 && S_ISBLK(info.st_mode)) {
            drives.push_back(path);
        }
    }
    return drives;
}

}  // namespace dc::cd
