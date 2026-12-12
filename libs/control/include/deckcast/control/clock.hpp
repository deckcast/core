// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// MIDI clock and MIDI time code: follow the tempo and the position of another device, and send
/// the clock of the application to other devices.

#include <deckcast/control/midi.hpp>

#include <deckcast/base/types.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace dc::control {

/// The MIDI clock rate: 24 pulses for each quarter note.
inline constexpr int clock_pulses_per_beat = 24;

/// Follows the MIDI clock of another device: the tempo, the transport and the position.
///
/// Give it each clock, start, continue, stop and song position message with the time when it
/// came. The tempo is the slope of a line through the times of the last pulses, so a jitter of
/// some milliseconds on each pulse does not move the tempo much.
class ClockFollower {
public:
    /// Makes a follower that uses the last window pulses (2 to 192) for the tempo.
    explicit ClockFollower(int window = 48);

    /// Reads one message that came at time_ns (nanoseconds of a steady clock). Other messages
    /// are ignored.
    void process(const MidiMessage& message, s64 time_ns);

    /// Gives the tempo in beats per minute, or 0 when it is not known yet. It needs 6 pulses. A
    /// gap of more than 1 second between pulses starts the measurement again.
    [[nodiscard]] f64 tempo() const noexcept { return tempo_; }

    /// Tells if the transport runs: after start or continue, until stop.
    [[nodiscard]] bool running() const noexcept { return running_; }

    /// Gives the position in pulses from the start of the song. It moves only while the
    /// transport runs. The first pulse after start or continue is the position itself.
    [[nodiscard]] s64 position() const noexcept { return position_; }

    /// Gives the position in beats (quarter notes).
    [[nodiscard]] f64 beats() const noexcept { return static_cast<f64>(position_) / clock_pulses_per_beat; }

    /// Forgets the tempo, the transport and the position.
    void reset() noexcept;

private:
    /// Calculates the tempo from the pulse times.
    void update_tempo();

    std::vector<s64> times_;  ///< The times of the last pulses, the oldest first.
    usize window_;
    f64 tempo_{0.0};
    s64 position_{0};
    bool running_{false};
    bool waiting_{false};  ///< The next pulse after start or continue does not move the position.
};

/// Makes the MIDI clock of the application for other devices.
///
/// Call advance() often, for example every millisecond or in each audio buffer. It gives the
/// messages that are due, each with its exact time, so that the caller can send them at that time.
class ClockGenerator {
public:
    /// A message and the time (nanoseconds of a steady clock) to send it.
    using Timed = std::pair<s64, MidiMessage>;

    /// Makes a generator at a tempo in beats per minute (20 to 999). It sends no pulses before
    /// begin().
    explicit ClockGenerator(f64 tempo = 120.0);

    /// Starts the pulses at time_ns. The pulses run also when the transport is stopped, as most
    /// devices expect.
    void begin(s64 time_ns);

    /// Changes the tempo, 20 to 999 beats per minute. The next pulse comes one new interval after
    /// the last pulse.
    void set_tempo(f64 tempo) noexcept;

    /// Gives the tempo in beats per minute.
    [[nodiscard]] f64 tempo() const noexcept { return tempo_; }

    /// Starts the transport from the start of the song at the next pulse. Gives a start message
    /// at that time.
    void start(std::vector<Timed>& out);

    /// Continues the transport from a position in sixteenth notes (0 to 16383) at the next pulse.
    /// Gives a song position message and a continue message.
    void continue_from(u16 sixteenths, std::vector<Timed>& out);

    /// Stops the transport now. Gives a stop message.
    void stop(s64 time_ns, std::vector<Timed>& out);

    /// Gives the pulses that are due up to time_ns.
    void advance(s64 time_ns, std::vector<Timed>& out);

private:
    f64 tempo_;
    f64 interval_ns_;
    /// Gives the exact time of the next pulse. Call it only when the pulses run.
    [[nodiscard]] f64 next_ns() const noexcept { return *origin_ns_ + static_cast<f64>(count_) * interval_ns_; }

    std::optional<f64> origin_ns_;  ///< The time of pulse 0 at this tempo, when the pulses run.
    s64 count_{0};                  ///< The number of the next pulse from the origin.
};

/// The frame rates of MIDI time code.
enum class FrameRate : u8 {
    fps24,       ///< 24 frames each second.
    fps25,       ///< 25 frames each second.
    fps30_drop,  ///< 29.97 frames each second, drop frame.
    fps30,       ///< 30 frames each second.
};

/// A time code position.
struct TimeCode {
    int hours{0};                      ///< 0 to 23.
    int minutes{0};                    ///< 0 to 59.
    int seconds{0};                    ///< 0 to 59.
    int frames{0};                     ///< 0 to the frame rate - 1.
    FrameRate rate{FrameRate::fps25};  ///< The frame rate.

    /// Compares two positions.
    friend constexpr bool operator==(const TimeCode&, const TimeCode&) = default;
};

/// Gives the time of a time code position in seconds. Drop frame positions use the frame
/// numbers that SMPTE drops.
[[nodiscard]] f64 time_code_seconds(const TimeCode& code) noexcept;

/// Reads MIDI time code: quarter frame messages and full frame messages.
class TimeCodeReader {
public:
    /// Reads a quarter frame message. Gives the position when the eighth piece of a position
    /// came: that is the position at the first piece, plus two frames.
    std::optional<TimeCode> quarter_frame(const MidiMessage& message);

    /// Reads the data of a system exclusive message. Gives the position of a full frame message
    /// (7F id 01 01 hh mm ss ff), or no value for other data.
    std::optional<TimeCode> full_frame(std::span<const u8> sysex);

private:
    std::array<u8, 8> pieces_{};
    u8 seen_{0};    ///< One bit for each piece since the last piece 0.
    int last_{-1};  ///< The last piece number, to find the direction.
};

}  // namespace dc::control
