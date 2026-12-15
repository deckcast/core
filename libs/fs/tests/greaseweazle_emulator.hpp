// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// An emulated Greaseweazle board with a floppy drive, for tests: a SerialPort that answers the commands of the board
/// and keeps the flux of each track side of the disk in the drive. A read gives the end of a revolution, an index
/// pulse, then full revolutions with an index pulse after each one. A write replaces the flux of the track.

#include <deckcast/base/types.hpp>
#include <deckcast/fs/flux.hpp>
#include <deckcast/fs/greaseweazle.hpp>
#include <deckcast/fs/serial_port.hpp>

#include <algorithm>
#include <deque>
#include <map>
#include <span>
#include <utility>
#include <vector>

namespace dc::fs::test {

/// The state of the emulated board and drive. The tests keep it and give the port to Greaseweazle::open().
struct GwEmulatorState {
    u32 sample_freq{72000000};                               ///< The ticks of one second.
    std::map<std::pair<int, int>, std::vector<u32>> tracks;  ///< The flux of one revolution of each track side.
    bool write_protected{false};                             ///< The disk is write protected.
    int overflows{0};                                        ///< The next reads that end with a flux overflow.
    int max_cylinder{0};                                     ///< The highest cylinder of a seek.
    std::vector<u32> bauds;                                  ///< The baud rates that the host set.
    bool motor{false};                                       ///< The motor is on.
    bool selected{false};                                    ///< A drive is selected.
    int writes{0};                                           ///< The track writes.
};

/// Puts one interval into a read stream, in the shortest form.
inline void gw_put_interval(std::vector<u8>& out, u32 val) {
    /// Writes a 28-bit count.
    const auto put28 = [&out](u32 x) {
        out.push_back(static_cast<u8>(1U | ((x << 1U) & 0xFFU)));
        out.push_back(static_cast<u8>(1U | ((x >> 6U) & 0xFFU)));
        out.push_back(static_cast<u8>(1U | ((x >> 13U) & 0xFFU)));
        out.push_back(static_cast<u8>(1U | ((x >> 20U) & 0xFFU)));
    };
    if (val == 0) {
        return;
    }
    if (val < 250) {
        out.push_back(static_cast<u8>(val));
    } else if ((val - 250) / 255 < 5) {
        out.push_back(static_cast<u8>(250 + (val - 250) / 255));
        out.push_back(static_cast<u8>(1 + (val - 250) % 255));
    } else {
        out.push_back(255);
        out.push_back(2);
        put28(val - 249);
        out.push_back(249);
    }
}

/// An emulated board on a serial port.
class GwEmulatorPort final : public SerialPort {
public:
    /// Uses the state that the test keeps.
    explicit GwEmulatorPort(GwEmulatorState& state) : s_(state) {}

    /// Takes command bytes (or the bytes of a write stream) and answers them.
    Result<void> write(std::span<const u8> bytes) override {
        in_.insert(in_.end(), bytes.begin(), bytes.end());
        process();
        return {};
    }

    /// Gives the queued answer bytes.
    Result<usize> read(std::span<u8> out, u32) override {
        const usize n = std::min(out.size(), out_.size());
        for (usize i = 0; i < n; ++i) {
            out[i] = out_.front();
            out_.pop_front();
        }
        return n;
    }

    /// Records the baud rate; 10000 clears the command state.
    Result<void> set_baud(u32 baud) override {
        s_.bauds.push_back(baud);
        if (baud == 10000) {
            in_.clear();
            streaming_ = false;
        }
        return {};
    }

    /// Drops the queued answers.
    Result<void> flush_input() override {
        out_.clear();
        return {};
    }

    /// Does nothing: the emulator sends at once.
    Result<void> flush_output() override { return {}; }

    /// Does nothing.
    Result<void> reopen() override { return {}; }

private:
    /// Answers a command with its code and an acknowledgement.
    void ack(u8 cmd, GwAck code = GwAck::okay) {
        out_.push_back(cmd);
        out_.push_back(static_cast<u8>(code));
    }

    /// Handles the complete commands in the input.
    void process() {
        while (true) {
            if (streaming_) {
                const auto end = std::find(in_.begin(), in_.end(), u8{0});
                if (end == in_.end()) {
                    return;
                }
                std::vector<u8> stream(in_.begin(), end + 1);
                in_.erase(in_.begin(), end + 1);
                streaming_ = false;
                store_write(stream);
                out_.push_back(0);
                continue;
            }
            if (in_.size() < 2 || in_.size() < in_[1]) {
                return;
            }
            const std::vector<u8> cmd(in_.begin(), in_.begin() + in_[1]);
            in_.erase(in_.begin(), in_.begin() + in_[1]);
            handle(cmd);
        }
    }

