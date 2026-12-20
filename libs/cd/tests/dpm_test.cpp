// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/cd/dpm.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <random>
#include <set>
#include <vector>

namespace dc::cd {
namespace {

/// A disc that turns at a constant angular velocity under a head, with the spiral of a CD: sector s is at the
/// radius sqrt(r0² + s × a / π) and at turn (r − r0) / pitch. A read waits for a random command time, then for its
/// sector to pass the head, and ends with a small noise.
class SpinningDisc final : public DpmProbe {
public:
    /// Makes a disc with a pitch in mm, a time of one turn in seconds and a timing noise in seconds. The speed of the
    /// disc moves by drift turns over each minute; with a cache, a sector in one of the last 4 read-ahead segments of
    /// 64 sectors comes back at once.
    SpinningDisc(f64 pitch, f64 period, f64 noise, f64 drift = 0.0, bool cache = false)
        : pitch_(pitch), period_(period), drift_(drift), cache_(cache), noise_(0.0, noise) {}

    /// Gives the true turns of a sector from sector 0.
    [[nodiscard]] f64 turns(s32 lba) const {
        const f64 r = std::sqrt(r0_ * r0_ + (lba + 150.0) * area_ / std::numbers::pi);
        const f64 r_start = std::sqrt(r0_ * r0_ + 150.0 * area_ / std::numbers::pi);
        return (r - r_start) / pitch_;
    }

    /// Waits for the command time and for the sector, and gives the time.
    Result<f64> timed_read(s32 lba) override {
        reads.insert(lba);
        ++count;
        if (bad.contains(lba)) {
            now_ += period_ * 3;
            return fail(ErrorCode::io, "Medium error");
        }
        if (cache_) {
            for (const s32 seg : segments_) {
                if (lba >= seg && lba < seg + 64) {
                    now_ += 0.0001;
                    return now_;
                }
            }
            segments_.push_back(lba);
            if (segments_.size() > 4) {
                segments_.erase(segments_.begin());
            }
        }
        const f64 earliest = now_ + overhead_(rng_) * period_;
        const f64 phase = turns(lba) - std::floor(turns(lba)) + 0.37;
        // The first time at or after earliest where the disc is at the phase: R(t) = phase + n.
        const f64 target = std::ceil(spin(earliest) - phase) + phase;
        f64 when = earliest;
        for (int i = 0; i < 20; ++i) {
            const f64 rate =
                1.0 / period_ + drift_ * 2.0 * std::numbers::pi / 60.0 * std::cos(2.0 * std::numbers::pi * when / 60.0);
            when -= (spin(when) - target) / rate;
        }
        now_ = when + 0.0002;
        return now_ + noise_(rng_);
    }

    /// Gives the turns of the disc at a time.
    [[nodiscard]] f64 spin(f64 t) const { return t / period_ + drift_ * std::sin(2.0 * std::numbers::pi * t / 60.0); }

