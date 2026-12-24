// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/disc_jobs/burn_job.hpp>

#include <atomic>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "emulated_burner.hpp"

namespace dc::disc_jobs {
namespace {

/// The report of the test job: the steps that ran, in order.
struct StepReport : BurnCounts {
    std::string steps;  ///< "p" for prepare, "w" for a write and "v" for a verification.
};

/// A job that writes nothing and notes its steps.
class StepJob final : public BurnJob<BurnSettings, StepReport> {
public:
    /// Makes the job.
    StepJob(cd::Drive& drive, BurnSettings settings, NextDisc next_disc = {})
        : BurnJob(drive, settings, std::move(next_disc)) {}

    bool first{false};  ///< Ask for the first disc.
    int fail_at{0};     ///< The write that fails, from 1. 0: none.
    int writes{0};      ///< The writes that started.

protected:
    /// Notes the step.
    Result<void> prepare(const JobControl& control) override {
        report().steps += 'p';
        control.report(1.0);
        return {};
    }
    /// Gives a fifth of the progress to prepare().
    f64 prepare_share() const noexcept override { return 0.2; }
    /// Notes the step and reports half and all of the write.
    Result<void> write_copy(const JobControl& /*control*/, const cd::BurnProgress& on_write) override {
        report().steps += 'w';
        if (++writes == fail_at) {
            return fail(ErrorCode::io, "The write failed");
        }
        for (const f64 p : {0.5, 1.0}) {
            if (!on_write(p)) {
                return fail(ErrorCode::conflict, "stopped by the writer");
            }
        }
        return {};
    }
    /// Notes the step.
    Result<void> verify_copy(const JobControl& control) override {
        report().steps += 'v';
        control.report(1.0);
        return {};
    }
    /// Gives the choice of the test.
    bool ask_first() const noexcept override { return first; }
};

/// The drive of the tests.
struct Burner {
    std::shared_ptr<cd::test::BurnerState> state{std::make_shared<cd::test::BurnerState>()};
    cd::Drive drive{cd::test::make_drive(state)};
};

/// Checks the order of the steps, the disc numbers and the progress of two copies with a verification.
TEST(BurnJob, WritesAndVerifiesEachCopy) {
    Burner b;
    BurnSettings settings;
    settings.copies = 2;
    settings.verify = true;
    std::vector<int> asked;
    StepJob job(b.drive, settings, [&asked](int copy) {
        asked.push_back(copy);
        return true;
    });
    std::vector<f64> steps;
    auto report = job.run(fraction_control([&steps](f64 p) { steps.push_back(p); }));
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(report.value().steps, "pwvwv");
    EXPECT_EQ(report.value().copies, 2);
    EXPECT_FALSE(report.value().stopped);
    EXPECT_EQ(asked, std::vector<int>{2});
    const std::vector<f64> want{0.2, 0.3, 0.4, 0.6, 0.7, 0.8, 1.0, 1.0};
    ASSERT_EQ(steps.size(), want.size());
    for (usize i = 0; i < want.size(); ++i) {
        EXPECT_NEAR(steps[i], want[i], 1e-9) << i;
    }
}

/// Checks that a test write has no verification, and that a second run starts a new report.
TEST(BurnJob, TestWriteHasNoVerification) {
    Burner b;
    BurnSettings settings;
    settings.verify = true;
    settings.test_write = true;
    StepJob job(b.drive, settings);
    EXPECT_EQ(job.run().value().steps, "pw");
    EXPECT_EQ(job.run().value().steps, "pw");
}

/// Checks that a refusal stops the copies without an error, for the first disc too.
TEST(BurnJob, NextDiscStopsTheCopies) {
    Burner b;
    BurnSettings settings;
    settings.copies = 3;
    auto stopped = StepJob(b.drive, settings, [](int copy) { return copy < 3; }).run();
    ASSERT_TRUE(stopped.ok());
    EXPECT_TRUE(stopped.value().stopped);
    EXPECT_EQ(stopped.value().copies, 2);

    StepJob first(b.drive, {}, [](int) { return false; });
    first.first = true;
    auto none = first.run();
    ASSERT_TRUE(none.ok());
    EXPECT_TRUE(none.value().stopped);
    EXPECT_EQ(none.value().copies, 0);
}

/// Checks the bad settings, a write that fails and a cancel during a write.
TEST(BurnJob, Failures) {
    Burner b;
    for (const int copies : {0, 100}) {
        BurnSettings settings;
        settings.copies = copies;
        StepJob job(b.drive, settings);
        EXPECT_EQ(job.run().error().code, ErrorCode::invalid_argument);
        EXPECT_EQ(job.writes, 0);
    }
    BurnSettings two;
    two.copies = 2;
    StepJob failing(b.drive, two, [](int) { return true; });
    failing.fail_at = 1;
    EXPECT_EQ(failing.run().error().message, "The write failed");
    EXPECT_EQ(failing.writes, 1);

    std::atomic<bool> cancel{false};
    auto cancelled = StepJob(b.drive, two, [](int) {
                         return true;
                     }).run(fraction_control([&cancel](f64 p) { cancel = p > 0.3; }, &cancel));
    ASSERT_FALSE(cancelled.ok());
    EXPECT_EQ(cancelled.error().code, ErrorCode::conflict);
    EXPECT_EQ(cancelled.error().message, "The burn was cancelled");
}

}  // namespace
}  // namespace dc::disc_jobs
