// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The base of the jobs that write discs. BurnJob does the parts that each write has: the check of the settings, the
/// copies, the change of the disc, the progress and the verification. A subclass writes one disc and verifies it.

#include <deckcast/base/job.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/cd/burn.hpp>
#include <deckcast/cd/drive.hpp>

#include <functional>
#include <string_view>
#include <utility>

namespace dc::disc_jobs {

/// The settings that all writes have.
struct BurnSettings {
    u16 write_kbps{0xFFFF};       ///< The write speed in kB/s (176 kB/s is 1x of a CD). 0xFFFF is the maximum.
    int copies{1};                ///< The number of discs to write, 1 to 99.
    bool test_write{false};       ///< Simulate the write: the drive does all steps with the laser at read power.
    bool eject_when_done{false};  ///< Open the tray after the last disc.
    bool verify{false};           ///< Read each disc again after the write and compare it (not after a test write).
};

/// The results that all writes have.
struct BurnCounts {
    int copies{0};        ///< The discs that were written (or simulated).
    bool stopped{false};  ///< True when NextDisc stopped the copies before the last one.
};

/// Asks for the next blank disc before copy number copy. The job opens the tray before it calls this. Return false to
/// stop the copies. An empty function stops the copies too.
using NextDisc = std::function<bool(int copy)>;

/// The copies of a write, without the type of the report. Use it through BurnJob.
class BurnSteps {
protected:
    /// Makes the steps.
    /// @param drive      The drive that writes. It must live longer than the job.
    /// @param next_disc  Asks for each next disc. Can be empty for one copy.
    BurnSteps(cd::Drive& drive, NextDisc next_disc) : drive_(drive), next_disc_(std::move(next_disc)) {}
    /// Destroys the steps.
    virtual ~BurnSteps() = default;

    BurnSteps(const BurnSteps&) = delete;
    BurnSteps& operator=(const BurnSteps&) = delete;
    BurnSteps(BurnSteps&&) = delete;
    BurnSteps& operator=(BurnSteps&&) = delete;

    /// Writes one disc.
    /// @param control   The cancel flag. The progress goes to on_write.
    /// @param on_write  Takes the progress of the write (0 to 1). It gives false when the job is cancelled.
    [[nodiscard]] virtual Result<void> write_copy(const JobControl& control, const cd::BurnProgress& on_write) = 0;

    /// Verifies the disc that write_copy() wrote, and puts the result in the report. A disc that is not the same is
    /// not a failure.
    /// @param control  The progress of the check and the cancel flag.
    [[nodiscard]] virtual Result<void> verify_copy(const JobControl& control) = 0;

    /// Tells if the job must ask for the first disc too. The default is no.
    [[nodiscard]] virtual bool ask_first() const noexcept { return false; }

    /// Gives the error text of a cancelled write.
    [[nodiscard]] virtual std::string_view cancel_text() const noexcept { return "The burn was cancelled"; }

    /// Writes the copies. Each copy gets an equal part of the progress, and a verification takes half of the part of
    /// its copy. A write error stops the copies.
    /// @param settings  The number of copies, the verification and the tray.
    /// @param control   The progress and the cancel flag.
    [[nodiscard]] Result<BurnCounts> write_copies(const BurnSettings& settings, const JobControl& control);

    /// Gives the drive that writes.
    [[nodiscard]] cd::Drive& drive() const noexcept { return drive_; }

private:
    cd::Drive& drive_;
    NextDisc next_disc_;
};

/// Fails with invalid_argument when the number of copies is not from 1 to 99.
[[nodiscard]] Result<void> check_burn_settings(const BurnSettings& settings);

/// Fails with invalid_argument when a write offset is more than dc::cd::max_write_offset samples in a direction.
[[nodiscard]] Result<void> check_write_offset(int samples);

/// Gives the options of the core writer for the settings.
/// @param settings      The speed and the test write.
/// @param write_offset  The write offset of the drive, in samples.
[[nodiscard]] cd::BurnOptions burn_options(const BurnSettings& settings, int write_offset = 0);

/// The base class of a job that writes the same data to one or more discs.
/// @tparam Settings  The settings, from BurnSettings.
/// @tparam Report    The report, from BurnCounts.
template <class Settings, class Report>
class BurnJob : public Job<Report>, protected BurnSteps {
protected:
    /// Makes the job.
    /// @param drive      The drive that writes. It must live longer than the job.
    /// @param settings   The settings of the write.
    /// @param next_disc  Asks for each next disc. Can be empty for one copy.
    BurnJob(cd::Drive& drive, Settings settings, NextDisc next_disc)
        : BurnSteps(drive, std::move(next_disc)), settings_(std::move(settings)) {}

    /// Opens the data and checks it before the first write. Put the facts of the data in report().
    /// @param control  The progress of this step and the cancel flag.
    [[nodiscard]] virtual Result<void> prepare(const JobControl& control) = 0;

    /// Gives the part of the progress that prepare() gets. The default is 0.
    [[nodiscard]] virtual f64 prepare_share() const noexcept { return 0.0; }

    /// Checks the settings, prepares the data and writes the copies.
    /// @param control  The progress and the cancel flag.
    [[nodiscard]] Result<Report> execute(const JobControl& control) final {
        if (auto good = check_burn_settings(settings_); !good.ok()) {
            return good.error();
        }
        report_ = {};
        if (auto ready = prepare(control.part(0.0, prepare_share())); !ready.ok()) {
            return ready.error();
        }
        auto counts = write_copies(settings_, control.part(prepare_share(), 1.0));
        if (!counts.ok()) {
            return counts.error();
        }
        static_cast<BurnCounts&>(report_) = counts.value();
        return std::move(report_);
    }

    /// Gives the settings.
    [[nodiscard]] const Settings& settings() const noexcept { return settings_; }

    /// Gives the report that the job fills.
    [[nodiscard]] Report& report() noexcept { return report_; }

private:
    Settings settings_;
    Report report_;
};

}  // namespace dc::disc_jobs
