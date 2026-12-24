// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/cd/disc_reader.hpp>
#include <deckcast/disc_jobs/cue_burn.hpp>

namespace dc::disc_jobs {

/// Reads the sheet and puts the facts of the plan in the report.
Result<void> CueBurnJob::prepare(const JobControl& control) {
    if (auto good = check_write_offset(settings().write_offset); !good.ok()) {
        return good;
    }
    auto plan = read_cue_burn(cue_, settings().plan, control);
    if (!plan.ok()) {
        return plan.error();
    }
    plan_ = std::move(plan).value();
    report().tracks = static_cast<int>(plan_.layout.tracks.size());
    report().sectors = cd::layout_sectors(plan_.layout);
    report().cd_text = plan_.layout.cd_text.has_value();
    report().cdg = plan_.layout.rw_subcode;
    report().notes = plan_.notes;
    return {};
}

/// Starts the streams of the plan again for each disc.
Result<void> CueBurnJob::write_copy(const JobControl& control, const cd::BurnProgress& on_write) {
    const auto options = burn_options(settings(), settings().write_offset);
    const auto* cancel = control.cancel_flag();
    if (plan_.layout.rw_subcode) {
        return cd::write_disc(drive(), plan_.layout, burn_stream(plan_, cancel), burn_subcode(plan_, cancel), options,
                              on_write);
    }
    return cd::write_disc(drive(), plan_.layout, burn_stream(plan_, cancel), options, on_write);
}

/// Reads the disc without C2 pointers and compares it with the stream of the plan.
Result<void> CueBurnJob::verify_copy(const JobControl& control) {
    cd::DriveReader reader(drive(), false);
    auto checked = verify_against(reader, plan_.layout, burn_stream(plan_, control.cancel_flag()),
                                  settings().verify_with, control);
    if (!checked.ok()) {
        return checked.error();
    }
    report().verified.push_back(std::move(checked).value());
    return {};
}

/// Makes the plan of a CUE sheet file and verifies the disc in the drive against it.
Result<DiscVerify> verify_cue(cd::Drive& drive, const std::filesystem::path& cue, const VerifySettings& settings,
                              const CueBurnPlanOptions& options, const JobControl& control) {
    constexpr f64 kPlanShare = 0.1;
    auto plan = read_cue_burn(cue, options, control.part(0.0, kPlanShare));
    if (!plan.ok()) {
        return plan.error();
    }
    if (auto ready = drive.ready(); !ready.ok()) {
        return ready.error();
    }
    cd::DriveReader reader(drive, false);
    return verify_against(reader, plan.value().layout, burn_stream(plan.value(), control.cancel_flag()), settings,
                          control.part(kPlanShare, 1.0));
}

}  // namespace dc::disc_jobs
