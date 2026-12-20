// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/path.hpp>
#include <deckcast/cd/dpm.hpp>
#include <deckcast/cd/drive.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <numbers>
#include <string>
#include <utility>

namespace dc::cd {

namespace {

/// The shortest time of one turn that find_rotation_period() tries: 30 000 rpm.
constexpr f64 kShortestPeriod = 0.002;
/// The first line of a DPM file.
constexpr const char* kDpmMagic = "DeckCast DPM 1";

/// Gives x less the nearest whole number: a value from −0.5 to 0.5.
f64 wrap(f64 x) noexcept {
    return x - std::round(x);
}

/// Gives the part of x after its whole turns: a value from 0 to 1.
f64 frac(f64 x) noexcept {
    return x - std::floor(x);
}

/// Gives the mean of cos(2π g / T) over the gaps: 1 when each gap is a whole number of periods.
f64 period_score(std::span<const f64> gaps, f64 period) noexcept {
    f64 sum = 0;
    for (const f64 g : gaps) {
        sum += std::cos(2.0 * std::numbers::pi * g / period);
    }
    return sum / static_cast<f64>(gaps.size());
}

/// Gives the time of one turn from the period reads of a sector: each read is followed by reads of 4 to 6 other
/// sectors far from it, so the gaps are different whole numbers of turns. A gap under 2 ms came from the cache.
Result<f64> read_period(DpmProbe& probe, s32 sector, s32 first, s32 end, u32 reads) {
    std::vector<f64> gaps;
    std::optional<f64> last;
    const s32 span = std::max<s32>(end - first, 1);
    for (u32 i = 0; i < std::max<u32>(reads, 3); ++i) {
        auto t = probe.timed_read(sector);
        if (!t.ok()) {
            if (t.error().code != ErrorCode::io) {
                return t.error();
            }
            last.reset();
            continue;
        }
        if (last && t.value() - *last >= kShortestPeriod) {
            gaps.push_back(t.value() - *last);
        }
        // Reads far from the sector, a different count each time, so that the next gap has another whole number of
        // turns and the read of the sector does not come from the cache.
        for (u32 k = 0; k < 4 + i % 3; ++k) {
            const s32 far = first + static_cast<s32>((static_cast<s64>(span) * (1 + 2 * k + i % 2)) / 16);
            (void)probe.timed_read(std::min(far, end - 1));
        }
        auto again = probe.timed_read(sector);
        if (!again.ok()) {
            last.reset();
            continue;
        }
        if (again.value() - t.value() >= kShortestPeriod) {
            gaps.push_back(again.value() - t.value());
        }
        last = again.value();
    }
    if (gaps.size() < 2) {
        return fail(ErrorCode::io, "The drive did not read the sector often enough to find the speed of the disc");
    }
    const auto period = find_rotation_period(gaps);
    if (!period) {
        return fail(ErrorCode::io, "The read times do not show the turns of the disc. Set the drive to CAV.");
    }
    return *period;
}

}  // namespace

/// Gives the sector of the entry after the last entry.
s32 DpmData::end() const noexcept {
    return start + static_cast<s32>((entries.size() + 1) * resolution);
}

/// Finds the interval of the sector and interpolates the angle between its entries: the first interval starts at
/// angle 0, and the sectors after the last entry use the last interval.
std::optional<f64> DpmData::turns(s32 lba) const noexcept {
    if (empty() || lba < start || lba >= end()) {
        return std::nullopt;
    }
    const auto rel = static_cast<u64>(lba - start);
    const usize i = rel / resolution;
    const usize n = entries.size();
    f64 base = 0;
    f64 step = 0;
    if (i == 0) {
        step = entries[0];
    } else if (i == n) {
        base = entries[n - 1];
        step = n >= 2 ? static_cast<f64>(entries[n - 1]) - entries[n - 2] : entries[0];
    } else {
        base = entries[i - 1];
        step = static_cast<f64>(entries[i]) - entries[i - 1];
    }
    const f64 within = static_cast<f64>(rel - i * resolution) / resolution;
    return (base + within * step) / kDpmStepsPerTurn;
}

/// Gives the change of the angle in the interval of the sector, for one sector.
std::optional<f64> DpmData::density(s32 lba) const noexcept {
    const auto a = turns(lba);
    if (!a) {
        return std::nullopt;
    }
    const auto rel = static_cast<u64>(lba - start);
    const usize i = rel / resolution;
    const usize n = entries.size();
    const f64 step = i == 0   ? entries[0]
                     : i == n ? (n >= 2 ? static_cast<f64>(entries[n - 1]) - entries[n - 2] : entries[0])
                              : static_cast<f64>(entries[i]) - entries[i - 1];
    return step / kDpmStepsPerTurn / resolution;
}

/// Finds the first entry at or past the angle, then the sector between it and the entry before.
std::optional<f64> DpmData::lba_at(f64 turns) const noexcept {
    if (empty() || turns < 0) {
        return std::nullopt;
    }
    const f64 steps = turns * kDpmStepsPerTurn;
    const auto it =
        std::lower_bound(entries.begin(), entries.end(), steps, [](u32 e, f64 v) { return static_cast<f64>(e) < v; });
    const usize n = entries.size();
    usize i = static_cast<usize>(it - entries.begin());
    f64 base = 0;
    f64 top = 0;
    if (i == n) {
        // Past the last entry: go on with the last interval.
        base = entries[n - 1];
        top = n >= 2 ? 2.0 * entries[n - 1] - entries[n - 2] : 2.0 * entries[0];
    } else {
        base = i == 0 ? 0.0 : entries[i - 1];
        top = entries[i];
    }
    const f64 part = top > base ? (steps - base) / (top - base) : 0.0;
    return static_cast<f64>(start) + (static_cast<f64>(i) + part) * resolution;
}

/// Writes the header lines, then 16 entries on each line.
Result<void> write_dpm_file(const std::filesystem::path& file, const DpmData& data) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (!out) {
        return fail(ErrorCode::io, "Cannot write " + path_to_utf8(file));
    }
    out << kDpmMagic << "\nstart " << data.start << "\nresolution " << data.resolution << "\nentries "
        << data.entries.size() << '\n';
    for (usize i = 0; i < data.entries.size(); ++i) {
        out << data.entries[i] << ((i % 16 == 15 || i + 1 == data.entries.size()) ? '\n' : ' ');
    }
    if (!out) {
        return fail(ErrorCode::io, "Cannot write " + path_to_utf8(file));
    }
    return {};
}

