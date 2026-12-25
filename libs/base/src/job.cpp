// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/job.hpp>

#include <utility>

namespace dc {

namespace {

/// Limits a fraction to the range 0 to 1. The comparison is false for not-a-number, which gives 0.
f64 limit_fraction(f64 fraction) noexcept {
    if (!(fraction > 0.0)) {
        return 0.0;
    }
    return fraction < 1.0 ? fraction : 1.0;
}

}  // namespace

/// Keeps the listener in shared memory, so that a copy of the control does not copy the function.
JobControl::JobControl(Listener listener, const std::atomic<bool>* cancel) : cancel_(cancel) {
    if (listener) {
        listener_ = std::make_shared<const Listener>(std::move(listener));
    }
}

/// Maps the range into the range of this control. A range that ends before it starts has no length.
JobControl JobControl::part(f64 from, f64 to, std::string_view step) const {
    JobControl inner = *this;
    const f64 first = limit_fraction(from);
    const f64 last = limit_fraction(to);
    inner.from_ = from_ + span_ * first;
    inner.span_ = last > first ? span_ * (last - first) : 0.0;
    if (!step.empty()) {
        inner.step_ = step;
    }
    return inner;
}

/// Maps the fraction into the range of the control and calls the listener.
void JobControl::report(f64 fraction) const {
    if (listener_) {
        (*listener_)(step_, from_ + span_ * limit_fraction(fraction));
    }
}

/// Reports the quotient.
void JobControl::report(u64 done, u64 total) const {
    report(total == 0 ? 1.0 : static_cast<f64>(done) / static_cast<f64>(total));
}

/// Makes an error from the cancel flag.
Result<void> JobControl::check() const {
    if (cancelled()) {
        return fail(ErrorCode::conflict, "The job was cancelled");
    }
    return {};
}

/// Puts a copy of the control in the function.
std::function<void(f64)> JobControl::progress_function() const {
    if (!listener_) {
        return {};
    }
    // The copy keeps the listener alive when the function lives longer than this control.
    return [control = *this](f64 fraction) { control.report(fraction); };
}

/// Leaves out the name of the step.
JobControl fraction_control(std::function<void(f64)> progress, const std::atomic<bool>* cancel) {
    if (!progress) {
        return JobControl({}, cancel);
    }
    return JobControl([progress = std::move(progress)](std::string_view, f64 fraction) { progress(fraction); }, cancel);
}

}  // namespace dc
