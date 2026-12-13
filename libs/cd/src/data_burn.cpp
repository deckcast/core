// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/cd/data_burn.hpp>

#include "burn_internal.hpp"

#include <algorithm>
#include <chrono>
#include <vector>

namespace dc::cd {

namespace {

/// The format type of FORMAT UNIT for the background format of a DVD+RW.
constexpr u8 dvd_plus_rw_format = 0x26;

/// Rounds a number of sectors up to a multiple of a block.
s64 round_up(s64 sectors, s64 block) noexcept {
    return (sectors + block - 1) / block * block;
}

/// Sends CLOSE TRACK/SESSION with IMMED and waits until the drive is ready. A busy drive is not an error.
Result<void> close_and_wait(Drive& drive, CloseFunction function, u16 track, const BurnOptions& options) {
    auto closed =
        drive.run(close_track_session_cdb(function, track, true), {}, DataDirection::none, std::chrono::seconds(120));
    if (!closed.ok() && !detail::busy(drive.last_sense())) {
        return closed.error();
    }
    return detail::wait_until_ready(drive, options);
}

/// Picks the write type of a model and checks the options against the media.
Result<DataWriteMode> pick_mode(WriteModel model, const DataBurnOptions& options) {
    switch (model) {
        case WriteModel::cd_track_at_once:
            if (options.mode == DataWriteMode::at_once || options.mode == DataWriteMode::incremental) {
                return fail(ErrorCode::invalid_argument, "A data CD is written track at once");
            }
            return DataWriteMode::track_at_once;
        case WriteModel::sequential_dvd:
            if (options.mode == DataWriteMode::track_at_once) {
                return fail(ErrorCode::invalid_argument, "A DVD-R is written at once or incrementally");
            }
            if (options.mode == DataWriteMode::at_once && options.keep_appendable) {
                return fail(ErrorCode::invalid_argument, "A disc written at once cannot stay appendable");
            }
            if (options.mode == DataWriteMode::automatic) {
                return options.keep_appendable ? DataWriteMode::incremental : DataWriteMode::at_once;
            }
            return options.mode;
        case WriteModel::sequential_plus:
        case WriteModel::overwrite:
            if (options.burn.test_write) {
                return fail(ErrorCode::invalid_argument, "This media has no test write");
            }
            if (options.mode != DataWriteMode::automatic) {
                return fail(ErrorCode::invalid_argument, "This media has only one write type");
            }
            if (model == WriteModel::overwrite && options.keep_appendable) {
                return fail(ErrorCode::invalid_argument, "Rewritable DVD and BD media have no sessions");
            }
            return DataWriteMode::automatic;
        case WriteModel::read_only: break;
    }
    return fail(ErrorCode::unsupported, "The disc in the drive cannot be written");
}

/// Sets the Write Parameters mode page of a data track on a CD or a DVD-R.
Result<void> set_data_parameters(Drive& drive, DataWriteMode mode, bool cd, const DataBurnOptions& options) {
    DataWriteParameters parameters;
    parameters.write_type = mode == DataWriteMode::at_once       ? WriteType::session_at_once
                            : mode == DataWriteMode::incremental ? WriteType::incremental
                                                                 : WriteType::track_at_once;
    parameters.test_write = options.burn.test_write;
    parameters.underrun_protection = options.burn.underrun_protection;
    parameters.multisession = options.keep_appendable;
    parameters.track_mode = cd ? 4 : 5;
    parameters.fixed_packets = mode == DataWriteMode::incremental;
    return detail::change_write_page(drive,
                                     [&](std::span<u8> page) { return apply_data_write_parameters(page, parameters); });
}

/// Checks a layer break against the media and the data, and sends it to the drive.
Result<void> send_layer_break(Drive& drive, u16 current, const DiscInformation& info, s64 padded, s32 layer_break) {
    if (!takes_layer_break(current)) {
        return fail(ErrorCode::invalid_argument, "Only DVD-R DL and DVD+R DL media take a layer break");
    }
    if (info.status != DiscStatus::empty) {
        return fail(ErrorCode::invalid_argument, "The layer break can be set only on a blank disc");
    }
    if (layer_break < 0 || layer_break % data_sectors_per_write != 0) {
        return fail(ErrorCode::invalid_argument, "The layer break must be a multiple of 16 sectors");
    }
    auto boundary = drive.read_layer_boundary();
    if (!boundary.ok()) {
        return boundary.error();
    }
    if (static_cast<u32>(layer_break) > boundary.value().l0_capacity) {
        return fail(ErrorCode::invalid_argument, "The layer break is after the end of layer 0");
    }
    if (padded - layer_break > layer_break) {
        return fail(ErrorCode::invalid_argument, "The layer break puts more data on layer 1 than on layer 0");
    }
    return drive.set_layer_break(static_cast<u32>(layer_break));
}

/// Checks the disc information of a model: a sequential disc must be blank or appendable.
Result<DiscInformation> check_disc(Drive& drive, WriteModel model) {
    auto info = drive.read_disc_information();
    if (!info.ok()) {
        return info.error();
    }
    if (model != WriteModel::overwrite && info.value().status == DiscStatus::complete) {
        return fail(ErrorCode::conflict, "The disc is closed");
    }
    if (model != WriteModel::overwrite && info.value().status == DiscStatus::other) {
        return fail(ErrorCode::unsupported, "The disc in the drive cannot be written");
    }
    return info;
}

}  // namespace

/// Gives a layer break that puts half of the data on each layer.
s32 balanced_layer_break(s64 sectors, s32 l0_max) noexcept {
    const s64 padded = round_up(std::max<s64>(sectors, 0), data_sectors_per_write);
    if (padded <= l0_max) {
        return 0;
    }
    return static_cast<s32>(std::min<s64>(round_up((padded + 1) / 2, data_sectors_per_write), l0_max));
}

/// Gives the write model of a profile.
WriteModel write_model(u16 value) noexcept {
    switch (value) {
        case profile::cd_r:
        case profile::cd_rw: return WriteModel::cd_track_at_once;
        case profile::dvd_r:
        case profile::dvd_rw_sequential:
        case profile::dvd_r_dl: return WriteModel::sequential_dvd;
        case profile::dvd_plus_r:
        case profile::dvd_plus_r_dl:
        case profile::bd_r_sequential: return WriteModel::sequential_plus;
        case profile::dvd_ram:
        case profile::dvd_rw_overwrite:
        case profile::dvd_plus_rw:
        case profile::dvd_plus_rw_dl:
        case profile::bd_re: return WriteModel::overwrite;
        default: return WriteModel::read_only;
    }
}

/// Writes one data track: the checks of the media, the write parameters, the writes and the close.
Result<DataBurnReport> write_data_disc(Drive& drive, s64 sectors, const DataSource& source,
                                       const DataBurnOptions& options, const BurnProgress& progress) {
    if (sectors <= 0) {
        return fail(ErrorCode::invalid_argument, "The data has no sectors");
    }
    if (auto ready = drive.ready(); !ready.ok()) {
        return ready.error();
    }
    auto current = drive.current_profile();
    if (!current.ok()) {
        return current.error();
    }
    DataBurnReport report;
    report.profile = current.value();
    report.model = write_model(report.profile);
    auto mode = pick_mode(report.model, options);
    if (!mode.ok()) {
        return mode.error();
    }
    report.mode = mode.value();
    auto info = check_disc(drive, report.model);
    if (!info.ok()) {
        return info.error();
    }
    const bool cd = report.model == WriteModel::cd_track_at_once;

    // The padded size: 300 sectors or more on a CD, whole 32 KiB blocks on a DVD or BD.
    const s64 padded = cd ? std::max<s64>(sectors, min_cd_track_sectors) : round_up(sectors, data_sectors_per_write);
    if (padded > 0x7FFFFFFF) {
        return fail(ErrorCode::invalid_argument, "The data is larger than any disc");
    }
    report.sectors = static_cast<s32>(padded);

    // Some drives do not support SET CD SPEED for writing. They then write at their own speed.
    (void)drive.run(set_cd_speed_cdb(0xFFFF, options.burn.write_kbps), {}, DataDirection::none);

    // The track to write, and the first LBA.
    u32 track = invisible_track;
    if (report.model == WriteModel::overwrite) {
        if (report.profile == profile::bd_re && info.value().status == DiscStatus::empty) {
            return fail(ErrorCode::unsupported, "Format the BD-RE before the write");
        }
        if ((report.profile == profile::dvd_plus_rw || report.profile == profile::dvd_plus_rw_dl) &&
            info.value().background_format == 0) {
            // A new DVD+RW: start the background format. The write can start at once.
            auto list = format_unit_list(dvd_plus_rw_format, 0xFFFFFFFFU, true);
            auto formatted = drive.run(format_unit_cdb(), list, DataDirection::to_device, std::chrono::seconds(120));
            if (!formatted.ok()) {
                return formatted.error();
            }
            if (auto ready = detail::wait_until_ready(drive, options.burn); !ready.ok()) {
                return ready.error();
            }
            report.formatted = true;
        }
        track = 1;
    } else if (!cd) {
        // DVD and BD: the open track is the last track of the last session.
        track = static_cast<u32>(std::max(info.value().last_session_last_track, 1));
    }

    if (report.model == WriteModel::cd_track_at_once || report.model == WriteModel::sequential_dvd) {
        auto set = set_data_parameters(drive, report.mode, cd, options);
        if (!set.ok()) {
            return set.error();
        }
    }
    if (options.layer_break != 0) {
        auto sent = send_layer_break(drive, report.profile, info.value(), padded, options.layer_break);
        if (!sent.ok()) {
            return sent.error();
        }
        report.layer_break = options.layer_break;
    }
    if (report.mode == DataWriteMode::at_once) {
        auto reserved =
            drive.run(reserve_track_cdb(static_cast<u32>(padded)), {}, DataDirection::none, std::chrono::seconds(60));
        if (!reserved.ok()) {
            return reserved.error();
        }
    }
    auto where = detail::track_information(drive, track);
    if (!where.ok()) {
        return where.error();
    }
    if (report.model == WriteModel::overwrite) {
        report.start = 0;
        if (where.value().track_size > 0 && padded > where.value().track_size) {
            return fail(ErrorCode::invalid_argument, "The data is larger than the free space of the disc");
        }
    } else {
        if (!where.value().next_writable_valid) {
            return fail(ErrorCode::parse, "The drive gave no valid next writable address");
        }
        report.start = where.value().next_writable;
        if (report.mode != DataWriteMode::at_once && padded > where.value().free_blocks) {
            return fail(ErrorCode::invalid_argument, "The data is larger than the free space of the disc");
        }
    }

    // The data. The last WRITE has the rest of the data and the zeros of the padding.
    std::vector<u8> buffer(static_cast<usize>(data_sectors_per_write) * data_sector_bytes);
    for (s64 done = 0; done < padded;) {
        if (progress && !progress(static_cast<f64>(done) / static_cast<f64>(padded))) {
            (void)detail::sync_and_wait(drive, options.burn);
            return fail(ErrorCode::conflict, "The write was cancelled");
        }
        const s64 count = std::min<s64>(data_sectors_per_write, padded - done);
        auto part = std::span<u8>(buffer).first(static_cast<usize>(count) * data_sector_bytes);
        const s64 from_source = std::clamp<s64>(sectors - done, 0, count);
        std::fill(part.begin(), part.end(), u8{0});
        if (from_source > 0) {
            auto filled = source(part.first(static_cast<usize>(from_source) * data_sector_bytes));
            if (!filled.ok()) {
                (void)detail::sync_and_wait(drive, options.burn);
                return filled.error();
            }
        }
        auto written = detail::write_sectors(drive, report.start + static_cast<s32>(done), static_cast<u16>(count),
                                             part, options.burn);
        if (!written.ok()) {
            (void)detail::sync_and_wait(drive, options.burn);
            return written.error();
        }
        done += count;
    }

    // SYNCHRONIZE CACHE writes the rest of the buffer. Then the close of each model.
    if (auto synced = detail::sync_and_wait(drive, options.burn); !synced.ok()) {
        return synced.error();
    }
    const auto track_number = static_cast<u16>(track == invisible_track ? 0 : track);
    switch (report.model) {
        case WriteModel::cd_track_at_once: {
            // The Multi-session field of the page tells if the disc stays appendable.
            auto closed = close_and_wait(drive, CloseFunction::session, 0, options.burn);
            if (!closed.ok()) {
                return closed.error();
            }
            report.appendable = options.keep_appendable;
            break;
        }
        case WriteModel::sequential_dvd:
            if (report.mode == DataWriteMode::incremental) {
                if (auto closed = close_and_wait(drive, CloseFunction::track, track_number, options.burn);
                    !closed.ok()) {
                    return closed.error();
                }
                if (auto closed = close_and_wait(drive, CloseFunction::session, 0, options.burn); !closed.ok()) {
                    return closed.error();
                }
                report.appendable = options.keep_appendable;
            }
            break;
        case WriteModel::sequential_plus: {
            if (auto closed = close_and_wait(drive, CloseFunction::track, track_number, options.burn); !closed.ok()) {
                return closed.error();
            }
            const CloseFunction last = options.keep_appendable                      ? CloseFunction::session
                                       : report.profile == profile::bd_r_sequential ? CloseFunction::finalize
                                                                                    : CloseFunction::finalize_minimal;
            if (auto closed = close_and_wait(drive, last, 0, options.burn); !closed.ok()) {
                return closed.error();
            }
            report.appendable = options.keep_appendable;
            break;
        }
        case WriteModel::overwrite:
            if (report.formatted) {
                // Stop the background format after the data: the disc is readable now.
                (void)close_and_wait(drive, CloseFunction::session, 0, options.burn);
            }
            break;
        case WriteModel::read_only: break;
    }
    if (progress) {
        (void)progress(1.0);
    }
    return report;
}

}  // namespace dc::cd