/// Reads the header lines and the entries, and checks that the entries grow.
Result<DpmData> read_dpm_file(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::not_found, "Cannot open " + path_to_utf8(file));
    }
    std::string magic;
    std::getline(in, magic);
    if (!magic.empty() && magic.back() == '\r') {
        magic.pop_back();
    }
    const auto bad = [&file] { return fail(ErrorCode::parse, path_to_utf8(file) + " is not a DPM file"); };
    if (magic != kDpmMagic) {
        return bad();
    }
    DpmData data;
    std::string key;
    usize count = 0;
    if (!(in >> key >> data.start) || key != "start" || !(in >> key >> data.resolution) || key != "resolution" ||
        !(in >> key >> count) || key != "entries" || data.resolution == 0 || count > (usize{1} << 26)) {
        return bad();
    }
    data.entries.resize(count);
    for (usize i = 0; i < count; ++i) {
        if (!(in >> data.entries[i]) || (i > 0 && data.entries[i] < data.entries[i - 1])) {
            return bad();
        }
    }
    return data;
}

/// Replaces the extension of the image with ".dpm".
std::filesystem::path dpm_file_for(const std::filesystem::path& image) {
    auto file = image;
    file.replace_extension(".dpm");
    return file;
}

/// Reads one sector and takes the steady clock after the read.
Result<f64> DriveDpmProbe::timed_read(s32 lba) {
    buffer_.resize(raw_ ? sector_bytes : 2048);
    auto r = raw_ ? drive_.read_raw(lba, 1, SubchannelMode::none, buffer_) : drive_.read_data(lba, 1, buffer_);
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    if (!r.ok()) {
        return r.error();
    }
    return std::chrono::duration<f64>(now).count();
}

