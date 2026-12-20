// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// DPM (data position measurement): the angle of the sectors of a disc, measured with timed reads. A disc turns at a
/// fixed speed when the drive reads at a constant angular velocity (CAV), so a read ends when its sector passes the
/// head. Two reads that end at t1 and t2 give the angle between their sectors: frac((t2 − t1) / T), where T is the
/// time of one turn. The whole turns between the sectors come from the density of the track (turns per sector) of
/// the sectors before them.
///
/// The result is a formats::DpmData (see deckcast/formats/dpm.hpp).

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/formats/dpm.hpp>

#include <atomic>
#include <functional>
#include <optional>
#include <span>
#include <vector>

namespace dc::cd {

class Drive;

// The data and the file of the angles come from dc_formats.
using formats::dpm_file_for;
using formats::DpmData;
using formats::kDpmStepsPerTurn;
using formats::read_dpm_file;
using formats::write_dpm_file;

/// Reads sectors of a disc with a time stamp.
class DpmProbe {
public:
    /// Releases the probe.
    virtual ~DpmProbe() = default;

    /// Reads one sector from the disc and gives the time when the read ended, in seconds of a steady clock. The
    /// read must come from the disc, not from the cache of the drive: measure_dpm() reads the sectors from the end
    /// of the disc to the start, so the read-ahead of the drive does not hold them.
    [[nodiscard]] virtual Result<f64> timed_read(s32 lba) = 0;
};

/// Reads one sector with READ CD (or READ (10) for a DVD or BD) and stamps the end of the read with the steady
/// clock. Before the measure, set the drive to CAV with Drive::set_speed().
class DriveDpmProbe final : public DpmProbe {
public:
    /// Makes a probe of a drive. Raw reads READ CD for a CD; otherwise READ (10). The drive must stay open while
    /// the probe is used.
    DriveDpmProbe(Drive& drive, bool raw) : drive_(drive), raw_(raw) {}

    /// Reads the sector and gives the time after the read.
    [[nodiscard]] Result<f64> timed_read(s32 lba) override;

private:
    Drive& drive_;
    bool raw_;
    std::vector<u8> buffer_;
};

/// The settings of a DPM measure.
struct DpmSettings {
    u32 resolution{0};    ///< The sectors from one entry to the next; 0 picks about samples entries.
    u32 samples{2000};    ///< The entries when resolution is 0.
    u32 passes{2};        ///< The reads of each sector, in separate passes from the end to the start.
    u32 period_reads{9};  ///< The reads of the start sector that find the time of one turn.
};

/// The result of a DPM measure.
struct DpmMeasurement {
    DpmData data;   ///< The angles.
    f64 period{0};  ///< The time of one turn, in seconds.
    f64 spread{0};  ///< The mean difference between the passes, in turns (0 with one pass).
};

/// Finds the time of one turn from the times between reads of the same sector: each time is a whole number of
/// turns. It gives the longest period that fits all times, or nothing when no period from 2 ms to the shortest time
/// fits.
[[nodiscard]] std::optional<f64> find_rotation_period(std::span<const f64> gaps);

/// Measures the angles of the sectors from first to end (the sector after the last). It reads the first sector
/// settings.period_reads times to find the time of one turn, then reads the entry sectors (and, near the first
/// sector, sectors at 1, 2, 4 ... sectors from it to learn the density) from the end to the start in each pass. The
/// progress gives 0 to 1. It fails with the errors of the probe, with invalid_argument for fewer than 2 entries,
/// with io when the times do not show a turn, and with conflict when cancel becomes true.
[[nodiscard]] Result<DpmMeasurement> measure_dpm(DpmProbe& probe, s32 first, s32 end, const DpmSettings& settings,
                                                 const std::function<void(f64)>& progress = {},
                                                 const std::atomic<bool>* cancel = nullptr);

}  // namespace dc::cd
