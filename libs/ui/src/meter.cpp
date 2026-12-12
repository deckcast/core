// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/ui/meter.hpp>

#include <deckcast/base/types.hpp>

#include <algorithm>
#include <cmath>

namespace dc::ui {

namespace {

constexpr f32 kSegW = 12;       ///< Width of a meter column.
constexpr f32 kSegH = 4;        ///< Height of one segment.
constexpr f32 kSegGap = 2;      ///< Space between segments.
constexpr f32 kColGap = 3;      ///< Space between the two channels.
constexpr f32 kFloorDb = -120;  ///< The level that the meter shows for silence.
constexpr f32 kFallDbPerSec = 24;

/// Gives the top of each segment in dBFS, from the bottom segment up.
constexpr f32 segment_top_db(int i) noexcept {
    // Segment 0 starts at -48 dB. 14 green segments go to -12 dB, 4 amber to -3 dB, 2 red to 0 dB.
    if (i < 14) {
        return -48.0f + 36.0f * static_cast<f32>(i + 1) / 14.0f;
    }
    if (i < 18) {
        return -12.0f + 9.0f * static_cast<f32>(i - 13) / 4.0f;
    }
    return -3.0f + 3.0f * static_cast<f32>(i - 17) / 2.0f;
}

/// Gives the dBFS value of a linear peak.
f32 to_db(f32 linear) noexcept {
    return linear > 1e-6f ? 20.0f * std::log10(linear) : kFloorDb;
}

}  // namespace

// --- LevelMeter -------------------------------------------------------------------------

/// Makes a meter with one or two channels.
LevelMeter::LevelMeter(int channels, f32 height) : channels_(std::clamp(channels, 1, 2)), height_(height) {
    for (auto& p : peaks_) {
        p.store(0.0f, std::memory_order_relaxed);
    }
}

/// Writes the peak of a channel as a linear value. Safe on the audio thread.
void LevelMeter::set_peak(int channel, f32 linear) noexcept {
    if (channel < 0 || channel >= channels_) {
        return;
    }
    // Keep the highest peak until the UI thread reads it.
    auto& slot = peaks_[static_cast<usize>(channel)];
    f32 old = slot.load(std::memory_order_relaxed);
    while (linear > old && !slot.compare_exchange_weak(old, linear, std::memory_order_relaxed)) {
    }
}

/// Gives the level that the meter shows for a channel, in dBFS.
f32 LevelMeter::shown_db(int channel) const noexcept {
    return channel >= 0 && channel < channels_ ? shown_db_[static_cast<usize>(channel)] : kFloorDb;
}

/// Gives the number of lit segments for a level in dBFS.
int LevelMeter::lit_segments(f32 db) noexcept {
    int lit = 0;
    for (int i = 0; i < kSegments; ++i) {
        // A segment lights when the level is above the top of the segment below it.
        const f32 bottom = i == 0 ? -48.0f : segment_top_db(i - 1);
        if (db > bottom + 1e-4f) {
            lit = i + 1;
        }
    }
    return lit;
}

/// Gives the level of the first channel for screen readers.
std::string LevelMeter::accessible_value() const {
    const f32 db = shown_db_[0];
    return db <= -60 ? std::string("silent") : std::to_string(static_cast<int>(std::lround(db))) + " dB";
}

/// Gives 12 pixels for each channel with a 3-pixel gap, and the segment column height.
Size LevelMeter::measure_content(Context&, Size) {
    const f32 column = kSegments * kSegH + (kSegments - 1) * kSegGap;
    const auto n = static_cast<f32>(channels_);
    return {n * kSegW + (n - 1) * kColGap, height_ > 0 ? height_ : column};
}

/// Reads the peaks and lets the shown level fall.
bool LevelMeter::on_tick(Context& ctx) {
    const f64 now = ctx.now();
    const f32 dt = last_tick_ < 0 ? 0.0f : static_cast<f32>(std::max(0.0, now - last_tick_));
    last_tick_ = now;
    bool changed = false;
    for (int ch = 0; ch < channels_; ++ch) {
        const auto i = static_cast<usize>(ch);
        const f32 peak_db = to_db(peaks_[i].exchange(0.0f, std::memory_order_relaxed));
        const f32 fallen = std::max(kFloorDb, shown_db_[i] - kFallDbPerSec * dt);
        const f32 next = std::max(peak_db, fallen);
        if (lit_segments(next) != lit_segments(shown_db_[i])) {
            changed = true;
        }
        shown_db_[i] = next;
    }
    return changed;
}

/// Paints the segments.
void LevelMeter::paint(Painter& p, Context& ctx) const {
    const Palette& c = ctx.theme().colors;
    const Rect b = bounds();
    // The segments fill the height; at the default height each segment is 4 pixels.
    const f32 seg_h = (b.height - (kSegments - 1) * kSegGap) / kSegments;
    for (int ch = 0; ch < channels_; ++ch) {
        const f32 x = b.x + static_cast<f32>(ch) * (kSegW + kColGap);
        const int lit = lit_segments(shown_db_[static_cast<usize>(ch)]);
        for (int i = 0; i < kSegments; ++i) {
            const f32 y = b.bottom() - static_cast<f32>(i + 1) * seg_h - static_cast<f32>(i) * kSegGap;
            Color color = c.control;
            if (i < lit) {
                color = i < 14 ? c.meter_low : (i < 18 ? c.meter_mid : c.meter_high);
            }
            p.fill_rect({x, y, kSegW, seg_h}, color, 1);
        }
    }
}

// --- ProgressBar ------------------------------------------------------------------------

/// Makes a bar with a start progress from 0 to 1.
ProgressBar::ProgressBar(f32 progress) : progress_(std::clamp(progress, 0.0f, 1.0f)) {}

/// Sets the progress from 0 to 1.
void ProgressBar::set_progress(f32 progress) noexcept {
    progress_ = std::clamp(progress, 0.0f, 1.0f);
}

/// Gives the progress in percent for screen readers.
std::string ProgressBar::accessible_value() const {
    return std::to_string(static_cast<int>(std::lround(progress_ * 100.0f))) + "%";
}

/// Gives a height of 8 pixels.
Size ProgressBar::measure_content(Context&, Size available) {
    return {std::max(available.width, 40.0f), 8};
}

/// Paints the track and the fill.
void ProgressBar::paint(Painter& p, Context& ctx) const {
    const Palette& c = ctx.theme().colors;
    const Rect b = bounds();
    const f32 r = b.height / 2;
    p.fill_rect(b, c.control, r);
    if (progress_ > 0) {
        p.push_clip(b);
        p.fill_rect({b.x, b.y, b.width * progress_, b.height}, done_ ? c.meter_low : c.accent, r);
        p.pop_clip();
    }
}

}  // namespace dc::ui