/// Tries the periods from the shortest gap down to 2 ms, each a small step from the last, and keeps the longest
/// period whose score is near the best score. Then fits the period to the whole turns of each gap.
std::optional<f64> find_rotation_period(std::span<const f64> gaps) {
    if (gaps.empty()) {
        return std::nullopt;
    }
    const f64 shortest = *std::min_element(gaps.begin(), gaps.end());
    const f64 longest = *std::max_element(gaps.begin(), gaps.end());
    if (shortest < kShortestPeriod) {
        return std::nullopt;
    }
    std::vector<std::pair<f64, f64>> tried;
    f64 best = -1.0;
    for (f64 t = shortest * 1.02; t >= kShortestPeriod;) {
        const f64 score = period_score(gaps, t);
        tried.emplace_back(t, score);
        best = std::max(best, score);
        // The peak of a period is about t / (4 × turns of the longest gap) wide.
        t -= t / (40.0 * std::max(1.0, longest / t));
    }
    if (best < 0.8) {
        return std::nullopt;
    }
    f64 period = 0;
    for (const auto& [t, score] : tried) {
        if (score >= best - 0.05) {
            period = t;  // The longest period comes first.
            break;
        }
    }
    f64 gk = 0;
    f64 kk = 0;
    for (const f64 g : gaps) {
        const f64 k = std::max(1.0, std::round(g / period));
        gk += g * k;
        kk += k * k;
    }
    return gk / kk;
}

