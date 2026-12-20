// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/amiga_track.hpp>
#include <deckcast/fs/greaseweazle.hpp>

#include <deckcast/fs/hfe.hpp>

#include <algorithm>
#include <array>
#include <map>
#include <utility>

namespace dc::fs {
namespace {

/// The baud rate that clears the command state of the board.
constexpr u32 kClearComms = 10000;
/// The normal baud rate.
constexpr u32 kNormal = 9600;
/// The wait for the answer to a command, in milliseconds.
constexpr u32 kTimeout = 5000;
/// The pin of the track 0 signal on the drive cable.
constexpr u8 kTrack0Pin = 26;
/// The tries of a flux read or write after an overflow or an underflow.
constexpr int kFluxTries = 6;
/// The bytes of the MFM track before the first sector: gap 4a, the sync, the index mark and gap 1.
constexpr u32 kTrackHead = 80 + 12 + 4 + 50;
/// The bytes of a sector on the track without gap 3 and without the data: the sync, the ID field and its CRC, gap 2,
/// the sync, the data mark and the CRC.
constexpr u32 kSectorOverhead = 12 + 4 + 4 + 2 + 22 + 12 + 4 + 2;

/// Reads a little-endian 32-bit value.
u32 le32(const u8* p) noexcept {
    return u32{p[0]} | (u32{p[1]} << 8U) | (u32{p[2]} << 16U) | (u32{p[3]} << 24U);
}

/// Puts a little-endian 32-bit value at the end of the bytes.
void put32(std::vector<u8>& out, u32 v) {
    for (int i = 0; i < 4; ++i) {
        out.push_back(static_cast<u8>(v >> (8U * static_cast<unsigned>(i))));
    }
}

/// Turns the board, motor and drive off at the end of a job, also on an error.
class DriveSession {
public:
    /// Sets the bus, selects the drive and starts the motor.
    static Result<DriveSession> start(Greaseweazle& gw, const FloppyDriveOptions& drive) {
        if (auto r = gw.set_bus(drive.bus); !r.ok()) {
            return r.error();
        }
        if (auto r = gw.select(drive.unit); !r.ok()) {
            return r.error();
        }
        DriveSession session(gw, drive.unit);
        if (auto r = gw.motor(drive.unit, true); !r.ok()) {
            return r.error();
        }
        return session;
    }

    /// Stops the motor and deselects the drive.
    ~DriveSession() {
        if (gw_ != nullptr) {
            (void)gw_->motor(unit_, false);
            (void)gw_->deselect();
        }
    }
    /// Moves the session.
    DriveSession(DriveSession&& other) noexcept : gw_(std::exchange(other.gw_, nullptr)), unit_(other.unit_) {}
    DriveSession(const DriveSession&) = delete;
    DriveSession& operator=(const DriveSession&) = delete;
    DriveSession& operator=(DriveSession&&) = delete;

private:
    /// Keeps the board and the unit.
    DriveSession(Greaseweazle& gw, u8 unit) : gw_(&gw), unit_(unit) {}

