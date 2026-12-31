// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "field_finder.hpp"

#include <algorithm>
#include <cmath>

namespace dc::analog::detail {

namespace {

/// The widths of the pulses, in seconds. A line pulse has 4.7 µs, an equalising pulse has 2.3 µs and a long pulse has
/// 27 µs.
constexpr f64 kLineMin = 3.6e-6;
constexpr f64 kLineMax = 6.5e-6;
constexpr f64 kBroadMin = 18.0e-6;
constexpr f64 kBroadMax = 34.0e-6;
constexpr f64 kPulseMin = 1.2e-6;
/// Some computers and cameras have one very long vertical pulse, without the short breaks. This is the smallest and the
/// largest width, in lines.
constexpr f64 kSolidMin = 1.8;
constexpr f64 kSolidMax = 12.0;

/// The part of the samples of a tape that is below the middle of the pulses. The pulses are 7.5 % of the signal.
constexpr f64 kPulseShare = 0.04;
/// The part of a new pulse level that goes to the threshold.
constexpr f64 kLevelGain = 0.3;
/// The lines without a pulse after which the finder looks for a jump, and the largest jump in lines.
constexpr u32 kLostLines = 2;
constexpr f64 kJumpReach = 0.4;

/// The largest distance of a pulse from its expected place, in lines.
constexpr f64 kLineReach = 0.03;
/// The largest distance of the start of a field from its expected place, in lines.
constexpr f64 kFieldReach = 2.5;
/// The part of a time error that goes to the next line, and to the length of the lines.
constexpr f64 kPhaseGain = 0.6;
constexpr f64 kLengthGain = 0.05;
/// The part of the lines that must have a pulse, for a field without vertical pulses.
constexpr f64 kLinesNeeded = 0.4;

/// Gives the part of a number after the decimal point, from -0.5 to 0.5.
f64 centred(f64 value) noexcept {
    return value - std::round(value);
}

}  // namespace

/// Gives the shape of a system with 525 or 625 lines.
FieldShape FieldShape::of(VideoSystem system) noexcept {
    return system == VideoSystem::pal ? FieldShape{313, 313, 312, 5, 0.0} : FieldShape{263, 263, 262, 6, 3.0};
}

/// Starts with the usual length of a line.
FieldFinder::FieldFinder(const RfStandard& standard, f64 video_rate)
    : shape_(FieldShape::of(standard.system)),
      rate_(video_rate),
      nominal_line_(video_rate / standard.line_rate),
      tape_(standard.tape()),
      pulse_depth_(-standard.sync),
      threshold_(standard.sync / 2.0),
      line_(nominal_line_) {}

/// Finds the pulses, then the fields.
void FieldFinder::push(const RfChunk& chunk, std::vector<FieldPlan>& out) {
    if (tape_) {
        follow_level(chunk);
    }
    find_pulses(chunk);
    find_fields(false, out);
}

/// Uses the pulses that are left.
void FieldFinder::finish(std::vector<FieldPlan>& out) {
    find_fields(true, out);
}

/// The next field starts at its expected place, or at a pulse that is not examined.
f64 FieldFinder::oldest() const noexcept {
    const f64 start = has_expected_ ? expected_.row_zero : search_ < pulses_.size() ? pulses_[search_].start : end_;
    return std::max(0.0, start - 8.0 * nominal_line_);
}

/// The carrier of a tape can be some percent too high or too low. The pulses are the lowest part of the video, so a
/// quantile finds them.
void FieldFinder::follow_level(const RfChunk& chunk) {
    constexpr usize kStep = 5;
    levels_.clear();
    for (usize i = 0; i < chunk.sync.size(); i += kStep) {
        levels_.push_back(chunk.sync[i]);
    }
    if (levels_.empty()) {
        return;
    }
    const auto place = levels_.begin() + static_cast<std::ptrdiff_t>(static_cast<f64>(levels_.size()) * kPulseShare);
    std::nth_element(levels_.begin(), place, levels_.end());
    const f64 wanted = static_cast<f64>(*place) + pulse_depth_ / 2.0;
    threshold_ += (wanted - threshold_) * (has_level_ ? kLevelGain : 1.0);
    has_level_ = true;
}

/// Finds the places where the signal crosses the middle between the pulse level and the blanking level.
void FieldFinder::find_pulses(const RfChunk& chunk) {
    constexpr f64 kStep = static_cast<f64>(BlockShape::sync_step) / static_cast<f64>(BlockShape::video_step);
    const f64 first = static_cast<f64>(chunk.start) / static_cast<f64>(BlockShape::video_step);
    const auto level = static_cast<f32>(threshold_);
    f32 before = last_value_;
    for (usize i = 0; i < chunk.sync.size(); ++i) {
        const f32 now = chunk.sync[i];
        const bool was_low = before < level;
        if (was_low != (now < level)) {
            const f64 part = static_cast<f64>((level - before) / (now - before));
            const f64 time = first + (static_cast<f64>(i) - 1.0 + part) * kStep;
            if (!was_low) {
                open_start_ = time;
            } else if (open_start_ >= 0.0) {
                const f64 width = time - open_start_;
                if (width > kPulseMin * rate_ && width < kSolidMax * nominal_line_) {
                    pulses_.push_back({open_start_, width});
                }
                open_start_ = -1.0;
            }
        }
        before = now;
    }
    last_value_ = before;
    end_ = first + static_cast<f64>(chunk.sync.size()) * kStep;
}

/// Compares the width.
bool FieldFinder::is_broad(const Pulse& pulse) const noexcept {
    return pulse.width > kBroadMin * rate_ && pulse.width < kBroadMax * rate_;
}

/// Compares the width.
bool FieldFinder::is_line(const Pulse& pulse) const noexcept {
    return pulse.width > kLineMin * rate_ && pulse.width < kLineMax * rate_;
}

/// A disc has only correct vertical pulses.
bool FieldFinder::starts_vertical(const Pulse& pulse) const noexcept {
    return is_broad(pulse) || (tape_ && pulse.width > kSolidMin * nominal_line_);
}

/// The line after the jump must also have a pulse. If not, the pulse is noise.
bool FieldFinder::find_jump(f64& expected) const {
    f64 best = kJumpReach * line_;
    bool found = false;
    const f64 middle = expected;
    for (usize i = pulse_at(middle - best); i < pulses_.size() && pulses_[i].start < middle + kJumpReach * line_; ++i) {
        const f64 after = pulses_[i].start + line_;
        const usize next = pulse_at(after - kLineReach * line_);
        if (is_line(pulses_[i]) && std::abs(pulses_[i].start - middle) < best && next < pulses_.size() &&
            pulses_[next].start < after + kLineReach * line_) {
            best = std::abs(pulses_[i].start - middle);
            expected = pulses_[i].start;
            found = true;
        }
    }
    return found;
}

/// Finds the pulse with a binary search.
usize FieldFinder::pulse_at(f64 time) const noexcept {
    const auto it = std::lower_bound(pulses_.begin(), pulses_.end(), time,
                                     [](const Pulse& pulse, f64 want) { return pulse.start < want; });
    return static_cast<usize>(it - pulses_.begin());
}

/// Counts the long pulses that have half a line between them, then finds the kind of the field from the line pulses
/// after them.
bool FieldFinder::examine_vertical(usize index, Vertical& out) const {
    const f64 half = line_ / 2.0;
    const f64 origin = pulses_[index].start;
    u32 broad = 0;
    u32 last = 0;
    for (usize i = index; i < pulses_.size() && pulses_[i].start < origin + 7.0 * half; ++i) {
        const f64 place = (pulses_[i].start - origin) / half;
        if (is_broad(pulses_[i]) && std::abs(centred(place)) < 0.1) {
            ++broad;
            last = static_cast<u32>(std::lround(place));
        }
    }
    if (broad < 3 && is_broad(pulses_[index])) {
        return false;
    }
    // When the first long pulses are not good, the last one gives the place: the pulse after it is short.
    f64 start = origin;
    const u32 count = last + 1;
    if (broad == 0) {
        // One very long pulse starts at the correct place.
    } else if (count < shape_.broad_pulses) {
        const usize next = pulse_at(origin + (static_cast<f64>(last) + 0.8) * half);
        const bool ends = next < pulses_.size() && !is_broad(pulses_[next]) &&
                          pulses_[next].start < origin + (static_cast<f64>(last) + 1.2) * half;
        if (ends) {
            start = origin - static_cast<f64>(shape_.broad_pulses - count) * half;
        }
    } else if (count > shape_.broad_pulses) {
        start = origin + static_cast<f64>(count - shape_.broad_pulses) * half;
    }
    u32 whole = 0;
    u32 halves = 0;
    for (usize i = pulse_at(start + 7.0 * line_); i < pulses_.size() && pulses_[i].start < start + 24.0 * line_; ++i) {
        if (is_line(pulses_[i])) {
            const f64 place = std::abs(centred((pulses_[i].start - start) / line_));
            whole += place < 0.1 ? 1U : 0U;
            halves += place > 0.4 ? 1U : 0U;
        }
    }
    if (whole + halves < 4) {
        return false;
    }
    out.first = whole > halves;
    out.row_zero = start - (shape_.first_broad - (out.first ? 0.0 : 0.5)) * line_;
    return true;
}

/// Follows the line pulses from row to row, then puts the rows without a pulse between their neighbours.
FieldPlan FieldFinder::track_lines(const Vertical& vertical, bool found) {
    FieldPlan plan;
    plan.first = vertical.first;
    plan.found = found;
    const usize rows = shape_.rows(vertical.first) + 3U;
    plan.lines.assign(rows, 0.0);
    std::vector<bool> good(rows, false);
    f64 expected = vertical.row_zero;
    usize near = pulse_at(expected - line_);
    const f64 reach = kLineReach * line_;
    u32 lost = 0;
    for (usize row = 0; row < rows; ++row) {
        while (near < pulses_.size() && pulses_[near].start < expected - reach) {
            ++near;
        }
        if (lost >= kLostLines && find_jump(expected)) {
            near = pulse_at(expected - reach);
        }
        // The usual pulse is the only one here. With noise, the pulse with the smallest error is the best.
        f64 error = reach;
        bool hit = false;
        for (usize i = near; i < pulses_.size() && pulses_[i].start < expected + reach; ++i) {
            const f64 one = pulses_[i].start - expected;
            if (std::abs(one) < std::abs(error)) {
                error = one;
                hit = true;
            }
        }
        plan.lines[row] = expected;
        lost = hit ? 0 : lost + (tape_ ? 1U : 0U);
        if (hit) {
            plan.lines[row] += error;
            good[row] = true;
            ++plan.good_lines;
            expected += kPhaseGain * error;
            line_ = std::clamp(line_ + kLengthGain * error, 0.97 * nominal_line_, 1.03 * nominal_line_);
        }
        expected += line_;
    }
    usize left = rows;
    for (usize row = 0; row < rows; ++row) {
        if (!good[row]) {
            continue;
        }
        if (left < row) {
            const f64 step = (plan.lines[row] - plan.lines[left]) / static_cast<f64>(row - left);
            for (usize i = left + 1; i < row; ++i) {
                plan.lines[i] = plan.lines[left] + step * static_cast<f64>(i - left);
            }
        } else if (left == rows) {
            for (usize i = 0; i < row; ++i) {
                plan.lines[i] = plan.lines[row] - line_ * static_cast<f64>(row - i);
            }
        }
        left = row;
    }
    return plan;
}

/// Each field needs the pulses to its end and some lines more. After a field, the next one is at a known place. If it
/// is not there, the finder uses the known place when it has line pulses, or searches the next vertical pulses.
void FieldFinder::find_fields(bool last, std::vector<FieldPlan>& out) {
    for (;;) {
        const f64 length = (shape_.first_rows + 30.0) * line_;
        Vertical next;
        bool found = false;
        if (has_expected_) {
            if (end_ < expected_.row_zero + length && !(last && end_ > expected_.row_zero + length - 32.0 * line_)) {
                return;
            }
            const f64 broad = expected_.row_zero + shape_.first_broad * line_;
            for (usize i = pulse_at(broad - kFieldReach * line_);
                 i < pulses_.size() && pulses_[i].start < broad + kFieldReach * line_ && !found; ++i) {
                found = starts_vertical(pulses_[i]) && examine_vertical(i, next) &&
                        std::abs(next.row_zero - expected_.row_zero) < kFieldReach * line_;
            }
            if (!found) {
                const usize from = pulse_at(expected_.row_zero);
                const usize to = pulse_at(expected_.row_zero + shape_.first_rows * line_);
                if (static_cast<f64>(to - from) < kLinesNeeded * shape_.first_rows) {
                    has_expected_ = false;
                    search_ = from;
                    continue;
                }
                next = expected_;
            }
            if (tape_) {
                // A game or a home computer gives only first fields. The files need the usual order.
                next.first = expected_.first;
            }
        } else {
            for (; search_ < pulses_.size() && !found; ++search_) {
                if (pulses_[search_].start + length > end_ && !last) {
                    break;
                }
                found = starts_vertical(pulses_[search_]) && examine_vertical(search_, next) &&
                        next.row_zero + shape_.rows(next.first) * line_ <= end_ && next.row_zero > 0.0;
            }
            if (!found) {
                break;
            }
        }
        out.push_back(track_lines(next, found));
        const f64 end = out.back().lines[shape_.rows(next.first)];
        expected_ = {end, !next.first};
        has_expected_ = true;
        const usize used = pulse_at(end - 8.0 * line_);
        pulses_.erase(pulses_.begin(), pulses_.begin() + static_cast<std::ptrdiff_t>(used));
        search_ = 0;
    }
    if (!has_expected_) {
        // Nothing before the search place can start a field.
        const usize used = search_ > 8 ? search_ - 8 : 0;
        pulses_.erase(pulses_.begin(), pulses_.begin() + static_cast<std::ptrdiff_t>(used));
        search_ -= used;
    }
}

}  // namespace dc::analog::detail
