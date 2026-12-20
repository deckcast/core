// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "flux_sides.hpp"

#include <deckcast/base/cancel.hpp>
#include <deckcast/fs/amiga_track.hpp>
#include <deckcast/fs/flux_map.hpp>
#include <deckcast/fs/hfe.hpp>

#include <algorithm>
#include <map>
#include <string>
#include <tuple>

namespace dc::fs::detail {
namespace {

/// Decodes the MFM sectors of the flux of a side with a cell width.
std::vector<HfeSector> decode_flux(const FluxTrack& flux, double cell_us) {
    return decode_mfm_track(flux_to_cells(flux, cell_us, 0).bits);
}

/// Decodes the MFM sectors of a side with a cell width.
Result<std::vector<HfeSector>> decode_side(const FluxSide& side, double cell_us) {
    auto flux = side.load();
    if (!flux.ok()) {
        return flux.error();
    }
    return decode_flux(flux.value(), cell_us);
}

/// Counts the sectors with good CRCs.
usize count_good(const std::vector<HfeSector>& sectors) {
    return static_cast<usize>(
        std::count_if(sectors.begin(), sectors.end(), [](const HfeSector& s) { return s.header_ok && s.data_ok; }));
}

/// Decodes the Amiga sectors of the flux of a side with a cell width.
std::vector<AmigaSector> decode_amiga_flux(const FluxTrack& flux, double cell_us) {
    const auto cells = flux_to_cells(flux, cell_us, 0);
    return decode_amiga_mfm_track(cells.bits, cells.count);
}

/// Decodes the Amiga sectors of a side with a cell width.
Result<std::vector<AmigaSector>> decode_amiga_side(const FluxSide& side, double cell_us) {
    auto flux = side.load();
    if (!flux.ok()) {
        return flux.error();
    }
    return decode_amiga_flux(flux.value(), cell_us);
}

/// Counts the Amiga sectors with good checksums.
usize count_good_amiga(const std::vector<AmigaSector>& sectors) {
    return static_cast<usize>(
        std::count_if(sectors.begin(), sectors.end(), [](const AmigaSector& s) { return s.header_ok && s.data_ok; }));
}

/// Reads the sides as Amiga tracks: it finds the cell width on the first side, and puts each good sector at the
/// place of the track number of its header. The image has 11 or 22 sectors of 512 bytes on each side (an ADF image).
/// It fails with unsupported when the first side has no Amiga sectors.
Result<FloppyReport> read_amiga_sides(std::span<const FluxSide> sides, const char* what,
                                      const std::atomic<bool>* cancel) {
    double cell_us = 0;
    std::vector<AmigaSector> first;
    for (const double c : {2.0, 1.0}) {
        auto sectors = decode_amiga_side(sides.front(), c);
        if (!sectors.ok()) {
            return sectors.error();
        }
        if (count_good_amiga(sectors.value()) > count_good_amiga(first)) {
            first = std::move(sectors).value();
            cell_us = c;
        }
    }
    if (count_good_amiga(first) == 0) {
        return fail(ErrorCode::unsupported,
                    std::string("The first track of the ") + what + " has no MFM sectors (PC or Amiga)");
    }
    const u32 per_track = cell_us < 1.5 ? 22 : 11;
    std::map<std::pair<u32, u32>, std::vector<u8>> good;  // By track number and sector.
    std::map<std::pair<u32, u32>, std::string> bad;
    u32 tracks = 0;
    FluxMap map;
    map.amiga = true;
    map.cell_us = static_cast<f32>(cell_us);
    map.first_sector = 0;
    map.sectors_per_side = per_track;
    map.sides.reserve(sides.size());
    for (const auto& side : sides) {
        if (is_cancelled(cancel)) {
            return fail(ErrorCode::conflict, "The floppy job was stopped");
        }
        auto flux = side.load();
        if (!flux.ok()) {
            return flux.error();
        }
        auto sectors = decode_amiga_flux(flux.value(), cell_us);
        map.sides.push_back(
            map_amiga_side(flux.value(), {side.cylinder, side.head, cell_us, 0, per_track - 1}, sectors));
        for (auto& s : sectors) {
            // The head of the drive gives the side; the header gives the cylinder.
            if (!s.header_ok || s.sector >= per_track || s.track / 2 >= 100) {
                continue;
            }
            const u32 track = (s.track / 2) * 2 + side.head;
            const auto key = std::make_pair(track, s.sector);
            if (s.data_ok) {
                tracks = std::max(tracks, track + 1);
                good.try_emplace(key, std::move(s.data));
                bad.erase(key);
            } else if (good.count(key) == 0) {
                bad[key] = "bad data checksum";
            }
        }
    }
    tracks += tracks % 2;
    FloppyReport report;
    report.flux = std::move(map);
    const usize track_bytes = usize{per_track} * 512;
    report.image.assign(track_bytes * tracks, 0);
    for (u32 t = 0; t < tracks; ++t) {
        for (u32 n = 0; n < per_track; ++n) {
            const auto found = good.find({t, n});
            if (found != good.end()) {
                std::copy(found->second.begin(), found->second.end(),
                          report.image.begin() + static_cast<std::ptrdiff_t>(t * track_bytes + usize{n} * 512));
                continue;
            }
            const auto why = bad.find({t, n});
            report.bad.push_back({t / 2, t % 2, n, why == bad.end() ? "not found" : why->second});
        }
    }
    return report;
}

}  // namespace

/// Tries the three cell widths on the first side, then decodes each side once with the best width.
Result<FloppyReport> read_flux_sides(std::span<const FluxSide> sides, const char* what,
                                     const std::atomic<bool>* cancel) {
    if (sides.empty()) {
        return fail(ErrorCode::not_found, std::string("The ") + what + " has no tracks");
    }
    double cell_us = 0;
    std::vector<HfeSector> first;
    for (const double c : {2.0, 1.0, 0.5}) {
        auto sectors = decode_side(sides.front(), c);
        if (!sectors.ok()) {
            return sectors.error();
        }
        if (count_good(sectors.value()) > count_good(first)) {
            first = std::move(sectors).value();
            cell_us = c;
        }
    }
    if (count_good(first) == 0) {
        return read_amiga_sides(sides, what, cancel);
    }
    std::map<u32, u32> sizes;
    u32 low = ~0U;
    u32 high = 0;
    for (const auto& s : first) {
        if (s.header_ok && s.data_ok) {
            ++sizes[s.size];
            low = std::min(low, s.sector);
            high = std::max(high, s.sector);
        }
    }
    const u32 sector_bytes = std::max_element(sizes.begin(), sizes.end(), [](const auto& a, const auto& b) {
                                 return a.second < b.second;
                             })->first;
    const u32 per_track = high - low + 1;

    // Decode every side once and keep the sectors by the cylinder of their IDs.
    std::map<std::tuple<u32, u32, u32>, std::vector<u8>> good;
    std::map<std::tuple<u32, u32, u32>, std::string> bad;
    u32 cylinders = 0;
    u32 heads = 1;
    FluxMap map;
    map.cell_us = static_cast<f32>(cell_us);
    map.first_sector = low;
    map.sectors_per_side = per_track;
    map.sides.reserve(sides.size());
    for (const auto& side : sides) {
        if (is_cancelled(cancel)) {
            return fail(ErrorCode::conflict, "The floppy job was stopped");
        }
        auto flux = side.load();
        if (!flux.ok()) {
            return flux.error();
        }
        auto sectors = decode_flux(flux.value(), cell_us);
        map.sides.push_back(map_mfm_side(flux.value(), {side.cylinder, side.head, cell_us, low, high}, sectors));
        for (auto& s : sectors) {
            if (!s.header_ok || s.size != sector_bytes || s.sector < low || s.sector > high || s.cylinder >= 100) {
                continue;
            }
            const auto key = std::make_tuple(s.cylinder, side.head, s.sector);
            if (s.data_ok) {
                cylinders = std::max(cylinders, s.cylinder + 1);
                heads = std::max(heads, side.head + 1);
                good.try_emplace(key, std::move(s.data));
                bad.erase(key);
            } else if (good.count(key) == 0) {
                bad[key] = "bad data CRC";
            }
        }
    }
    FloppyReport report;
    report.flux = std::move(map);
    const usize track_bytes = usize{per_track} * sector_bytes;
    report.image.assign(track_bytes * cylinders * heads, 0);
    for (u32 c = 0; c < cylinders; ++c) {
        for (u32 h = 0; h < heads; ++h) {
            for (u32 n = low; n <= high; ++n) {
                const auto key = std::make_tuple(c, h, n);
                const auto found = good.find(key);
                if (found != good.end()) {
                    std::copy(found->second.begin(), found->second.end(),
                              report.image.begin() + static_cast<std::ptrdiff_t>((usize{c} * heads + h) * track_bytes +
                                                                                 usize{n - low} * sector_bytes));
                    continue;
                }
                const auto why = bad.find(key);
                report.bad.push_back({c, h, n, why == bad.end() ? "not found" : why->second});
            }
        }
    }
    return report;
}

/// Encodes each track side once, then repeats its flux for each revolution.
Result<std::vector<FluxTrack>> mfm_flux_tracks(const FloppyTrackGeometry& geometry, std::span<const u8> image,
                                               u32 sample_freq, u32 revolutions) {
    const usize track_bytes = usize{geometry.sectors} * geometry.sector_bytes;
    if (image.size() != track_bytes * geometry.cylinders * geometry.heads || revolutions == 0) {
        return fail(ErrorCode::invalid_argument, "The image does not have the size of the floppy format");
    }
    std::vector<FluxTrack> tracks;
    tracks.reserve(usize{geometry.cylinders} * geometry.heads);
    for (u32 c = 0; c < geometry.cylinders; ++c) {
        for (u32 h = 0; h < geometry.heads; ++h) {
            const auto track = image.subspan((usize{c} * geometry.heads + h) * track_bytes, track_bytes);
            std::vector<std::vector<u8>> sectors;
            for (u32 s = 0; s < geometry.sectors; ++s) {
                const auto data = track.subspan(usize{s} * geometry.sector_bytes, geometry.sector_bytes);
                sectors.emplace_back(data.begin(), data.end());
            }
            auto cells = encode_track_side(geometry, c, h, sectors);
            if (!cells.ok()) {
                return cells.error();
            }
            FluxTrack t;
            t.sample_freq = sample_freq;
            t.flux = cells_to_flux(cells.value(), geometry.cell_us, sample_freq);
            u64 revolution = 0;
            for (const u32 f : t.flux) {
                revolution += f;
            }
            const usize once = t.flux.size();
            t.flux.reserve(once * revolutions);
            for (u32 r = 1; r < revolutions; ++r) {
                for (usize i = 0; i < once; ++i) {
                    t.flux.push_back(t.flux[i]);
                }
            }
            t.index.assign(revolutions, static_cast<u32>(revolution));
            t.index[0] = 0;
            tracks.push_back(std::move(t));
        }
    }
    return tracks;
}

}  // namespace dc::fs::detail
