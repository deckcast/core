// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A driver for Greaseweazle USB floppy adapters, and the read and write of whole floppy disks through them.
///
/// The board is a USB CDC ACM serial device (USB ID 1209:4D69). The host sends a command as a command byte, the
/// length of the whole command and its arguments (little endian); the board answers with the command byte and an
/// acknowledgement code (0 is okay), and then the result of the command. A change of the baud rate to 10000 clears
/// the command state of the board. The command codes, the acknowledgement codes and the layouts of the results come
/// from the public domain host tools of Greaseweazle (greaseweazle/usb.py, Keir Fraser), which the user allowed as the
/// description of the protocol. The code here is written for DeckCast; no code of the host tools is in it.
///
/// read_floppy() reads each track side as flux, turns it into MFM bit cells (flux.hpp) and decodes its sectors with
/// decode_mfm_track() of hfe.hpp. write_floppy() encodes each track as MFM (encode_mfm_track()) and writes its flux
/// from one index pulse to the next, and can read each track back to verify it.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/fat_image.hpp>
#include <deckcast/fs/flux.hpp>
#include <deckcast/fs/flux_map.hpp>
#include <deckcast/fs/serial_port.hpp>

#include <atomic>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace dc::fs {

/// The USB vendor ID of a Greaseweazle board.
inline constexpr u16 kGreaseweazleVendor = 0x1209;
/// The USB product ID of a Greaseweazle board.
inline constexpr u16 kGreaseweazleProduct = 0x4D69;

/// The command codes of the board.
enum class GwCommand : u8 {
    get_info = 0,
    update = 1,
    seek = 2,
    head = 3,
    set_params = 4,
    get_params = 5,
    motor = 6,
    read_flux = 7,
    write_flux = 8,
    get_flux_status = 9,
    get_index_times = 10,
    switch_fw_mode = 11,
    select = 12,
    deselect = 13,
    set_bus_type = 14,
    set_pin = 15,
    reset = 16,
    erase_flux = 17,
    source_bytes = 18,
    sink_bytes = 19,
    get_pin = 20,
    test_mode = 21,
    no_click_step = 22,
};

/// The acknowledgement codes of the board.
enum class GwAck : u8 {
    okay = 0,
    bad_command = 1,
    no_index = 2,
    no_track0 = 3,
    flux_overflow = 4,
    flux_underflow = 5,
    write_protected = 6,
    no_unit = 7,
    no_bus = 8,
    bad_unit = 9,
    bad_pin = 10,
    bad_cylinder = 11,
    out_of_sram = 12,
    out_of_flash = 13,
};

/// Gives the text of an acknowledgement code, for example "Disk is write protected".
[[nodiscard]] std::string to_string(GwAck ack);

/// The floppy bus of the drive.
enum class FloppyBus : u8 {
    ibm_pc = 1,   ///< A PC drive cable: units 0 (A) and 1 (B).
    shugart = 2,  ///< A Shugart bus: units 0 to 3 (DS0 to DS3).
};

/// The facts that the board gives about itself.
struct GreaseweazleInfo {
    u32 major{0};               ///< The major version of the firmware.
    u32 minor{0};               ///< The minor version of the firmware.
    bool main_firmware{false};  ///< False when the board runs its update loader.
    u32 max_command{0};         ///< The highest command code that the firmware takes.
    u32 sample_freq{0};         ///< The ticks of one second of the flux timings.
    u32 hw_model{0};            ///< The hardware model (1 for F1, 4 for V4, 7 for F7 and others).
    u32 hw_submodel{0};         ///< The hardware submodel.
    u32 usb_speed{0};           ///< The USB speed: 0 full speed, 1 high speed.
};

/// A Greaseweazle board on a serial port.
class Greaseweazle {
public:
    /// Clears the command state of the board on the port and reads its facts. It fails with unsupported when the
    /// board runs its update loader or a firmware older than 0.31.
    [[nodiscard]] static Result<Greaseweazle> open(std::unique_ptr<SerialPort> port);

