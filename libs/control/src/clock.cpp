// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/control/clock.hpp>

#include <algorithm>
#include <cmath>

namespace dc::control {

namespace {

/// A gap between pulses that starts the tempo measurement again: 1 second.
constexpr std::int64_t max_gap_ns = 1'000'000'000;

/// The fewest pulses for a tempo.
constexpr std::size_t min_pulses = 6;

/// Gives the frames each second of a rate, rounded up for 29.97.
int frames_per_second(FrameRate rate) noexcept {
    switch (rate) {
        case FrameRate::fps24: return 24;
        case FrameRate::fps25: return 25;
        default: return 30;
    }
}

/// Adds frames to a position, with the carry into seconds, minutes and hours, and the frame
/// numbers that drop frame time code does not use.
TimeCode add_frames(TimeCode code, int frames) noexcept {
    const int fps = frames_per_second(code.rate);
    code.frames += frames;
    while (code.frames >= fps) {
        code.frames -= fps;
        if (++code.seconds == 60) {
            code.seconds = 0;
            if (++code.minutes == 60) {
                code.minutes = 0;
                code.hours = (code.hours + 1) % 24;
            }
            if (code.rate == FrameRate::fps30_drop && code.minutes % 10 != 0 && code.frames < 2) {
                code.frames += 2;  // Frames 0 and 1 do not exist at the start of this minute.
            }
        }
    }
    return code;
}

}  // namespace

/// Makes a follower with a window of pulses, limited to 2 to 192.
ClockFollower::ClockFollower(int window) : window_(static_cast<std::size_t>(std::clamp(window, 2, 192))) {
    times_.reserve(window_);
}

/// Forgets the tempo, the transport and the position.
void ClockFollower::reset() noexcept {
    times_.clear();
    tempo_ = 0.0;
    position_ = 0;
    running_ = false;
    waiting_ = false;
}

/// Fits a line through the pulse times; its slope is the interval of one pulse.
void ClockFollower::update_tempo() {
    const std::size_t n = times_.size();
    if (n < min_pulses) {
        return;
    }
    // Least squares with x = 0 .. n-1 and y = time from the first pulse.
    const double mean_x = static_cast<double>(n - 1) / 2.0;
    double mean_y = 0.0;
    for (const auto t : times_) {
        mean_y += static_cast<double>(t - times_.front());
    }
    mean_y /= static_cast<double>(n);
    double sxy = 0.0;
    double sxx = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const double dx = static_cast<double>(i) - mean_x;
        sxy += dx * (static_cast<double>(times_[i] - times_.front()) - mean_y);
        sxx += dx * dx;
    }
    const double interval_ns = sxy / sxx;
    if (interval_ns > 0.0) {
        tempo_ = 60e9 / (interval_ns * clock_pulses_per_beat);
    }
}

/// Reads one clock, transport or song position message.
void ClockFollower::process(const MidiMessage& message, std::int64_t time_ns) {
    switch (message.type) {
        case MessageType::clock:
            if (!times_.empty() && (time_ns - times_.back() > max_gap_ns || time_ns < times_.back())) {
                times_.clear();
                tempo_ = 0.0;
            }
            if (times_.size() == window_) {
                times_.erase(times_.begin());
            }
            times_.push_back(time_ns);
            update_tempo();
            if (running_) {
                if (waiting_) {
                    waiting_ = false;
                } else {
                    ++position_;
                }
            }
            break;
        case MessageType::start:
            position_ = 0;
            running_ = true;
            waiting_ = true;
            break;
        case MessageType::continue_:
            running_ = true;
            waiting_ = true;
            break;
        case MessageType::stop: running_ = false; break;
        case MessageType::song_position:
            // One unit is a sixteenth note: 6 pulses.
            position_ = static_cast<std::int64_t>(message.value14()) * 6;
            break;
        default: break;
    }
}

/// Makes a generator at a tempo.
ClockGenerator::ClockGenerator(double tempo) : tempo_(0.0), interval_ns_(0.0) {
    set_tempo(tempo);
}

/// Changes the tempo, limited to 20 to 999 beats per minute.
void ClockGenerator::set_tempo(double tempo) noexcept {
    tempo_ = std::isfinite(tempo) ? std::clamp(tempo, 20.0, 999.0) : 120.0;
    if (origin_ns_ && count_ > 0) {
        // The new origin is the last pulse: the next pulse is one new interval after it.
        origin_ns_ = *origin_ns_ + static_cast<double>(count_ - 1) * interval_ns_;
        count_ = 1;
    }
    interval_ns_ = 60e9 / (tempo_ * clock_pulses_per_beat);
}

/// Starts the pulses at a time.
void ClockGenerator::begin(std::int64_t time_ns) {
    origin_ns_ = static_cast<double>(time_ns);
    count_ = 0;
}

/// Gives a start message at the time of the next pulse.
void ClockGenerator::start(std::vector<Timed>& out) {
    if (origin_ns_) {
        out.emplace_back(static_cast<std::int64_t>(std::llround(next_ns())), MidiMessage{MessageType::start, 0, 0, 0});
    }
}

