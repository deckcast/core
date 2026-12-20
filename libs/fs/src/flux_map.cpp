// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/flux_map.hpp>

#include <algorithm>
#include <cmath>
#include <map>

namespace dc::fs {
namespace {

/// The bytes of an ISO/IBM sector on the track besides its data: the sync and the ID field, gap 2, the sync and the
/// mark of the data field, and the CRC.
constexpr u32 kMfmSectorOverhead = 62;

/// Gives the part of a rotation from a cell of the track: the remainder of cell / rotation.
f32 angle_of(usize cell, f64 rotation) noexcept {
    const f64 turns = static_cast<f64>(cell) / rotation;
    return static_cast<f32>(turns - std::floor(turns));
}

/// Gives the distance of two angles on the circle, 0 to 0.5.
f32 circle_distance(f32 a, f32 b) noexcept {
    const f32 d = std::fabs(a - b);
    return std::min(d, 1.0f - d);
}

/// The facts of an ISO/IBM sector that the generic side map reads.
struct MfmTraits {
    /// Gives the sector number.
    static u32 number(const HfeSector& s) noexcept { return s.sector; }
    /// Gives the cylinder of the ID.
    static u32 cylinder(const HfeSector& s) noexcept { return s.cylinder; }
    /// Tells if the ID CRC is good.
    static bool header_ok(const HfeSector& s) noexcept { return s.header_ok; }
    /// Tells if the data CRC is good.
    static bool data_ok(const HfeSector& s) noexcept { return s.data_ok; }
    /// Tells if the data has the deleted data mark.
    static bool deleted(const HfeSector& s) noexcept { return s.deleted; }
    /// Gives the cells of the sector on the track.
    static f64 cells(const HfeSector& s) noexcept { return static_cast<f64>(s.size + kMfmSectorOverhead) * 16.0; }
};

/// The facts of an Amiga sector that the generic side map reads.
struct AmigaTraits {
    /// Gives the sector number.
    static u32 number(const AmigaSector& s) noexcept { return s.sector; }
    /// Gives the cylinder of the header: the track number is cylinder × 2 + head.
    static u32 cylinder(const AmigaSector& s) noexcept { return s.track / 2; }
    /// Tells if the header checksum is good.
    static bool header_ok(const AmigaSector& s) noexcept { return s.header_ok; }
    /// Tells if the data checksum is good.
    static bool data_ok(const AmigaSector& s) noexcept { return s.data_ok; }
    /// Amiga sectors have no deleted data mark.
    static bool deleted(const AmigaSector&) noexcept { return false; }
    /// Gives the cells of the sector on the track.
    static f64 cells(const AmigaSector&) noexcept { return static_cast<f64>(kAmigaSectorTrackBytes) * 16.0; }
};

/// Makes the map of a side for any kind of sector. Sectors with a good ID collect into one spot for each number;
/// a sector with a bad ID joins the spot at its angle, else it gets a bad_header spot. Numbers of the range that
/// were not found get an estimated angle from a placed neighbour, one sector pitch for each number between them.
template <class Traits, class Sector>
FluxSideMap map_side(const FluxTrack& track, const FluxSideFacts& facts, std::span<const Sector> sectors) {
    FluxSideMap map;
    map.cylinder = facts.cylinder;
    map.head = facts.head;
    map.rpm = flux_rpm(track);
    map.revolutions = track.index.size() > 1 ? static_cast<u32>(track.index.size() - 1) : 0;
    map.unformatted = sectors.empty();
    add_flux_histogram(track, map.histogram);

    const f64 rotation = rotation_cells(track, facts.cell_us);
    std::map<u32, FluxSectorSpot> by_number;
    std::vector<FluxSectorSpot> unnamed;
    for (const auto& s : sectors) {
        const f32 angle = angle_of(s.cell, rotation);
        const auto span = static_cast<f32>(std::min(Traits::cells(s) / rotation, 1.0));
        const u32 n = Traits::number(s);
        if (Traits::header_ok(s) && n >= facts.first_sector && n <= facts.last_sector) {
            auto [it, fresh] = by_number.try_emplace(n);
            FluxSectorSpot& spot = it->second;
            if (fresh) {
                spot.sector = n;
                spot.cylinder = Traits::cylinder(s);
                spot.angle = angle;
                spot.span = span;
                spot.placed = true;
            }
            spot.reads = static_cast<u16>(std::min<u32>(spot.reads + 1U, 0xFFFFU));
            if (Traits::data_ok(s)) {
                spot.good_reads = static_cast<u16>(std::min<u32>(spot.good_reads + 1U, 0xFFFFU));
            }
            spot.deleted = spot.deleted || Traits::deleted(s);
            continue;
        }
        if (Traits::header_ok(s)) {
            continue;  // A good ID out of the range of the disk: not a sector of this format.
        }
        // A bad ID: count it on the spot at its angle, or keep it as an unnamed spot.
        const auto near = [&](const FluxSectorSpot& spot) { return circle_distance(spot.angle, angle) < span / 2; };
        bool joined = false;
        for (auto& [_, spot] : by_number) {
            if (near(spot)) {
                spot.reads = static_cast<u16>(std::min<u32>(spot.reads + 1U, 0xFFFFU));
                joined = true;
                break;
            }
        }
        for (auto& spot : unnamed) {
            if (!joined && near(spot)) {
                spot.reads = static_cast<u16>(std::min<u32>(spot.reads + 1U, 0xFFFFU));
                joined = true;
            }
        }
        if (!joined) {
            FluxSectorSpot spot;
            spot.sector = n;
            spot.cylinder = Traits::cylinder(s);
            spot.angle = angle;
            spot.span = span;
            spot.state = FluxSectorState::bad_header;
            spot.placed = true;
            spot.reads = 1;
            unnamed.push_back(spot);
        }
    }
    // A bad ID spot that lies on a named spot found later is a bad read of that sector.
    std::erase_if(unnamed, [&](const FluxSectorSpot& u) {
        for (auto& [_, spot] : by_number) {
            if (circle_distance(spot.angle, u.angle) < spot.span / 2) {
                spot.reads = static_cast<u16>(std::min<u32>(spot.reads + u.reads, 0xFFFFU));
                return true;
            }
        }
        return false;
    });

    const u32 count = facts.last_sector >= facts.first_sector ? facts.last_sector - facts.first_sector + 1 : 0;
    const f32 pitch = count == 0 ? 0.0f : 1.0f / static_cast<f32>(count);
    for (auto& [_, spot] : by_number) {
        spot.state = spot.good_reads > 0 ? FluxSectorState::good : FluxSectorState::bad_data;
    }
    if (!map.unformatted) {
        for (u32 n = facts.first_sector; n <= facts.last_sector && count > 0; ++n) {
            if (by_number.count(n) != 0) {
                continue;
            }
            FluxSectorSpot spot;
            spot.sector = n;
            spot.cylinder = facts.cylinder;
            spot.span = pitch;
            spot.angle = static_cast<f32>(n - facts.first_sector) * pitch;
            // Estimate the angle from the placed sector with the nearest number.
            const FluxSectorSpot* best = nullptr;
            for (const auto& [m, placed] : by_number) {
                if (placed.placed && (best == nullptr || std::abs(static_cast<s64>(m) - static_cast<s64>(n)) <
                                                             std::abs(static_cast<s64>(best->sector) - static_cast<s64>(n)))) {
                    best = &placed;
                }
            }
            if (best != nullptr) {
                const f32 a = best->angle + static_cast<f32>(static_cast<s64>(n) - static_cast<s64>(best->sector)) * pitch;
                spot.angle = a - std::floor(a);
                spot.span = best->span;
            }
            by_number.emplace(n, spot);
        }
    }
    map.sectors.reserve(by_number.size() + unnamed.size());
    for (auto& [_, spot] : by_number) {
        map.sectors.push_back(spot);
    }
    map.sectors.insert(map.sectors.end(), unnamed.begin(), unnamed.end());
    std::sort(map.sectors.begin(), map.sectors.end(),
              [](const FluxSectorSpot& a, const FluxSectorSpot& b) { return a.angle < b.angle; });
    return map;
}

}  // namespace

/// Gives the text of each state.
const char* to_string(FluxSectorState state) noexcept {
    switch (state) {
        case FluxSectorState::good: return "good";
        case FluxSectorState::bad_data: return "bad data CRC";
        case FluxSectorState::bad_header: return "bad ID CRC";
        case FluxSectorState::missing: return "not found";
    }
    return "not found";
}

/// Counts the spots of all sides with the state.
usize FluxMap::count(FluxSectorState state) const noexcept {
    usize n = 0;
    for (const auto& side : sides) {
        n += static_cast<usize>(std::count_if(side.sectors.begin(), side.sectors.end(),
                                              [state](const FluxSectorSpot& s) { return s.state == state; }));
    }
    return n;
}

/// Converts each interval to microseconds with one multiply and adds it to its bin.
void add_flux_histogram(const FluxTrack& track, std::span<u32, kFluxHistogramBins> bins) noexcept {
    if (track.sample_freq == 0) {
        return;
    }
    // bin = interval / sample_freq × 1e6 / bin_us, rounded to the nearest bin, done as one multiply per interval.
    const f64 scale = 1e6 / (static_cast<f64>(track.sample_freq) * f64{kFluxHistogramBinUs});
    constexpr f64 last = static_cast<f64>(kFluxHistogramBins - 1);
    for (const u32 interval : track.flux) {
        const f64 bin = std::min(static_cast<f64>(interval) * scale + 0.5, last);
        ++bins[static_cast<usize>(bin)];
    }
}

/// Gives 60 s divided by the time of the first full revolution.
f32 flux_rpm(const FluxTrack& track) noexcept {
    if (track.index.size() < 2 || track.index[1] == 0 || track.sample_freq == 0) {
        return 0.0f;
    }
    return static_cast<f32>(60.0 * static_cast<f64>(track.sample_freq) / static_cast<f64>(track.index[1]));
}

/// Gives the ticks of the first revolution in cells, else 0.2 s (300 rpm) in cells.
f64 rotation_cells(const FluxTrack& track, f64 cell_us) noexcept {
    if (cell_us <= 0) {
        return 1.0;
    }
    if (track.index.size() >= 2 && track.index[1] != 0 && track.sample_freq != 0) {
        return static_cast<f64>(track.index[1]) * 1e6 / (static_cast<f64>(track.sample_freq) * cell_us);
    }
    return 200000.0 / cell_us;
}

/// Maps the side with the ISO/IBM traits.
FluxSideMap map_mfm_side(const FluxTrack& track, const FluxSideFacts& facts, std::span<const HfeSector> sectors) {
    return map_side<MfmTraits>(track, facts, sectors);
}

/// Maps the side with the Amiga traits.
FluxSideMap map_amiga_side(const FluxTrack& track, const FluxSideFacts& facts,
                           std::span<const AmigaSector> sectors) {
    return map_side<AmigaTraits>(track, facts, sectors);
}

}  // namespace dc::fs
