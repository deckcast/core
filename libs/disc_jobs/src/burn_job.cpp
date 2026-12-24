// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/disc_jobs/burn_job.hpp>

#include <string>

namespace dc::disc_jobs {

/// Opens the tray and asks for a disc between the copies.
Result<BurnCounts> BurnSteps::write_copies(const BurnSettings& settings, const JobControl& control) {
    const auto cancelled = [this] { return fail(ErrorCode::conflict, std::string(cancel_text())); };
    const bool verify = settings.verify && !settings.test_write;
    const f64 share = 1.0 / static_cast<f64>(settings.copies);
    BurnCounts counts;
    for (int copy = 1; copy <= settings.copies; ++copy) {
        if (copy > 1 || ask_first()) {
            (void)drive_.eject(true);
            if (!next_disc_ || !next_disc_(copy)) {
                counts.stopped = true;
                return counts;
            }
        }
        if (control.cancelled()) {
            return cancelled();
        }
        const f64 start = share * static_cast<f64>(copy - 1);
        const f64 written_at = start + (verify ? 0.5 * share : share);
        const auto writing = control.part(start, written_at);
        auto written = write_copy(writing, [&writing](f64 p) {
            writing.report(p);
            return !writing.cancelled();
        });
        if (!written.ok()) {
            return written.error().code == ErrorCode::conflict && control.cancelled() ? cancelled() : written.error();
        }
        ++counts.copies;
        if (verify) {
            if (auto checked = verify_copy(control.part(written_at, start + share)); !checked.ok()) {
                return checked.error();
            }
        }
    }
    if (settings.eject_when_done) {
        (void)drive_.eject(true);
    }
    return counts;
}

/// Checks the number of copies.
Result<void> check_burn_settings(const BurnSettings& settings) {
    if (settings.copies < 1 || settings.copies > 99) {
        return fail(ErrorCode::invalid_argument, "The number of copies must be from 1 to 99");
    }
    return {};
}

/// Compares the offset with the limit in the two directions.
Result<void> check_write_offset(int samples) {
    if (samples < -cd::max_write_offset || samples > cd::max_write_offset) {
        return fail(ErrorCode::invalid_argument, "The write offset must be from -5880 to 5880 samples");
    }
    return {};
}

/// Copies the values.
cd::BurnOptions burn_options(const BurnSettings& settings, int write_offset) {
    cd::BurnOptions options;
    options.write_kbps = settings.write_kbps;
    options.test_write = settings.test_write;
    options.write_offset = write_offset;
    return options;
}

}  // namespace dc::disc_jobs
