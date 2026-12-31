// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// CD drives: a SCSI transport for each operating system and a Drive that sends MMC commands.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/cd/cdtext.hpp>
#include <deckcast/cd/mmc.hpp>
#include <deckcast/cd/toc.hpp>

#include <chrono>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace dc::cd {

/// The direction of the data of a SCSI command.
enum class DataDirection {
    none,         ///< The command has no data.
    from_device,  ///< The drive sends data, for example READ CD.
    to_device,    ///< The program sends data, for example MODE SELECT.
};

/// The status of a SCSI command that the drive received.
struct ScsiStatus {
    int status{0};         ///< The SCSI status byte. 0 is GOOD; 2 is CHECK CONDITION.
    Sense sense;           ///< The sense data when the status is CHECK CONDITION.
    usize transferred{0};  ///< The number of data bytes transferred, when the system reports it.

    /// Tells if the command succeeded.
    [[nodiscard]] bool good() const noexcept { return status == 0; }
};

/// Sends SCSI commands to one drive. Each operating system has one implementation; tests use an
/// emulated drive.
class ScsiTransport {
public:
    /// Releases the transport and closes the device.
    virtual ~ScsiTransport() = default;

    /// Sends a command with a data buffer. It fails with io when the system cannot send the command
    /// (the device is gone, or the system refused the request). A command that the drive refused gives
    /// a status with sense data, not a failure.
    [[nodiscard]] virtual Result<ScsiStatus> execute(const Cdb& cdb, std::span<u8> data, DataDirection direction,
                                                     std::chrono::milliseconds timeout) = 0;
};

/// Opens the SCSI transport of a drive: a device path such as "/dev/sr0" on Linux, a drive letter
/// such as "D:" on Windows, or a name from list_cd_drives() such as "iokit:0x100000a3c" on macOS
/// (the BSD name of the disc, such as "disk4", also works). On macOS, the transport unmounts the
/// disc and holds exclusive access to the drive until it is released; then the disc is mounted again.
/// It fails with unsupported on systems without a back end, with not_found when the device does not
/// exist, with conflict when another program uses the drive, and with io when it cannot open it.
[[nodiscard]] Result<std::unique_ptr<ScsiTransport>> open_scsi_transport(const std::string& device);

/// Lists the CD drives of the system as device names for open_scsi_transport().
[[nodiscard]] std::vector<std::string> list_cd_drives();

/// A CD drive: MMC commands with their responses decoded.
class Drive {
public:
    /// Makes a drive from a transport.
    explicit Drive(std::unique_ptr<ScsiTransport> transport) : transport_(std::move(transport)) {}

    /// Opens a drive by its device name (see open_scsi_transport()).
    [[nodiscard]] static Result<Drive> open(const std::string& device);

    /// Gives the vendor, product and firmware revision.
    [[nodiscard]] Result<DriveIdentity> identity();

    /// Tells if the drive has a disc and is ready. It fails with not_found when the drive has no disc.
    [[nodiscard]] Result<void> ready();

    /// Reads the TOC (format 0).
    [[nodiscard]] Result<Toc> read_toc();

    /// Reads the session information (format 1): the start of the last complete session. A multisession disc
    /// gets its next session from the volume of that session. It works on CD, DVD and BD drives.
    [[nodiscard]] Result<SessionInfo> read_session_info();

    /// Reads the full TOC (format 2), with sessions. Some drives do not support it.
    [[nodiscard]] Result<Toc> read_full_toc();

    /// Reads the TOC: the full TOC when the drive gives it, otherwise format 0.
    [[nodiscard]] Result<Toc> read_best_toc();

    /// Reads the CD-TEXT. It fails with not_found when the disc has no CD-TEXT.
    [[nodiscard]] Result<CdText> read_cd_text();

    /// Reads audio sectors with READ CD into a buffer of count * read_cd_sector_size(c2, subchannel) bytes.
    /// A drive that reports a medium error gives a failure with io and the sense in the message.
    [[nodiscard]] Result<void> read_audio(s32 lba, u32 count, C2Mode c2, SubchannelMode subchannel,
                                          std::span<u8> buffer);

    /// Reads sectors of all types (audio and data) as on the disc with READ CD into a buffer of
    /// count * read_cd_sector_size(C2Mode::none, subchannel) bytes: 2352 bytes of each sector, then its
    /// sub-channel data. Disc images (BIN files) and CD-i discs use it.
    [[nodiscard]] Result<void> read_raw(s32 lba, u32 count, SubchannelMode subchannel, std::span<u8> buffer);

    /// Reads count data sectors (2048 bytes each, Mode 1 or DVD and BD) from an LBA with READ (10).
    /// The buffer must have count * 2048 bytes. It fails with invalid_argument for a small buffer, and
    /// with the failure of the drive.
    [[nodiscard]] Result<void> read_data(s32 lba, u16 count, std::span<u8> buffer);

    /// Gives the number of sectors of a data disc with READ CAPACITY. It fails with parse for a size that is too
    /// large.
    [[nodiscard]] Result<s32> read_capacity();

    /// Sets the read speed in kB/s (176 kB/s is 1x; 0xFFFF is the maximum).
    [[nodiscard]] Result<void> set_speed(u16 read_kbps);
    /// Sets the read speed in kB/s and the rotation (constant linear or angular velocity).
    [[nodiscard]] Result<void> set_speed(u16 read_kbps, Rotation rotation);

    /// Opens or closes the tray.
    [[nodiscard]] Result<void> eject(bool open);

    /// Reads the disc information: the status of the disc, CD-RW or not, the lead-in start and the capacity.
    [[nodiscard]] Result<DiscInformation> read_disc_information();

    /// Reads the current profile with GET CONFIGURATION: the kind of the disc in the drive (see
    /// dc::cd::profile). A drive without a disc gives profile::none.
    [[nodiscard]] Result<u16> current_profile();

    /// Reads the physical format of a layer of a DVD (READ DISC STRUCTURE format 00h): the book type, the
    /// layers and the end of layer 0. It fails with the refusal of the drive for a disc that is not a DVD.
    [[nodiscard]] Result<PhysicalFormat> read_physical_format(u8 layer = 0);

    /// Reads the layer boundary of a recordable dual-layer DVD (READ DISC STRUCTURE format 20h): the L0
    /// capacity that the drive will use.
    [[nodiscard]] Result<LayerBoundary> read_layer_boundary();

    /// Sets the layer break of a blank recordable dual-layer DVD (SEND DISC STRUCTURE format 20h): the
    /// number of sectors on layer 0. Send it before the first write.
    [[nodiscard]] Result<void> set_layer_break(u32 l0_sectors);

    /// Gives the transport, for commands that this class does not have.
    [[nodiscard]] ScsiTransport& transport() noexcept { return *transport_; }

    /// Sends a command and turns a refused command into an error. The error message has the sense data.
    /// Use last_sense() to see the sense data of the last refused command.
    [[nodiscard]] Result<ScsiStatus> run(const Cdb& cdb, std::span<u8> data, DataDirection direction,
                                         std::chrono::milliseconds timeout = std::chrono::seconds(30));

    /// Gives the sense data of the last command that the drive refused.
    [[nodiscard]] const Sense& last_sense() const noexcept { return last_sense_; }

private:
    /// Reads a TOC response of a format, first the header and then the whole response.
    [[nodiscard]] Result<std::vector<u8>> toc_response(TocFormat format, u8 track);

    std::unique_ptr<ScsiTransport> transport_;
    Sense last_sense_;
};

}  // namespace dc::cd