/// Gives a song position message and a continue message at the time of the next pulse.
void ClockGenerator::continue_from(std::uint16_t sixteenths, std::vector<Timed>& out) {
    if (origin_ns_) {
        const auto value = std::min<std::uint16_t>(sixteenths, 16383);
        const auto at = static_cast<std::int64_t>(std::llround(next_ns()));
        out.emplace_back(at, MidiMessage{MessageType::song_position, 0, static_cast<std::uint8_t>(value & 0x7FU),
                                         static_cast<std::uint8_t>(value >> 7U)});
        out.emplace_back(at, MidiMessage{MessageType::continue_, 0, 0, 0});
    }
}

/// Gives a stop message at a time.
void ClockGenerator::stop(std::int64_t time_ns, std::vector<Timed>& out) {
    out.emplace_back(time_ns, MidiMessage{MessageType::stop, 0, 0, 0});
}

/// Gives the pulses that are due. Each time is the origin plus a whole number of intervals, so the
/// pulses do not drift.
void ClockGenerator::advance(std::int64_t time_ns, std::vector<Timed>& out) {
    if (!origin_ns_) {
        return;
    }
    // After a long pause of the caller, skip to the present instead of a burst of old pulses.
    const double now = static_cast<double>(time_ns);
    if (now - next_ns() > interval_ns_ * clock_pulses_per_beat) {
        count_ += static_cast<std::int64_t>(std::floor((now - next_ns()) / interval_ns_));
    }
    while (next_ns() <= now + 0.5) {
        out.emplace_back(static_cast<std::int64_t>(std::llround(next_ns())), MidiMessage{MessageType::clock, 0, 0, 0});
        ++count_;
    }
}

/// Gives the time of a position in seconds.
double time_code_seconds(const TimeCode& code) noexcept {
    if (code.rate == FrameRate::fps30_drop) {
        const std::int64_t minutes = static_cast<std::int64_t>(code.hours) * 60 + code.minutes;
        const std::int64_t frame = minutes * 60 * 30 + static_cast<std::int64_t>(code.seconds) * 30 + code.frames -
                                   2 * (minutes - minutes / 10);
        return static_cast<double>(frame) * 1001.0 / 30000.0;
    }
    const int fps = frames_per_second(code.rate);
    return code.hours * 3600.0 + code.minutes * 60.0 + code.seconds + static_cast<double>(code.frames) / fps;
}

/// Keeps a piece of the position, and gives the position after piece 7 of a forward sequence.
std::optional<TimeCode> TimeCodeReader::quarter_frame(const MidiMessage& message) {
    if (message.type != MessageType::time_code) {
        return std::nullopt;
    }
    const int piece = (message.data1 >> 4U) & 0x07;
    const auto value = static_cast<std::uint8_t>(message.data1 & 0x0FU);
    if (piece == 0 || piece != last_ + 1) {
        seen_ = 0;  // A new sequence, or the order is not forward.
    }
    last_ = piece;
    if (piece != 0 && seen_ == 0) {
        return std::nullopt;
    }
    pieces_[static_cast<std::size_t>(piece)] = value;
    seen_ = static_cast<std::uint8_t>(seen_ | (1U << static_cast<unsigned>(piece)));
    if (piece != 7 || seen_ != 0xFF) {
        return std::nullopt;
    }
    TimeCode code;
    code.frames = pieces_[0] | ((pieces_[1] & 0x01) << 4);
    code.seconds = pieces_[2] | ((pieces_[3] & 0x03) << 4);
    code.minutes = pieces_[4] | ((pieces_[5] & 0x03) << 4);
    code.hours = pieces_[6] | ((pieces_[7] & 0x01) << 4);
    code.rate = static_cast<FrameRate>((pieces_[7] >> 1U) & 0x03);
    if (code.hours > 23 || code.minutes > 59 || code.seconds > 59 || code.frames >= frames_per_second(code.rate)) {
        return std::nullopt;
    }
    return add_frames(code, 2);
}

/// Reads a full frame message.
std::optional<TimeCode> TimeCodeReader::full_frame(std::span<const std::uint8_t> sysex) {
    if (sysex.size() != 8 || sysex[0] != 0x7F || sysex[2] != 0x01 || sysex[3] != 0x01) {
        return std::nullopt;
    }
    TimeCode code;
    code.rate = static_cast<FrameRate>((sysex[4] >> 5U) & 0x03);
    code.hours = sysex[4] & 0x1F;
    code.minutes = sysex[5] & 0x3F;
    code.seconds = sysex[6] & 0x3F;
    code.frames = sysex[7] & 0x1F;
    if (code.hours > 23 || code.minutes > 59 || code.seconds > 59 || code.frames >= frames_per_second(code.rate)) {
        return std::nullopt;
    }
    seen_ = 0;
    last_ = -1;
    return code;
}

}  // namespace dc::control