    /// Gives the facts of the board.
    [[nodiscard]] const GreaseweazleInfo& info() const noexcept { return info_; }

    /// Sets the bus type of the drive cable.
    [[nodiscard]] Result<void> set_bus(FloppyBus bus);
    /// Selects a drive unit.
    [[nodiscard]] Result<void> select(u8 unit);
    /// Deselects the drive.
    [[nodiscard]] Result<void> deselect();
    /// Turns the motor of a drive unit on or off.
    [[nodiscard]] Result<void> motor(u8 unit, bool on);
    /// Moves the heads to a cylinder and selects a head. It checks the track 0 signal (pin 26) at cylinder 0.
    [[nodiscard]] Result<void> seek(s32 cylinder, u8 head);
    /// Reads the level of a pin of the drive cable.
    [[nodiscard]] Result<bool> get_pin(u8 pin);
    /// Sets the board to its state after power on.
    [[nodiscard]] Result<void> reset();
    /// Reads the flux of the current track for a number of revolutions (index to index), or for a number of ticks
    /// when ticks is not 0. A flux overflow is tried again up to five times.
    [[nodiscard]] Result<FluxTrack> read_flux(u32 revolutions, u32 ticks = 0);
    /// Writes flux to the current track, from the index pulse when cue_at_index is true, and stops at the next index
    /// pulse when terminate_at_index is true. A flux underflow is tried again up to five times.
    [[nodiscard]] Result<void> write_flux(std::span<const u32> flux, bool cue_at_index = true,
                                          bool terminate_at_index = true);
    /// Erases the current track for a number of ticks.
    [[nodiscard]] Result<void> erase(u32 ticks);

private:
    /// Keeps the port.
    explicit Greaseweazle(std::unique_ptr<SerialPort> port) : port_(std::move(port)) {}
    /// Sends a command and checks its acknowledgement. The code goes to last_ack_.
    [[nodiscard]] Result<void> command(std::span<const u8> bytes);
    /// Clears the command state: 10000 baud, then 9600 baud, and opens the port again.
    [[nodiscard]] Result<void> clear_comms();

    std::unique_ptr<SerialPort> port_;
    GreaseweazleInfo info_;
    GwAck last_ack_{GwAck::okay};
};

/// The ports of the USB serial devices with the USB ID of a Greaseweazle board (on macOS, all USB modem ports).
[[nodiscard]] std::vector<SerialPortInfo> list_greaseweazle_ports();

/// Opens the board on a port, or on the first port of list_greaseweazle_ports() when the port is empty.
[[nodiscard]] Result<Greaseweazle> open_greaseweazle(const std::string& port = {});

/// How the sectors of a track side are encoded.
enum class TrackEncoding : u8 {
    ibm_mfm,    ///< ISO/IBM MFM (PC, Atari ST and the other FAT disks): a sector ID and a data field with CRCs.
    amiga_mfm,  ///< Amiga MFM: 11 or 22 sectors of 512 bytes with odd and even bits and checksums, from sector 0.
};

/// The tracks of a floppy format as the drive sees them.
struct FloppyTrackGeometry {
    u32 cylinders{80};          ///< The cylinders.
    u32 heads{2};               ///< The sides.
    u32 sectors{18};            ///< The sectors of a track side.
    u32 sector_bytes{512};      ///< The bytes of a sector.
    u32 first_sector{1};        ///< The number of the first sector.
    double cell_us{1.0};        ///< The width of an MFM bit cell: 2 µs (250 kbit/s), 1 µs (500) or 0.5 µs (1000).
    usize track_cells{200000};  ///< The cells of one revolution.
    u32 gap3{84};               ///< The bytes of gap 3 when the track is written.
    u32 rpm{300};               ///< The speed of the drive.
    TrackEncoding encoding{TrackEncoding::ibm_mfm};  ///< How the sectors are encoded.
};