    Greaseweazle* gw_;
    u8 unit_;
};

/// Encodes and decodes the sectors of track sides in one TrackEncoding. read_floppy(), write_floppy() and
/// encode_track_side() use the codec of the geometry, so the drive loops are the same for each encoding.
class TrackCodec {
public:
    /// Makes the codec.
    TrackCodec() = default;
    TrackCodec(const TrackCodec&) = delete;
    TrackCodec& operator=(const TrackCodec&) = delete;
    /// Releases the codec.
    virtual ~TrackCodec() = default;
    /// Encodes the sectors (in order) of one track side as the cells of one revolution.
    [[nodiscard]] virtual Result<CellTrack> encode(const FloppyTrackGeometry& g, u32 cylinder, u32 head,
                                                   const std::vector<std::vector<u8>>& sectors) const = 0;
    /// Adds the good sectors of a decoded track side that belong to the cylinder and the head to good, keyed by
    /// sector number, and the sector numbers that were seen with a bad checksum to bad.
    virtual void collect(const CellTrack& cells, const FloppyTrackGeometry& g, u32 cylinder, u32 head,
                         std::map<u32, std::vector<u8>>& good, std::map<u32, std::string>& bad) const = 0;
    /// Makes the sector map of one read of a track side from its flux and its cells.
    [[nodiscard]] virtual FluxSideMap map(const FluxTrack& flux, const CellTrack& cells,
                                          const FluxSideFacts& facts) const = 0;
    /// Tells if the codec decodes Amiga tracks.
    [[nodiscard]] virtual bool amiga() const noexcept = 0;
};

/// The ISO/IBM MFM codec: the sector ID gives the cylinder and the sector number.
class IbmMfmCodec final : public TrackCodec {
public:
    /// Encodes the track with the gap 3 and the cells of the geometry.
    [[nodiscard]] Result<CellTrack> encode(const FloppyTrackGeometry& g, u32 cylinder, u32 head,
                                           const std::vector<std::vector<u8>>& sectors) const override {
        MfmTrackLayout layout;
        layout.cylinder = cylinder;
        layout.head = head;
        layout.first_sector = g.first_sector;
        layout.sector_bytes = g.sector_bytes;
        layout.gap3 = g.gap3;
        layout.cells = g.track_cells;
        return encode_mfm_track(layout, sectors);
    }

    /// Keeps the sectors with the cylinder, a number of the geometry and the sector size. The head of the drive gives
    /// the side.
    void collect(const CellTrack& cells, const FloppyTrackGeometry& g, u32 cylinder, u32 /*head*/,
                 std::map<u32, std::vector<u8>>& good, std::map<u32, std::string>& bad) const override {
        for (auto& s : decode_mfm_track(cells.bits)) {
            if (s.cylinder != cylinder || s.sector < g.first_sector || s.sector >= g.first_sector + g.sectors ||
                s.size != g.sector_bytes || good.count(s.sector) != 0) {
                continue;
            }
            if (s.header_ok && s.data_ok) {
                good[s.sector] = std::move(s.data);
                bad.erase(s.sector);
            } else {
                bad[s.sector] = s.header_ok ? "bad data CRC" : "bad header CRC";
            }
        }
    }

    /// Maps the ISO/IBM sectors of the cells.
    [[nodiscard]] FluxSideMap map(const FluxTrack& flux, const CellTrack& cells,
                                  const FluxSideFacts& facts) const override {
        return map_mfm_side(flux, facts, decode_mfm_track(cells.bits));
    }

    /// Gives false.
    [[nodiscard]] bool amiga() const noexcept override { return false; }
};

/// The Amiga MFM codec: the header gives the track number (cylinder × 2 + head) and the sector number, from 0.
class AmigaMfmCodec final : public TrackCodec {
public:
    /// Encodes the track with the track number of the cylinder and the head.
    [[nodiscard]] Result<CellTrack> encode(const FloppyTrackGeometry& /*g*/, u32 cylinder, u32 head,
                                           const std::vector<std::vector<u8>>& sectors) const override {
        return encode_amiga_mfm_track(cylinder * 2 + head, sectors);
    }

    /// Keeps the sectors with a good header for the track number and a sector number of the geometry.
    void collect(const CellTrack& cells, const FloppyTrackGeometry& g, u32 cylinder, u32 head,
                 std::map<u32, std::vector<u8>>& good, std::map<u32, std::string>& bad) const override {
        for (auto& s : decode_amiga_mfm_track(cells.bits, cells.count)) {
            if (!s.header_ok || s.track != cylinder * 2 + head || s.sector >= g.sectors || good.count(s.sector) != 0) {
                continue;
            }
            if (s.data_ok) {
                good[s.sector] = std::move(s.data);
                bad.erase(s.sector);
            } else {
                bad[s.sector] = "bad data checksum";
            }
        }
    }

    /// Maps the Amiga sectors of the cells.
    [[nodiscard]] FluxSideMap map(const FluxTrack& flux, const CellTrack& cells,
                                  const FluxSideFacts& facts) const override {
        return map_amiga_side(flux, facts, decode_amiga_mfm_track(cells.bits, cells.count));
    }

