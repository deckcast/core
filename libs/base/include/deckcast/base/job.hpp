// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The base of long tasks, such as an image conversion or a disc read. JobControl carries the progress and the cancel
/// flag through all the functions of a task. Job is the base class of a task: it keeps the output files under
/// temporary names until the task is complete. A job has no thread and no window. The caller selects the thread.

#include <deckcast/base/cancel.hpp>
#include <deckcast/base/output_files.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace dc {

/// Gives the progress of a task to its caller, and tells the task when to stop. A JobControl is a small value: give it
/// to each function of the task as a const reference. A default JobControl reports nothing and never stops.
class JobControl {
public:
    /// Receives the progress: the name of the step, which can be empty, and the part of all the work that is complete
    /// (0 to 1). It runs on the thread of the job. The text of the step is valid only during the call.
    using Listener = std::function<void(std::string_view step, f64 fraction)>;

    /// Makes a control that reports nothing and never stops.
    JobControl() = default;

    /// Makes the control of a whole job.
    /// @param listener  Receives the progress. Can be empty.
    /// @param cancel    The cancel flag, which can be null. It must live longer than the control and its parts.
    explicit JobControl(Listener listener, const std::atomic<bool>* cancel = nullptr);

    /// Makes the control of one part of the work. The part reports 0 to 1, and the listener gets from to to.
    /// @param from  The fraction of this control where the part starts.
    /// @param to    The fraction of this control where the part ends.
    /// @param step  The name of the step. An empty name keeps the step of this control.
    [[nodiscard]] JobControl part(f64 from, f64 to, std::string_view step = {}) const;

    /// Reports the progress of this control. Values out of the range 0 to 1 are limited, and not-a-number is 0.
    void report(f64 fraction) const;

    /// Reports done of total units, for example bytes. A total of 0 reports 1.
    void report(u64 done, u64 total) const;

    /// Tells if the caller asked the job to stop.
    [[nodiscard]] bool cancelled() const noexcept { return is_cancelled(cancel_); }

    /// Fails with conflict when the caller asked the job to stop. Call it for each block of the work.
    [[nodiscard]] Result<void> check() const;

    /// Gives the progress as a function, for the core functions that take one. It is empty when there is no listener.
    [[nodiscard]] std::function<void(f64)> progress_function() const;

    /// Gives the cancel flag, for the core functions that take one. It can be null.
    [[nodiscard]] const std::atomic<bool>* cancel_flag() const noexcept { return cancel_; }

private:
    std::shared_ptr<const Listener> listener_;  // Null when there is no listener. The parts share it.
    const std::atomic<bool>* cancel_{nullptr};
    f64 from_{0.0};
    f64 span_{1.0};
    std::string step_;
};

/// Makes the control of a job from a progress function that takes only the fraction, not the name of the step.
/// @param progress  Receives the fraction from 0 to 1. Can be empty.
/// @param cancel    The cancel flag, which can be null. It must live longer than the control.
[[nodiscard]] JobControl fraction_control(std::function<void(f64)> progress, const std::atomic<bool>* cancel = nullptr);

/// The base class of a long task that gives a Report. A subclass gives only execute(). The base stops a cancelled job
/// before it starts, commits the output files when execute() succeeds, and removes them when it fails.
template <class Report>
class Job {
public:
    /// Removes the output files that were not committed.
    virtual ~Job() = default;

    Job(const Job&) = delete;
    Job& operator=(const Job&) = delete;
    Job(Job&&) = delete;
    Job& operator=(Job&&) = delete;

    /// Does the task on the thread of the caller, and gives its report. A second call does the task again.
    /// @param control  The progress and the cancel flag.
    /// It fails with the errors of the task and of OutputFiles::commit(), and with conflict after a cancel.
    [[nodiscard]] Result<Report> run(const JobControl& control = {}) {
        if (auto go = control.check(); !go.ok()) {
            return go.error();
        }
        outputs_.discard();
        auto report = execute(control);
        if (!report.ok()) {
            outputs_.discard();
            return report;
        }
        if (auto saved = outputs_.commit(); !saved.ok()) {
            return saved.error();
        }
        control.report(1.0);
        return report;
    }

protected:
    /// Makes the base of a job.
    Job() = default;

    /// Does the work. Write each output file to the path that outputs().add() gives, and close it.
    /// @param control  The progress and the cancel flag. Call its check() for each block of the work.
    [[nodiscard]] virtual Result<Report> execute(const JobControl& control) = 0;

    /// Gives the output files of the job.
    [[nodiscard]] OutputFiles& outputs() noexcept { return outputs_; }

private:
    OutputFiles outputs_;
};

}  // namespace dc
