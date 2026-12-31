// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The second stage of the decode: it finds the synchronisation pulses, the fields and the lines. This
/// stage goes through the capture from the start to the end on one thread. It has little work.

#include <deckcast/base/types.hpp>

#include <deque>
#include <vector>

#include "rf_demodulator.hpp"

namespace dc::analog::detail {

/// The place of a field in the capture. All times are in samples of the video (RfChunk::video).
struct FieldPlan {
    bool first{true};   ///< The first field of a frame.
    bool found{true};   ///< The field has its vertical pulses. If not, its place comes from the field before it.
    u32 good_lines{0};  ///< The lines that have their own pulse.
    /// The start of each row, and of two rows more. Row 0 is line 1 of the first field, and the line in the same place
    /// of the second field.
    std::vector<f64> lines;
};

/// The rows of a field and their place.
struct FieldShape {
    /// Gives the shape for the fields of a system.
    [[nodiscard]] static FieldShape of(VideoSystem system) noexcept;

    u32 stored_rows{263};  ///< The rows that a file has for each field.
    u32 first_rows{263};   ///< The lines of the first field.
    u32 second_rows{262};  ///< The lines of the second field.
    u32 broad_pulses{6};   ///< The long pulses at the start of a field.
    f64 first_broad{3.0};  ///< The row where the long pulses of the first field start. In the second field they start
                           ///< half a line earlier.

    /// Gives the lines of a field.
    [[nodiscard]] u32 rows(bool first) const noexcept { return first ? first_rows : second_rows; }
};

/// Finds the fields in the synchronisation signal.
class FieldFinder {
public:
    /// Makes a finder.
    /// @param standard    The numbers of the system.
    /// @param video_rate  The samples of the video in a second.
    FieldFinder(const RfStandard& standard, f64 video_rate);

    /// Adds the next chunk and gives the fields that are complete now.
    void push(const RfChunk& chunk, std::vector<FieldPlan>& out);

    /// Gives the last complete field at the end of the capture.
    void finish(std::vector<FieldPlan>& out);

    /// Gives the first video sample that a later field can use. The samples before it are not necessary any more.
    [[nodiscard]] f64 oldest() const noexcept;

    /// Gives the difference between the level of the pulses and the correct level. It is 0 for a disc.
    [[nodiscard]] f64 level_error() const noexcept { return threshold_ + pulse_depth_ / 2.0; }

    /// Gives the length of a line now.
    [[nodiscard]] f64 line_length() const noexcept { return line_; }

private:
    /// A synchronisation pulse.
    struct Pulse {
        f64 start{0.0};
        f64 width{0.0};
    };

    /// The vertical pulses of a field.
    struct Vertical {
        f64 row_zero{0.0};  ///< The start of row 0.
        bool first{true};
    };

    /// Measures the level of the pulses of a tape and moves the threshold.
    void follow_level(const RfChunk& chunk);
    /// Adds the pulses of a chunk to pulses_.
    void find_pulses(const RfChunk& chunk);
    /// Gives the fields for which the pulses up to end_ are sufficient.
    void find_fields(bool last, std::vector<FieldPlan>& out);
    /// Examines the group of long pulses that starts at a pulse. It gives false when it is not the start of a field.
    [[nodiscard]] bool examine_vertical(usize index, Vertical& out) const;
    /// Finds the lines of a field.
    [[nodiscard]] FieldPlan track_lines(const Vertical& vertical, bool found);
    /// Finds the line pulse near a place after the heads of a tape changed. It gives false when there is none.
    /// @param expected  The expected place. It gets the place of the pulse.
    [[nodiscard]] bool find_jump(f64& expected) const;
    /// Tells if a pulse has the width of a line pulse.
    [[nodiscard]] bool is_line(const Pulse& pulse) const noexcept;
    /// Tells if a pulse can be the start of the vertical pulses.
    [[nodiscard]] bool starts_vertical(const Pulse& pulse) const noexcept;
    /// Tells if a pulse has the width of a long pulse.
    [[nodiscard]] bool is_broad(const Pulse& pulse) const noexcept;
    /// Gives the index of the first pulse at or after a time.
    [[nodiscard]] usize pulse_at(f64 time) const noexcept;

    FieldShape shape_;
    f64 rate_;
    f64 nominal_line_;
    bool tape_;
    f64 pulse_depth_;  // The size of a correct pulse.
    f64 threshold_;
    std::vector<f32> levels_;  // Some samples of the chunk.
    bool has_level_{false};
    f64 line_;  // The length of a line now.
    std::deque<Pulse> pulses_;
    f64 end_{0.0};          // The end of the signal so far.
    f64 open_start_{-1.0};  // The start of the pulse that is not complete, or -1.
    f32 last_value_{0.0F};
    bool has_expected_{false};
    Vertical expected_;  // The place of the next field, from the field before it.
    usize search_{0};    // The first pulse that can start the next field.
};

}  // namespace dc::analog::detail
