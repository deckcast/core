// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/job.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;

/// The progress calls that a test received.
using Calls = std::vector<std::pair<std::string, dc::f64>>;

/// Makes a listener that keeps each call.
dc::JobControl::Listener keep(Calls& calls) {
    return [&calls](std::string_view step, dc::f64 fraction) { calls.emplace_back(step, fraction); };
}

/// A job that writes one file in ten blocks.
class WriteJob final : public dc::Job<int> {
public:
    /// Keeps the output path and a function that runs after each block.
    explicit WriteJob(fs::path file, std::function<void(int)> after_block = {})
        : file_(std::move(file)), after_block_(std::move(after_block)) {}

    bool fail_at_end{false};  ///< Fail after the last block.

private:
    /// Writes the blocks and gives their number.
    dc::Result<int> execute(const dc::JobControl& control) override {
        const auto part = outputs().add(file_);
        if (!part.ok()) {
            return part.error();
        }
        std::ofstream out(part.value(), std::ios::binary);
        for (int block = 0; block < 10; ++block) {
            if (auto go = control.check(); !go.ok()) {
                return go.error();
            }
            out << 'x';
            control.report(static_cast<dc::u64>(block) + 1, 10);
            if (after_block_) {
                after_block_(block);
            }
        }
        if (fail_at_end) {
            return dc::fail(dc::ErrorCode::io, "The disk is full");
        }
        return 10;
    }

    fs::path file_;
    std::function<void(int)> after_block_;
};

/// Gives a path in the temporary folder that does not exist.
fs::path free_path(const char* name) {
    auto file = fs::temp_directory_path() / name;
    fs::remove(file);
    fs::remove(file.string() + ".part");
    return file;
}

/// Checks that a default control reports nothing, never stops and gives an empty function.
TEST(JobControl, Default) {
    const dc::JobControl control;
    control.report(0.5);
    EXPECT_FALSE(control.cancelled());
    EXPECT_TRUE(control.check().ok());
    EXPECT_FALSE(control.progress_function());
    EXPECT_EQ(control.cancel_flag(), nullptr);
}

/// Checks the fractions and the steps of parts and of parts in parts.
TEST(JobControl, Parts) {
    Calls calls;
    const dc::JobControl control(keep(calls));
    const auto write = control.part(0.0, 0.8, "Writing");
    write.report(0.5);
    write.part(0.5, 1.0).report(1, 2);
    control.part(0.8, 1.0, "Checksums").report(1.0);
    ASSERT_EQ(calls.size(), 3U);
    EXPECT_EQ(calls.at(0).first, "Writing");
    EXPECT_DOUBLE_EQ(calls.at(0).second, 0.4);
    EXPECT_EQ(calls.at(1).first, "Writing");
    EXPECT_DOUBLE_EQ(calls.at(1).second, 0.6);
    EXPECT_EQ(calls.at(2).first, "Checksums");
    EXPECT_DOUBLE_EQ(calls.at(2).second, 1.0);
}

/// Checks the limits: values out of the range, not-a-number, a total of 0 and a part that ends before it starts.
TEST(JobControl, Limits) {
    Calls calls;
    const dc::JobControl control(keep(calls));
    control.report(-1.0);
    control.report(2.0);
    control.report(std::numeric_limits<dc::f64>::quiet_NaN());
    control.report(0, 0);
    control.part(0.7, 0.2).report(1.0);
    ASSERT_EQ(calls.size(), 5U);
    EXPECT_DOUBLE_EQ(calls.at(0).second, 0.0);
    EXPECT_DOUBLE_EQ(calls.at(1).second, 1.0);
    EXPECT_DOUBLE_EQ(calls.at(2).second, 0.0);
    EXPECT_DOUBLE_EQ(calls.at(3).second, 1.0);
    EXPECT_DOUBLE_EQ(calls.at(4).second, 0.7);
}

/// Checks that the progress function works after its control is gone.
TEST(JobControl, ProgressFunction) {
    Calls calls;
    std::function<void(dc::f64)> progress;
    {
        const dc::JobControl control(keep(calls));
        progress = control.part(0.5, 1.0, "Verify").progress_function();
    }
    ASSERT_TRUE(progress);
    progress(0.5);
    ASSERT_EQ(calls.size(), 1U);
    EXPECT_EQ(calls.at(0).first, "Verify");
    EXPECT_DOUBLE_EQ(calls.at(0).second, 0.75);
}

/// Checks that a complete job gives its report, its file and a last progress of 1.
TEST(Job, Completes) {
    const auto file = free_path("dc_job_completes.bin");
    Calls calls;
    WriteJob job(file);
    const auto report = job.run(dc::JobControl(keep(calls)));
    ASSERT_TRUE(report.ok());
    EXPECT_EQ(report.value(), 10);
    EXPECT_EQ(fs::file_size(file), 10U);
    ASSERT_FALSE(calls.empty());
    EXPECT_DOUBLE_EQ(calls.back().second, 1.0);
    fs::remove(file);
}

/// Checks that a cancel during the work gives conflict and leaves no file, and that the job can run again.
TEST(Job, CancelLeavesNoFile) {
    const auto file = free_path("dc_job_cancel.bin");
    std::atomic<bool> cancel{false};
    WriteJob job(file, [&cancel](int block) { cancel = cancel || block == 3; });
    const auto stopped = job.run(dc::JobControl({}, &cancel));
    ASSERT_FALSE(stopped.ok());
    EXPECT_EQ(stopped.error().code, dc::ErrorCode::conflict);
    EXPECT_FALSE(fs::exists(file));
    EXPECT_FALSE(fs::exists(file.string() + ".part"));
    EXPECT_TRUE(job.run().ok());
    EXPECT_TRUE(fs::exists(file));
    fs::remove(file);
}

/// Checks that a job that is cancelled before the start does not run.
TEST(Job, CancelBeforeStart) {
    const std::atomic<bool> cancel{true};
    int blocks = 0;
    WriteJob job(free_path("dc_job_before.bin"), [&blocks](int) { ++blocks; });
    EXPECT_FALSE(job.run(dc::JobControl({}, &cancel)).ok());
    EXPECT_EQ(blocks, 0);
}

/// Checks that a failure keeps its error and leaves no file.
TEST(Job, FailureLeavesNoFile) {
    const auto file = free_path("dc_job_failure.bin");
    WriteJob job(file);
    job.fail_at_end = true;
    const auto report = job.run();
    ASSERT_FALSE(report.ok());
    EXPECT_EQ(report.error().code, dc::ErrorCode::io);
    EXPECT_FALSE(fs::exists(file));
    EXPECT_FALSE(fs::exists(file.string() + ".part"));
}

/// Checks that fraction_control() gives the fraction of each part to a function without steps.
TEST(Job, FractionControlLeavesOutTheStep) {
    dc::f64 last = -1.0;
    std::atomic<bool> cancel{false};
    const auto control = dc::fraction_control([&last](dc::f64 p) { last = p; }, &cancel);
    control.part(0.5, 1.0, "Writing").report(0.5);
    EXPECT_DOUBLE_EQ(last, 0.75);
    cancel = true;
    EXPECT_TRUE(control.cancelled());
    EXPECT_FALSE(dc::fraction_control({}).progress_function());
}

}  // namespace
