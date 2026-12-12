// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Displays of a level or a progress: the segmented level meter and the progress bar.

#include <array>
#include <atomic>
#include <string>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/widget.hpp>

namespace dc::ui {

/// A segmented peak meter with one or two channels.
/// The audio thread writes the peaks with set_peak, which is lock-free and does not allocate.
/// The UI thread reads them on each Root::tick, holds the highest value and lets it fall at 24 dB per second.
class LevelMeter : public Widget {
public:
    /// The number of segments.
    static constexpr int kSegments = 20;

    /// Makes a meter with one or two channels.
    explicit LevelMeter(int channels = 2, f32 height = 0);

    /// Writes the peak of a channel as a linear value (1.0 is full scale). Safe on the audio thread.
    void set_peak(int channel, f32 linear) noexcept;

    /// Gives the level that the meter shows for a channel, in dBFS.
    [[nodiscard]] f32 shown_db(int channel) const noexcept;

    /// Gives the number of lit segments for a level in dBFS.
    /// Segments 1 to 14 are below -12 dB, 15 to 18 are from -12 to -3 dB, and 19 and 20 are above -3 dB.
    [[nodiscard]] static int lit_segments(f32 db) noexcept;

    /// Gives the role for screen readers.
    [[nodiscard]] Role role() const noexcept override { return Role::meter; }
    /// Gives the level of the first channel, for example "-6 dB", for screen readers.
    [[nodiscard]] std::string accessible_value() const override;

protected:
    /// Gives 12 pixels for each channel with a 3-pixel gap, and the segment column height.
    Size measure_content(Context& ctx, Size available) override;
    /// Reads the peaks and lets the shown level fall. Returns true when the shown level changed.
    bool on_tick(Context& ctx) override;
    /// Paints the segments.
    void paint(Painter& painter, Context& ctx) const override;

private:
    int channels_;
    f32 height_;
    std::array<std::atomic<f32>, 2> peaks_{};
    std::array<f32, 2> shown_db_{-120.0f, -120.0f};
    f64 last_tick_{-1};
};

/// A thin bar that shows the progress of a job, such as a rip or a scan.
class ProgressBar : public Widget {
public:
    /// Makes a bar with a start progress from 0 to 1.
    explicit ProgressBar(f32 progress = 0);

    /// Sets the progress from 0 to 1.
    void set_progress(f32 progress) noexcept;
    /// Gives the progress.
    [[nodiscard]] f32 progress() const noexcept { return progress_; }
    /// Shows the bar in the meter green, for a job that completed with a good result.
    void set_done(bool done) noexcept { done_ = done; }

    /// Gives the role for screen readers.
    [[nodiscard]] Role role() const noexcept override { return Role::progress; }
    /// Gives the progress in percent for screen readers.
    [[nodiscard]] std::string accessible_value() const override;

protected:
    /// Gives a height of 8 pixels.
    Size measure_content(Context& ctx, Size available) override;
    /// Paints the track and the fill.
    void paint(Painter& painter, Context& ctx) const override;

private:
    f32 progress_;
    bool done_{false};
};

}  // namespace dc::ui