    std::set<s32> bad;    ///< Sectors that fail.
    std::set<s32> reads;  ///< Sectors that were read.
    usize count{0};       ///< Reads.

private:
    f64 r0_{25.0};
    f64 area_{std::numbers::pi * (58.0 * 58.0 - 25.0 * 25.0) / 333000.0};
    f64 pitch_;
    f64 period_;
    f64 drift_;
    bool cache_;
    std::vector<s32> segments_;
    f64 now_{100.0};
    std::mt19937 rng_{7};
    std::uniform_real_distribution<f64> overhead_{0.3, 2.7};
    std::normal_distribution<f64> noise_;
};

/// Interpolates the angle between the entries, goes on past the last entry, and finds the sector of an angle.
TEST(Dpm, InterpolatesTheAngles) {
    DpmData d{100, 10, {256, 768, 1280}};
    EXPECT_EQ(d.end(), 140);
    EXPECT_FALSE(d.turns(99));
    EXPECT_FALSE(d.turns(140));
    EXPECT_DOUBLE_EQ(*d.turns(100), 0.0);
    EXPECT_DOUBLE_EQ(*d.turns(105), 0.5);
    EXPECT_DOUBLE_EQ(*d.turns(110), 1.0);
    EXPECT_DOUBLE_EQ(*d.turns(115), 2.0);
    EXPECT_DOUBLE_EQ(*d.turns(135), 6.0);  // Past the last entry: the last interval.
    EXPECT_DOUBLE_EQ(*d.density(115), 0.2);
    EXPECT_DOUBLE_EQ(*d.lba_at(0.5), 105.0);
    EXPECT_DOUBLE_EQ(*d.lba_at(2.0), 115.0);
    EXPECT_DOUBLE_EQ(*d.lba_at(6.0), 135.0);
    EXPECT_FALSE(d.lba_at(-1.0));
}

/// Writes a DPM file next to an image and reads it again; a file that is not a DPM file fails.
TEST(Dpm, WritesAndReadsADpmFile) {
    const auto dir = std::filesystem::temp_directory_path() / "dc_dpm_test";
    std::filesystem::create_directories(dir);
    const auto file = dpm_file_for(dir / "disc.cue");
    EXPECT_EQ(file.filename(), "disc.dpm");
    DpmData d{0, 50, {}};
    for (u32 i = 0; i < 40; ++i) {
        d.entries.push_back(i * 1300);
    }
    ASSERT_TRUE(write_dpm_file(file, d).ok());
    auto back = read_dpm_file(file);
    ASSERT_TRUE(back.ok()) << back.error().message;
    EXPECT_EQ(back.value().start, 0);
    EXPECT_EQ(back.value().resolution, 50U);
    EXPECT_EQ(back.value().entries, d.entries);
    std::ofstream(file) << "something else\n";
    EXPECT_EQ(read_dpm_file(file).error().code, ErrorCode::parse);
    EXPECT_EQ(read_dpm_file(dir / "none.dpm").error().code, ErrorCode::not_found);
    std::filesystem::remove_all(dir);
}

/// Finds the period of a turn from gaps of different whole turns, and not a multiple of it.
TEST(Dpm, FindsTheRotationPeriod) {
    const f64 t = 0.0281;
    const std::vector<f64> gaps{3 * t + 0.0001, 4 * t - 0.0001, 5 * t, 3 * t, 7 * t + 0.00005};
    const auto period = find_rotation_period(gaps);
    ASSERT_TRUE(period);
    EXPECT_NEAR(*period, t, 1e-5);
    EXPECT_FALSE(find_rotation_period(std::vector<f64>{0.0005, 0.001}));
}

/// Measures the angles of a CD whose pitch is not the standard pitch: each entry is the true angle within a few
/// 1/256 turns, also after a bad sector, and the reads go from the end of the disc to the start.
TEST(Dpm, MeasuresTheAnglesOfASpinningDisc) {
    SpinningDisc disc(0.00152, 0.03, 0.00004);
    const s32 end = 60000;
    disc.bad.insert(30000);
    DpmSettings settings;
    settings.resolution = 300;
    settings.passes = 2;
    f64 last_progress = 0;
    auto m = measure_dpm(disc, 0, end, settings, [&](f64 p) { last_progress = p; });
    ASSERT_TRUE(m.ok()) << m.error().message;
    EXPECT_DOUBLE_EQ(last_progress, 1.0);
    EXPECT_NEAR(m.value().period, 0.03, 1e-5);
    EXPECT_LT(m.value().spread, 0.02);
    EXPECT_EQ(m.value().data.resolution, 300U);
    ASSERT_EQ(m.value().data.entries.size(), static_cast<usize>((end - 1) / 300));
    for (usize i = 0; i < m.value().data.entries.size(); ++i) {
        const auto lba = static_cast<s32>((i + 1) * 300);
        EXPECT_NEAR(m.value().data.entries[i] / kDpmStepsPerTurn, disc.turns(lba), 4.0 / kDpmStepsPerTurn) << lba;
    }
    EXPECT_NEAR(*m.value().data.turns(12345), disc.turns(12345), 0.05);
}

/// Measures a whole 74-minute CD with the default settings, a noisy drive (half a millisecond of 30 ms), a speed that
/// moves by 0.1 % and a read-ahead cache.
TEST(Dpm, MeasuresAWholeDiscWithNoise) {
    SpinningDisc disc(0.0016, 0.03, 0.0005, 0.3, true);
    auto m = measure_dpm(disc, 0, 333000, DpmSettings{});
    ASSERT_TRUE(m.ok()) << m.error().message;
    EXPECT_EQ(m.value().data.resolution, 166U);
    for (const s32 lba : {1000, 100000, 200000, 332000}) {
        EXPECT_NEAR(*m.value().data.turns(lba), disc.turns(lba), 0.05) << lba;
    }
}

/// Fails for a disc too short for two entries, and stops when cancel is set.
TEST(Dpm, RefusesShortDiscsAndStops) {
    SpinningDisc disc(0.0016, 0.03, 0.0);
    DpmSettings settings;
    settings.resolution = 100;
    EXPECT_EQ(measure_dpm(disc, 0, 150, settings).error().code, ErrorCode::invalid_argument);
    std::atomic<bool> cancel{true};
    EXPECT_EQ(measure_dpm(disc, 0, 5000, settings, {}, &cancel).error().code, ErrorCode::conflict);
}

}  // namespace
}  // namespace dc::cd