    /// Answers one command.
    void handle(const std::vector<u8>& cmd) {
        const auto code = static_cast<GwCommand>(cmd[0]);
        switch (code) {
            case GwCommand::get_info: {
                ack(cmd[0]);
                std::vector<u8> info(32, 0);
                info[0] = 1;
                info[1] = 5;
                info[2] = 1;
                info[3] = 22;
                for (int i = 0; i < 4; ++i) {
                    info[4 + static_cast<usize>(i)] = static_cast<u8>(s_.sample_freq >> (8 * i));
                }
                info[8] = 7;
                info[10] = 1;
                out_.insert(out_.end(), info.begin(), info.end());
                break;
            }
            case GwCommand::seek: {
                cylinder_ = cmd[1] == 3 ? static_cast<s8>(cmd[2]) : static_cast<s16>(cmd[2] | (cmd[3] << 8));
                s_.max_cylinder = std::max(s_.max_cylinder, cylinder_);
                ack(cmd[0]);
                break;
            }
            case GwCommand::head:
                head_ = cmd[2];
                ack(cmd[0]);
                break;
            case GwCommand::get_pin:
                ack(cmd[0]);
                out_.push_back(cylinder_ == 0 ? 0 : 1);
                break;
            case GwCommand::motor:
                s_.motor = cmd[3] != 0;
                ack(cmd[0]);
                break;
            case GwCommand::select:
                s_.selected = true;
                ack(cmd[0]);
                break;
            case GwCommand::deselect:
                s_.selected = false;
                ack(cmd[0]);
                break;
            case GwCommand::set_bus_type:
            case GwCommand::reset: ack(cmd[0]); break;
            case GwCommand::read_flux: send_read(cmd[6] | (cmd[7] << 8)); break;
            case GwCommand::get_flux_status:
                if (overflow_) {
                    overflow_ = false;
                    ack(cmd[0], GwAck::flux_overflow);
                } else {
                    ack(cmd[0]);
                }
                break;
            case GwCommand::write_flux:
                if (s_.write_protected) {
                    ack(cmd[0], GwAck::write_protected);
                } else {
                    ack(cmd[0]);
                    streaming_ = true;
                }
                break;
            case GwCommand::erase_flux:
                s_.tracks.erase({cylinder_, head_});
                ack(cmd[0]);
                out_.push_back(0);
                break;
            default: ack(cmd[0], GwAck::bad_command); break;
        }
    }

    /// Sends the stream of a read: the last third of a revolution, an index pulse, then revisions - 1 revolutions
    /// with an index pulse after each one.
    void send_read(int index_pulses) {
        ack(static_cast<u8>(GwCommand::read_flux));
        if (s_.overflows > 0) {
            --s_.overflows;
            overflow_ = true;
        }
        std::vector<u8> stream;
        const auto found = s_.tracks.find({cylinder_, head_});
        // An empty track has no flux: only index pulses 200 ms apart.
        const std::vector<u32> empty{s_.sample_freq / 5};
        const auto& flux = found == s_.tracks.end() || found->second.empty() ? empty : found->second;
        /// Writes an index pulse just after the last interval.
        const auto index = [&stream] { stream.insert(stream.end(), {255, 1, 1, 1, 1, 1}); };
        for (usize i = flux.size() - flux.size() / 3; i < flux.size(); ++i) {
            gw_put_interval(stream, flux[i]);
        }
        index();
        for (int r = 1; r < std::max(index_pulses, 2); ++r) {
            for (const u32 f : flux) {
                gw_put_interval(stream, f);
            }
            index();
        }
        stream.push_back(0);
        out_.insert(out_.end(), stream.begin(), stream.end());
    }

    /// Decodes a write stream (with its no-flux areas) and keeps it as the flux of the track, without the dummy
    /// interval at the end.
    void store_write(const std::vector<u8>& stream) {
        std::vector<u32> flux;
        u32 ticks = 0;
        usize i = 0;
        /// Reads a 28-bit count.
        const auto get28 = [&stream, &i] {
            u32 v = (u32{stream[i]} & 0xFEU) >> 1U;
            v += (u32{stream[i + 1]} & 0xFEU) << 6U;
            v += (u32{stream[i + 2]} & 0xFEU) << 13U;
            v += (u32{stream[i + 3]} & 0xFEU) << 20U;
            i += 4;
            return v;
        };
        while (i + 1 < stream.size()) {
            const u8 b = stream[i++];
            if (b == 255) {
                const u8 op = stream[i++];
                const u32 v = get28();
                if (op == 2) {
                    ticks += v;
                }
                continue;
            }
            u32 v = b;
            if (b >= 250) {
                v = 250 + (u32{b} - 250) * 255 + stream[i++] - 1;
            }
            flux.push_back(ticks + v);
            ticks = 0;
        }
        if (!flux.empty()) {
            flux.pop_back();
        }
        s_.tracks[{cylinder_, head_}] = std::move(flux);
        ++s_.writes;
    }

    GwEmulatorState& s_;
    std::vector<u8> in_;
    std::deque<u8> out_;
    bool streaming_{false};
    bool overflow_{false};
    int cylinder_{0};
    int head_{0};
};

/// Puts an image (the sectors in order) on the emulated disk as MFM flux of the geometry. A step of 2 puts the tracks
/// of a 40-track disk on every second cylinder of an 80-track drive.
inline void load_gw_disk(GwEmulatorState& state, const FloppyTrackGeometry& g, std::span<const u8> image,
                         u32 step = 1) {
    const usize track_bytes = usize{g.sectors} * g.sector_bytes;
    for (u32 c = 0; c < g.cylinders; ++c) {
        for (u32 h = 0; h < g.heads; ++h) {
            std::vector<std::vector<u8>> sectors;
            for (u32 s = 0; s < g.sectors; ++s) {
                const auto at = (usize{c} * g.heads + h) * track_bytes + usize{s} * g.sector_bytes;
                sectors.emplace_back(image.begin() + static_cast<std::ptrdiff_t>(at),
                                     image.begin() + static_cast<std::ptrdiff_t>(at + g.sector_bytes));
            }
            MfmTrackLayout layout;
            layout.cylinder = c;
            layout.head = h;
            layout.first_sector = g.first_sector;
            layout.sector_bytes = g.sector_bytes;
            layout.gap3 = g.gap3;
            layout.cells = g.track_cells;
            auto cells = encode_mfm_track(layout, sectors);
            state.tracks[{static_cast<int>(c * step), static_cast<int>(h)}] =
                cells_to_flux(cells.value(), g.cell_us, state.sample_freq);
        }
    }
}

}  // namespace dc::fs::test
