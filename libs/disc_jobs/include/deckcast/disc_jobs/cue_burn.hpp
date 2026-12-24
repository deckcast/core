// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Write an audio CD from a CUE sheet, once or more, and compare a disc with a CUE sheet. Run the jobs on a worker
/// thread.

#include <deckcast/base/job.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/cd/drive.hpp>
#include <deckcast/disc_jobs/burn_job.hpp>
#include <deckcast/disc_jobs/cue_plan.hpp>
#include <deckcast/disc_jobs/disc_verify.hpp>

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace dc::disc_jobs {

/// The settings of a write from a CUE sheet.
struct CueBurnSettings : BurnSettings {
    int write_offset{0};         ///< The write offset of the drive, in samples. Positive values move the audio later.
    CueBurnPlanOptions plan;     ///< The settings of the plan.
    VerifySettings verify_with;  ///< The settings of the verification: the read offset of the drive.
};

/// The result of a write from a CUE sheet.
struct CueBurnReport : BurnCounts {
    int tracks{0};                     ///< The number of tracks on each disc.
    s32 sectors{0};                    ///< The sectors from LBA 0 to the lead-out.
    bool cd_text{false};               ///< True when the discs have CD-TEXT.
    bool cdg{false};                   ///< True when the discs have R-W sub-channel data (CD+G graphics).
    std::vector<std::string> notes;    ///< The notes of the plan.
    std::vector<DiscVerify> verified;  ///< With BurnSettings::verify, the verification of each disc, in order.
};

/// Makes the plan of a CUE sheet file (see read_cue_burn()), then writes it at once (DAO) one time for each copy. A
/// disc that is not the same in the verification does not stop the copies: the report has its result. The first tenth
/// of the progress is the check of the files.
///
/// It fails like read_cue_burn() and dc::cd::write_disc(), with invalid_argument for a bad setting, and with conflict
/// after a cancel. A write that stops leaves a CD-R that cannot be used.
class CueBurnJob final : public BurnJob<CueBurnSettings, CueBurnReport> {
public:
    /// Makes the job.
    /// @param drive      The drive that writes. It must live longer than the job.
    /// @param cue        The CUE sheet file.
    /// @param settings   The settings of the write.
    /// @param next_disc  Asks for each next disc. Can be empty for one copy.
    CueBurnJob(cd::Drive& drive, std::filesystem::path cue, CueBurnSettings settings, NextDisc next_disc = {})
        : BurnJob(drive, std::move(settings), std::move(next_disc)), cue_(std::move(cue)) {}

protected:
    /// Makes the plan of the sheet.
    /// @param control  The progress of the check of the files and the cancel flag.
    [[nodiscard]] Result<void> prepare(const JobControl& control) override;
    /// Gives a tenth of the progress to the check of the files.
    [[nodiscard]] f64 prepare_share() const noexcept override { return 0.1; }
    /// Writes one disc from the plan.
    /// @param control   The cancel flag.
    /// @param on_write  Takes the progress of the write.
    [[nodiscard]] Result<void> write_copy(const JobControl& control, const cd::BurnProgress& on_write) override;
    /// Compares the disc with the plan.
    /// @param control  The progress and the cancel flag.
    [[nodiscard]] Result<void> verify_copy(const JobControl& control) override;

private:
    std::filesystem::path cue_;
    CueBurnPlan plan_;
};

/// Makes the plan of a CUE sheet file (see read_cue_burn()) and verifies the disc in the drive against
/// it: see verify_against(). The progress is 0 to 1: the first tenth is the check of the files. It
/// fails like read_cue_burn() and verify_against().
[[nodiscard]] Result<DiscVerify> verify_cue(cd::Drive& drive, const std::filesystem::path& cue,
                                            const VerifySettings& settings = {}, const CueBurnPlanOptions& options = {},
                                            const JobControl& control = {});

}  // namespace dc::disc_jobs