/// Picks the points (the first sector, sectors 1, 2, 4 ... from it, then each entry sector) and an anchor (the last
/// point). Each pass finds the period, then reads the points from the last to the first, and reads the anchor again
/// after each anchor_every points. The anchor reads fix the turns of the disc over time: between two anchor reads the
/// disc turns a whole number of times at a speed that is nearly the same, so the time of each read gives the angle of
/// its point from the anchor, without a sum of small errors. The whole turns from the first point to each point come
/// from the density of the points before it.
Result<DpmMeasurement> measure_dpm(DpmProbe& probe, s32 first, s32 end, const DpmSettings& settings,
                                   const std::function<void(f64)>& progress, const std::atomic<bool>* cancel) {
    constexpr usize kAnchorEvery = 32;
    const s32 sectors = end - first;
    const u32 resolution =
        settings.resolution != 0
            ? settings.resolution
            : std::max<u32>(1, static_cast<u32>(sectors / static_cast<s32>(std::max<u32>(settings.samples, 2))));
    const s32 entries = sectors > 0 ? (sectors - 1) / static_cast<s32>(resolution) : 0;
    if (entries < 2) {
        return fail(ErrorCode::invalid_argument, "The disc is too short for two DPM entries");
    }
    std::vector<s32> points{first};
    for (u32 step = 1; step < resolution; step *= 2) {
        points.push_back(first + static_cast<s32>(step));
    }
    const usize first_entry = points.size();
    for (s32 i = 1; i <= entries; ++i) {
        points.push_back(first + i * static_cast<s32>(resolution));
    }
    const usize top = points.size() - 1;
    const s32 anchor = points[top];

    const u32 passes = std::max<u32>(settings.passes, 1);
    const f64 total = static_cast<f64>(passes) * static_cast<f64>(points.size());
    f64 done = 0;
    std::vector<std::vector<f64>> angles(points.size());  // The angle of each point from the anchor, in each pass.
    f64 period_sum = 0;
    for (u32 pass = 0; pass < passes; ++pass) {
        auto period = read_period(probe, anchor, first, end, settings.period_reads);
        if (!period.ok()) {
            return period.error();
        }
        f64 t_period = period.value();
        // The reads of the pass and the reads of the anchor, in order.
        std::vector<std::pair<usize, f64>> reads;
        std::vector<f64> anchor_times;
        const auto read_anchor = [&](usize below) -> Result<void> {
            // Reads points far above the last point first, so that the anchor is not in the cache: those points were
            // read long ago (not in the cache either), and their read-ahead holds no point to come.
            for (const usize quarter : {usize{1}, usize{2}, usize{3}}) {
                (void)probe.timed_read(points[std::min(top, below + (top - below) * quarter / 4 + 1)]);
            }
            auto t = probe.timed_read(anchor);
            if (!t.ok()) {
                return t.ok() || t.error().code == ErrorCode::io ? Result<void>{} : Result<void>{t.error()};
            }
            anchor_times.push_back(t.value());
            return {};
        };
        if (auto r = read_anchor(top); !r.ok()) {
            return r.error();
        }
        for (usize j = top + 1; j-- > 0;) {
            if (cancel != nullptr && cancel->load()) {
                return fail(ErrorCode::conflict, "The DPM measure was stopped");
            }
            auto t = probe.timed_read(points[j]);
            done += 1;
            if (progress) {
                progress(done / total);
            }
            if (t.ok()) {
                reads.emplace_back(j, t.value());
            } else if (t.error().code != ErrorCode::io) {
                return t.error();
            }
            if ((top - j) % kAnchorEvery == kAnchorEvery - 1 || j == 0) {
                if (auto r = read_anchor(j); !r.ok()) {
                    return r.error();
                }
            }
        }
        // The turns of the disc at each anchor read: a whole number of turns from the last one. An anchor read
        // that is not near a whole number of turns came from the cache, and is left out.
        std::vector<std::pair<f64, f64>> spins{{anchor_times.front(), 0.0}};  // (time, turns)
        for (usize i = 1; i < anchor_times.size(); ++i) {
            const f64 gap = anchor_times[i] - spins.back().first;
            const f64 k = std::round(gap / t_period);
            if (k < 1 || std::abs(gap / t_period - k) > 0.2) {
                continue;
            }
            t_period = gap / k;
            spins.emplace_back(anchor_times[i], spins.back().second + k);
        }
        period_sum += t_period;
        if (spins.size() < 2) {
            return fail(ErrorCode::io, "The anchor reads do not show the turns of the disc. Set the drive to CAV.");
        }
        // The angle of each point read between two anchor reads: the turns of the disc at its time.
        usize s = 0;
        for (const auto& [j, t] : reads) {
            while (s + 2 < spins.size() && spins[s + 1].first < t) {
                ++s;
            }
            const auto& [t0, k0] = spins[s];
            const auto& [t1, k1] = spins[s + 1];
            if (t < t0 || t > t1) {
                continue;
            }
            angles[j].push_back(frac(k0 + (t - t0) / (t1 - t0) * (k1 - k0)));
        }
    }

    // The mean angle of each point, then the whole turns from the first point.
    std::vector<std::optional<f64>> mean(points.size());
    f64 spread = 0;
    usize spread_count = 0;
    for (usize k = 0; k < points.size(); ++k) {
        if (angles[k].empty()) {
            continue;
        }
        f64 sum = 0;
        for (const f64 a : angles[k]) {
            sum += wrap(a - angles[k].front());
        }
        const f64 m = frac(angles[k].front() + sum / static_cast<f64>(angles[k].size()));
        mean[k] = m;
        if (angles[k].size() > 1) {
            for (const f64 a : angles[k]) {
                spread += std::abs(wrap(a - m));
                ++spread_count;
            }
        }
    }
    if (!mean[0]) {
        return fail(ErrorCode::io, "The drive did not read the first sector");
    }
    std::vector<f64> turns(points.size(), 0.0);
    turns[0] = *mean[0];
    for (usize k = 1; k < points.size(); ++k) {
        // The density at the last point: from the interval before it, moved on by the change of the interval before
        // that one.
        f64 density = 0;
        if (k >= 2) {
            const f64 d1 = (turns[k - 1] - turns[k - 2]) / (points[k - 1] - points[k - 2]);
            density = d1;
            if (k >= 3) {
                const f64 d0 = (turns[k - 2] - turns[k - 3]) / (points[k - 2] - points[k - 3]);
                const f64 m1 = (points[k - 1] + points[k - 2]) / 2.0;
                const f64 m0 = (points[k - 2] + points[k - 3]) / 2.0;
                const f64 at = (points[k] + points[k - 1]) / 2.0;
                density = d1 + (d1 - d0) * (at - m1) / (m1 - m0);
            }
        }
        const f64 predicted = turns[k - 1] + density * (points[k] - points[k - 1]);
        turns[k] = mean[k] ? predicted + wrap(*mean[k] - frac(predicted)) : predicted;
    }

    DpmMeasurement m;
    m.period = period_sum / passes;
    m.spread = spread_count > 0 ? spread / static_cast<f64>(spread_count) : 0.0;
    m.data.start = first;
    m.data.resolution = resolution;
    m.data.entries.reserve(points.size() - first_entry);
    u32 previous = 0;
    for (usize k = first_entry; k < points.size(); ++k) {
        const auto e = static_cast<u32>(std::max(0.0, std::round((turns[k] - turns[0]) * kDpmStepsPerTurn)));
        previous = std::max(previous, e);
        m.data.entries.push_back(previous);
    }
    return m;
}

}  // namespace dc::cd