    /// Gives true.
    [[nodiscard]] bool amiga() const noexcept override { return true; }
};

/// Gives the codec of an encoding.
const TrackCodec& codec_of(TrackEncoding encoding) {
    static const IbmMfmCodec ibm;
    static const AmigaMfmCodec amiga;
    if (encoding == TrackEncoding::amiga_mfm) {
        return amiga;
    }
    return ibm;
}

/// Gives the error of a cancel.
Error cancelled() {
    return Error{ErrorCode::conflict, "The floppy job was stopped"};
}

}  // namespace

/// Names each code as the host tools do.
std::string to_string(GwAck ack) {
    switch (ack) {
        case GwAck::okay: return "Okay";
        case GwAck::bad_command: return "Bad command";
        case GwAck::no_index: return "No index pulse (is a disk in the drive?)";
        case GwAck::no_track0: return "Track 0 not found";
        case GwAck::flux_overflow: return "Flux overflow";
        case GwAck::flux_underflow: return "Flux underflow";
        case GwAck::write_protected: return "Disk is write protected";
        case GwAck::no_unit: return "No drive unit selected";
        case GwAck::no_bus: return "No bus type set";
        case GwAck::bad_unit: return "Invalid unit number";
        case GwAck::bad_pin: return "Invalid pin";
        case GwAck::bad_cylinder: return "Invalid cylinder";
        case GwAck::out_of_sram: return "Out of SRAM";
        case GwAck::out_of_flash: return "Out of flash";
    }
    return "Unknown error " + std::to_string(static_cast<int>(ack));
}

/// Clears the comms, sends GetInfo (firmware) and reads the 32-byte result.
Result<Greaseweazle> Greaseweazle::open(std::unique_ptr<SerialPort> port) {
    if (!port) {
        return fail(ErrorCode::invalid_argument, "No serial port");
    }
    Greaseweazle gw(std::move(port));
    if (auto r = gw.clear_comms(); !r.ok()) {
        return r.error();
    }
    const std::array<u8, 3> cmd{static_cast<u8>(GwCommand::get_info), 3, 0};
    if (auto r = gw.command(cmd); !r.ok()) {
        return r.error();
    }
    std::array<u8, 32> info{};
    if (auto r = read_exact(*gw.port_, info, kTimeout); !r.ok()) {
        return r.error();
    }
    gw.info_.major = info[0];
    gw.info_.minor = info[1];
    gw.info_.main_firmware = info[2] != 0;
    gw.info_.max_command = info[3];
    gw.info_.sample_freq = le32(info.data() + 4);
    gw.info_.hw_model = info[8] == 0 ? 1 : info[8];
    gw.info_.hw_submodel = info[9];
    gw.info_.usb_speed = info[10];
    if (!gw.info_.main_firmware) {
        return fail(ErrorCode::unsupported, "The Greaseweazle board runs its update loader; update its firmware");
    }
    if (gw.info_.major == 0 && gw.info_.minor < 31) {
        return fail(ErrorCode::unsupported, "The firmware of the Greaseweazle board is older than 0.31; update it");
    }
    if (gw.info_.sample_freq == 0) {
        return fail(ErrorCode::parse, "The Greaseweazle board gives no sample frequency");
    }
    return gw;
}

/// Changes the baud rate to 10000 and back, as the board expects.
Result<void> Greaseweazle::clear_comms() {
    if (auto r = port_->flush_output(); !r.ok()) {
        return r;
    }
    if (auto r = port_->set_baud(kClearComms); !r.ok()) {
        return r;
    }
    if (auto r = port_->set_baud(kNormal); !r.ok()) {
        return r;
    }
    if (auto r = port_->flush_input(); !r.ok()) {
        return r;
    }
    return port_->reopen();
}

/// Writes the command, reads the echo and the code, and gives an error for a code other than okay.
Result<void> Greaseweazle::command(std::span<const u8> bytes) {
    if (auto r = port_->write(bytes); !r.ok()) {
        return r;
    }
    std::array<u8, 2> answer{};
    if (auto r = read_exact(*port_, answer, kTimeout); !r.ok()) {
        return r;
    }
    if (answer[0] != bytes[0]) {
        return fail(ErrorCode::io, "The Greaseweazle board gave a wrong answer");
    }
    last_ack_ = static_cast<GwAck>(answer[1]);
    if (last_ack_ != GwAck::okay) {
        return fail(last_ack_ == GwAck::bad_command ? ErrorCode::unsupported : ErrorCode::io,
                    "Greaseweazle: " + to_string(last_ack_));
    }
    return {};
}

/// Sends SetBusType.
Result<void> Greaseweazle::set_bus(FloppyBus bus) {
    const std::array<u8, 3> cmd{static_cast<u8>(GwCommand::set_bus_type), 3, static_cast<u8>(bus)};
    return command(cmd);
}

/// Sends Select.
Result<void> Greaseweazle::select(u8 unit) {
    const std::array<u8, 3> cmd{static_cast<u8>(GwCommand::select), 3, unit};
    return command(cmd);
}

/// Sends Deselect.
Result<void> Greaseweazle::deselect() {
    const std::array<u8, 2> cmd{static_cast<u8>(GwCommand::deselect), 2};
    return command(cmd);
}

/// Sends Motor.
Result<void> Greaseweazle::motor(u8 unit, bool on) {
    const std::array<u8, 4> cmd{static_cast<u8>(GwCommand::motor), 4, unit, static_cast<u8>(on ? 1 : 0)};
    return command(cmd);
}

/// Sends GetPin and reads the level.
Result<bool> Greaseweazle::get_pin(u8 pin) {
    const std::array<u8, 3> cmd{static_cast<u8>(GwCommand::get_pin), 3, pin};
    if (auto r = command(cmd); !r.ok()) {
        return r.error();
    }
    std::array<u8, 1> level{};
    if (auto r = read_exact(*port_, level, kTimeout); !r.ok()) {
        return r.error();
    }
    return level[0] != 0;
}

/// Sends Seek with a one-byte or two-byte cylinder, checks track 0, then sends Head.
Result<void> Greaseweazle::seek(s32 cylinder, u8 head) {
    std::vector<u8> cmd{static_cast<u8>(GwCommand::seek)};
    if (cylinder >= -0x80 && cylinder <= 0x7F) {
        cmd.push_back(3);
        cmd.push_back(static_cast<u8>(static_cast<s8>(cylinder)));
    } else if (cylinder >= -0x8000 && cylinder <= 0x7FFF) {
        cmd.push_back(4);
        const auto c = static_cast<u16>(static_cast<s16>(cylinder));
        cmd.push_back(static_cast<u8>(c));
        cmd.push_back(static_cast<u8>(c >> 8U));
    } else {
        return fail(ErrorCode::invalid_argument, "The cylinder is out of range");
    }
    if (auto r = command(cmd); !r.ok()) {
        return r;
    }
    auto pin = get_pin(kTrack0Pin);
    if (!pin.ok()) {
        return pin.error();
    }
    // The track 0 signal is active low.
    const bool track0 = !pin.value();
    if (cylinder >= 0 && (cylinder == 0) != track0) {
        return fail(ErrorCode::io, std::string("The track 0 signal is ") + (track0 ? "on" : "off") +
                                       " after the seek to cylinder " + std::to_string(cylinder));
    }
    const std::array<u8, 3> h{static_cast<u8>(GwCommand::head), 3, head};
    return command(h);
}

/// Sends Reset.
Result<void> Greaseweazle::reset() {
    const std::array<u8, 2> cmd{static_cast<u8>(GwCommand::reset), 2};
    return command(cmd);
}

/// Sends ReadFlux, reads the stream up to its 0, checks GetFluxStatus and decodes the stream.
Result<FluxTrack> Greaseweazle::read_flux(u32 revolutions, u32 ticks) {
    for (int attempt = 0;; ++attempt) {
        std::vector<u8> cmd{static_cast<u8>(GwCommand::read_flux), 8};
        put32(cmd, ticks);
        const u32 revs = revolutions == 0 ? 0 : revolutions + 1;
        cmd.push_back(static_cast<u8>(revs));
        cmd.push_back(static_cast<u8>(revs >> 8U));
        if (auto r = command(cmd); !r.ok()) {
            return r.error();
        }
        std::vector<u8> stream;
        std::vector<u8> chunk(1 << 16);
        while (stream.empty() || stream.back() != 0) {
            auto n = port_->read(chunk, kTimeout);
            if (!n.ok()) {
                return n.error();
            }
            if (n.value() == 0) {
                return fail(ErrorCode::io, "The Greaseweazle board stopped in the middle of a flux read");
            }
            stream.insert(stream.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(n.value()));
        }
        const std::array<u8, 2> status{static_cast<u8>(GwCommand::get_flux_status), 2};
        if (auto r = command(status); !r.ok()) {
            if (last_ack_ == GwAck::flux_overflow && attempt + 1 < kFluxTries) {
                continue;
            }
            return r.error();
        }
        return decode_gw_flux(stream, info_.sample_freq);
    }
}

/// Sends WriteFlux, the stream, waits for the sync byte and checks GetFluxStatus.
Result<void> Greaseweazle::write_flux(std::span<const u32> flux, bool cue_at_index, bool terminate_at_index) {
    const auto stream = encode_gw_flux(flux, info_.sample_freq);
    for (int attempt = 0;; ++attempt) {
        const std::array<u8, 4> cmd{static_cast<u8>(GwCommand::write_flux), 4, static_cast<u8>(cue_at_index ? 1 : 0),
                                    static_cast<u8>(terminate_at_index ? 1 : 0)};
        if (auto r = command(cmd); !r.ok()) {
            return r;
        }
        if (auto r = port_->write(stream); !r.ok()) {
            return r;
        }
        std::array<u8, 1> sync{};
        if (auto r = read_exact(*port_, sync, kTimeout); !r.ok()) {
            return r;
        }
        const std::array<u8, 2> status{static_cast<u8>(GwCommand::get_flux_status), 2};
        if (auto r = command(status); !r.ok()) {
            if (last_ack_ == GwAck::flux_underflow && attempt + 1 < kFluxTries) {
                continue;
            }
            return r;
        }
        return {};
    }
}

/// Sends EraseFlux, waits for the sync byte and checks GetFluxStatus.
Result<void> Greaseweazle::erase(u32 ticks) {
    std::vector<u8> cmd{static_cast<u8>(GwCommand::erase_flux), 6};
    put32(cmd, ticks);
    if (auto r = command(cmd); !r.ok()) {
        return r;
    }
    std::array<u8, 1> sync{};
    if (auto r = read_exact(*port_, sync, kTimeout); !r.ok()) {
        return r;
    }
    const std::array<u8, 2> status{static_cast<u8>(GwCommand::get_flux_status), 2};
    return command(status);
}

/// Keeps the ports with the Greaseweazle USB ID, and on macOS (no IDs) the USB modem ports.
std::vector<SerialPortInfo> list_greaseweazle_ports() {
    std::vector<SerialPortInfo> out;
    for (auto& p : list_serial_ports()) {
        const bool ids = p.vendor_id == kGreaseweazleVendor && p.product_id == kGreaseweazleProduct;
        const bool unknown = p.vendor_id == 0 && p.product_id == 0;
        if (ids || unknown) {
            out.push_back(std::move(p));
        }
    }
    return out;
}

/// Opens the named port, or the first board.
Result<Greaseweazle> open_greaseweazle(const std::string& port) {
    std::string path = port;
    if (path.empty()) {
        const auto ports = list_greaseweazle_ports();
        if (ports.empty()) {
            return fail(ErrorCode::not_found, "No Greaseweazle board is connected");
        }
        path = ports.front().path;
    }
    auto opened = open_serial_port(path);
    if (!opened.ok()) {
        return opened.error();
    }
    return Greaseweazle::open(std::move(opened).value());
}

/// Picks the density from the sectors of a track and the largest gap 3 that fits.
Result<FloppyTrackGeometry> track_geometry(const FloppyFormat& format) {
    FloppyTrackGeometry g;
    g.cylinders = format.cylinders;
    g.heads = format.heads;
    g.sectors = format.sectors_per_track;
    if (g.sectors <= 11) {
        g.cell_us = 2.0;
    } else if (g.sectors == 15) {
        g.cell_us = 1.0;
        g.rpm = 360;
    } else if (g.sectors <= 21) {
        g.cell_us = 1.0;
    } else {
        g.cell_us = 0.5;
    }
    const double revolution_us = 60e6 / g.rpm;
    g.track_cells = static_cast<usize>(revolution_us / g.cell_us);
    const auto track_bytes = static_cast<u32>(g.track_cells / 16);
    const u32 per_sector = kSectorOverhead + g.sector_bytes;
    if (kTrackHead + g.sectors * (per_sector + 1) > track_bytes) {
        return fail(ErrorCode::unsupported,
                    "The " + std::string(format.name) + " format does not fit an MFM track with an index mark");
    }
    // Keep a few bytes of gap 4b for the speed of the drive.
    const u32 room = (track_bytes - kTrackHead - 16) / g.sectors - per_sector;
    g.gap3 = std::clamp<u32>(room, 1, 84);
    return g;
}

/// 80 cylinders and 2 heads, 11 sectors at 2 µs cells or 22 sectors at 1 µs cells, from sector 0.
FloppyTrackGeometry amiga_track_geometry(bool high_density) {
    FloppyTrackGeometry g;
    g.cylinders = 80;
    g.heads = 2;
    g.sectors = high_density ? 22 : 11;
    g.sector_bytes = 512;
    g.first_sector = 0;
    g.cell_us = high_density ? 1.0 : 2.0;
    g.track_cells = high_density ? 200000 : 100000;
    g.encoding = TrackEncoding::amiga_mfm;
    return g;
}

/// Uses the codec of the encoding of the geometry.
Result<CellTrack> encode_track_side(const FloppyTrackGeometry& geometry, u32 cylinder, u32 head,
                                    const std::vector<std::vector<u8>>& sectors) {
    return codec_of(geometry.encoding).encode(geometry, cylinder, head, sectors);
}

/// Seeks to each track side and reads it until all sectors are good or the tries are used.
Result<FloppyReport> read_floppy(Greaseweazle& gw, const FloppyTrackGeometry& geometry,
                                 const FloppyReadOptions& options, const FloppyProgress& progress,
                                 const std::atomic<bool>* cancel) {
    auto session = DriveSession::start(gw, options.drive);
    if (!session.ok()) {
        return session.error();
    }
    const TrackCodec& codec = codec_of(geometry.encoding);
    FloppyReport report;
    const usize track_bytes = usize{geometry.sectors} * geometry.sector_bytes;
    report.image.assign(track_bytes * geometry.cylinders * geometry.heads, 0);
    report.flux.amiga = codec.amiga();
    report.flux.cell_us = static_cast<f32>(geometry.cell_us);
    report.flux.first_sector = geometry.first_sector;
    report.flux.sectors_per_side = geometry.sectors;
    report.flux.sides.reserve(usize{geometry.cylinders} * geometry.heads);
    const u32 step = options.drive.double_step ? 2 : 1;
    for (u32 c = 0; c < geometry.cylinders; ++c) {
        for (u32 h = 0; h < geometry.heads; ++h) {
            if (cancel != nullptr && cancel->load()) {
                return cancelled();
            }
            if (progress) {
                progress(c, h);
            }
            if (auto r = gw.seek(static_cast<s32>(c * step), static_cast<u8>(h)); !r.ok()) {
                return r.error();
            }
            std::map<u32, std::vector<u8>> good;
            std::map<u32, std::string> bad;
            FluxSideMap side;
            for (u32 attempt = 0; attempt <= options.retries && good.size() < geometry.sectors; ++attempt) {
                if (attempt == 1) {
                    ++report.retried_tracks;
                }
                auto flux = gw.read_flux(std::max<u32>(options.revolutions, 1));
                if (!flux.ok()) {
                    return flux.error();
                }
                const auto cells = flux_to_cells(flux.value(), geometry.cell_us, std::max<u32>(options.revolutions, 1));
                codec.collect(cells, geometry, c, h, good, bad);
                // The map of the last read: its angles, its histogram and its speed.
                side = codec.map(flux.value(), cells,
                                 {c, h, geometry.cell_us, geometry.first_sector,
                                  geometry.first_sector + std::max<u32>(geometry.sectors, 1) - 1});
            }
            // A sector that an earlier try read well is good on the map too.
            for (auto& spot : side.sectors) {
                if (good.count(spot.sector) != 0) {
                    spot.state = FluxSectorState::good;
                    spot.good_reads = std::max<u16>(spot.good_reads, 1);
                }
            }
            report.flux.sides.push_back(std::move(side));
            u8* out = report.image.data() + (usize{c} * geometry.heads + h) * track_bytes;
            for (u32 s = 0; s < geometry.sectors; ++s) {
                const u32 number = geometry.first_sector + s;
                const auto found = good.find(number);
                if (found != good.end()) {
                    std::copy(found->second.begin(), found->second.end(), out + usize{s} * geometry.sector_bytes);
                    continue;
                }
                const auto why = bad.find(number);
                FloppySectorError e{c, h, number, why == bad.end() ? "not found" : why->second};
                if (options.stop_on_error) {
                    return fail(ErrorCode::io, "Cylinder " + std::to_string(c) + ", head " + std::to_string(h) +
                                                   ", sector " + std::to_string(number) + ": " + e.problem);
                }
                report.bad.push_back(std::move(e));
            }
        }
    }
    return report;
}

/// Encodes each track side, writes it from index to index, and reads it back when asked.
Result<FloppyReport> write_floppy(Greaseweazle& gw, const FloppyTrackGeometry& geometry, std::span<const u8> image,
                                  const FloppyWriteOptions& options, const FloppyProgress& progress,
                                  const std::atomic<bool>* cancel) {
    const usize track_bytes = usize{geometry.sectors} * geometry.sector_bytes;
    if (image.size() != track_bytes * geometry.cylinders * geometry.heads) {
        return fail(ErrorCode::invalid_argument, "The image does not have the size of the floppy format");
    }
    auto session = DriveSession::start(gw, options.drive);
    if (!session.ok()) {
        return session.error();
    }
    const TrackCodec& codec = codec_of(geometry.encoding);
    FloppyReport report;
    const u32 step = options.drive.double_step ? 2 : 1;
    for (u32 c = 0; c < geometry.cylinders; ++c) {
        for (u32 h = 0; h < geometry.heads; ++h) {
            if (cancel != nullptr && cancel->load()) {
                return cancelled();
            }
            if (progress) {
                progress(c, h);
            }
            if (auto r = gw.seek(static_cast<s32>(c * step), static_cast<u8>(h)); !r.ok()) {
                return r.error();
            }
            const auto track = image.subspan((usize{c} * geometry.heads + h) * track_bytes, track_bytes);
            std::vector<std::vector<u8>> sectors;
            for (u32 s = 0; s < geometry.sectors; ++s) {
                const auto data = track.subspan(usize{s} * geometry.sector_bytes, geometry.sector_bytes);
                sectors.emplace_back(data.begin(), data.end());
            }
            auto cells = codec.encode(geometry, c, h, sectors);
            if (!cells.ok()) {
                return cells.error();
            }
            const auto flux = cells_to_flux(cells.value(), geometry.cell_us, gw.info().sample_freq);
            std::vector<u32> wrong;
            for (u32 attempt = 0; attempt <= options.retries; ++attempt) {
                if (attempt == 1) {
                    ++report.retried_tracks;
                }
                if (auto r = gw.write_flux(flux); !r.ok()) {
                    return r.error();
                }
                if (!options.verify) {
                    break;
                }
                auto back = gw.read_flux(1);
                if (!back.ok()) {
                    return back.error();
                }
                std::map<u32, std::vector<u8>> good;
                std::map<u32, std::string> bad;
                codec.collect(flux_to_cells(back.value(), geometry.cell_us, 1), geometry, c, h, good, bad);
                wrong.clear();
                for (u32 s = 0; s < geometry.sectors; ++s) {
                    const auto found = good.find(geometry.first_sector + s);
                    if (found == good.end() || found->second != sectors[s]) {
                        wrong.push_back(geometry.first_sector + s);
                    }
                }
                if (wrong.empty()) {
                    break;
                }
            }
            for (const u32 number : wrong) {
                report.bad.push_back({c, h, number, "verify failed"});
            }
        }
    }
    return report;
}

}  // namespace dc::fs