/// Gives the tracks of a floppy format: double density for up to 11 sectors (with 300 rpm), the 1.2 MB format at
/// 360 rpm, high density for 18 to 21 sectors and extra density for 36 sectors. It picks the largest gap 3, up to
/// 84 bytes, that lets the sectors fit. It fails with unsupported when the sectors do not fit a track.
[[nodiscard]] Result<FloppyTrackGeometry> track_geometry(const FloppyFormat& format);

/// Gives the tracks of an Amiga disk: 80 cylinders, 2 heads and 11 sectors (double density, 880 KB) or 22 sectors
/// (high density, 1.76 MB) of 512 bytes from sector 0, at 300 rpm.
[[nodiscard]] FloppyTrackGeometry amiga_track_geometry(bool high_density);

/// Encodes the sectors (in order) of one track side of the geometry as MFM cells of one revolution. It fails with
/// invalid_argument when the sectors do not agree with the geometry.
[[nodiscard]] Result<CellTrack> encode_track_side(const FloppyTrackGeometry& geometry, u32 cylinder, u32 head,
                                                  const std::vector<std::vector<u8>>& sectors);

/// The drive of a read or a write.
struct FloppyDriveOptions {
    FloppyBus bus{FloppyBus::ibm_pc};  ///< The bus of the cable.
    u8 unit{0};                        ///< The drive unit: 0 is A, 1 is B.
    bool double_step{false};           ///< Step two cylinders for each track: a 40-track disk in an 80-track drive.
};

/// One sector that could not be read or verified.
struct FloppySectorError {
    u32 cylinder{0};      ///< The cylinder.
    u32 head{0};          ///< The head.
    u32 sector{0};        ///< The sector number.
    std::string problem;  ///< What went wrong, for example "not found" or "bad data CRC".
};

/// What read_floppy() and write_floppy() did.
struct FloppyReport {
    std::vector<u8> image;               ///< The sectors in order (read only). A bad sector is zeros.
    std::vector<FloppySectorError> bad;  ///< The sectors that failed.
    u32 retried_tracks{0};               ///< The track sides that needed another try.
    FluxMap flux;  ///< Where each sector is on each side (see flux_map.hpp): a flux image, or a read of read_floppy().
};

/// The progress of a read or a write: the cylinder and the head that the drive works on now.
using FloppyProgress = std::function<void(u32 cylinder, u32 head)>;

/// The options of read_floppy().
struct FloppyReadOptions {
    FloppyDriveOptions drive;   ///< The drive.
    u32 revolutions{2};         ///< The revolutions that each read takes.
    u32 retries{3};             ///< The reads of a track side again when sectors are missing or bad.
    bool stop_on_error{false};  ///< Stop with an error at the first sector that cannot be read.
};

/// The options of write_floppy().
struct FloppyWriteOptions {
    FloppyDriveOptions drive;  ///< The drive.
    bool verify{true};         ///< Read each track back and compare it.
    u32 retries{2};            ///< The writes of a track again when the verify fails.
};

/// Reads all sectors of a disk, track by track and side by side. A sector that stays bad after the retries is zeros
/// in the image and goes into the report, unless stop_on_error is true. A cancel stops it with conflict.
[[nodiscard]] Result<FloppyReport> read_floppy(Greaseweazle& gw, const FloppyTrackGeometry& geometry,
                                               const FloppyReadOptions& options = {},
                                               const FloppyProgress& progress = {},
                                               const std::atomic<bool>* cancel = nullptr);

/// Writes an image (the sectors in order) to a disk, track by track, and verifies each track when asked. It fails
/// with invalid_argument when the image does not have the size of the geometry, and with io when the disk is write
/// protected. A cancel stops it with conflict.
[[nodiscard]] Result<FloppyReport> write_floppy(Greaseweazle& gw, const FloppyTrackGeometry& geometry,
                                                std::span<const u8> image, const FloppyWriteOptions& options = {},
                                                const FloppyProgress& progress = {},
                                                const std::atomic<bool>* cancel = nullptr);

}  // namespace dc::fs
