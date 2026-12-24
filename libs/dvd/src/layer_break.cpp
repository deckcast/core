// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dvd/layer_break.hpp>

#include "bytes.hpp"

#include <algorithm>
#include <cstring>
#include <optional>
#include <set>

namespace dc::dvd {
namespace {

using detail::get32;

/// The size of a sector.
constexpr usize kSector = 2048;

/// Checks the identifier of a VTS IFO file.
Result<void> check_vts(std::span<const u8> ifo) {
    if (ifo.size() < kSector || std::memcmp(ifo.data(), "DVDVIDEO-VTS", 12) != 0) {
        return fail(ErrorCode::parse, "The file is not a VTS IFO file");
    }
    return {};
}

/// Gives the byte offset of a table whose sector is at a pointer of VTSI_MAT, and checks that its header fits.
Result<usize> table_at(std::span<const u8> ifo, usize pointer, usize header) {
    const usize offset = static_cast<usize>(get32(ifo.data() + pointer)) * kSector;
    if (offset == 0 || offset + header > ifo.size()) {
        return fail(ErrorCode::parse, "A table of the VTS IFO file is outside the file");
    }
    return offset;
}

}  // namespace

/// Reads VTS_TT_VOBS.
Result<u32> title_vobs_sector(std::span<const u8> ifo) {
    if (auto ok = check_vts(ifo); !ok.ok()) {
        return ok.error();
    }
    return get32(ifo.data() + 0xc4);
}

/// Reads the cell starts from VTS_C_ADT, then each VOBU from VTS_VOBU_ADMAP.
Result<std::vector<BreakPoint>> title_break_points(std::span<const u8> ifo) {
    if (auto ok = check_vts(ifo); !ok.ok()) {
        return ok.error();
    }
    auto cells = table_at(ifo, 0xe0, 8);
    if (!cells.ok()) {
        return cells.error();
    }
    const usize cell_end = cells.value() + get32(ifo.data() + cells.value() + 4) + 1;
    if (cell_end > ifo.size()) {
        return fail(ErrorCode::parse, "The cell address table is outside the file");
    }
    std::set<u32> cell_starts;
    for (usize p = cells.value() + 8; p + 12 <= cell_end; p += 12) {
        cell_starts.insert(get32(ifo.data() + p + 4));
    }
    auto map = table_at(ifo, 0xe4, 4);
    if (!map.ok()) {
        return map.error();
    }
    const usize map_end = map.value() + get32(ifo.data() + map.value()) + 1;
    if (map_end > ifo.size()) {
        return fail(ErrorCode::parse, "The VOBU address map is outside the file");
    }
    std::vector<BreakPoint> points;
    for (usize p = map.value() + 4; p + 4 <= map_end; p += 4) {
        const u32 sector = get32(ifo.data() + p);
        points.push_back({sector, cell_starts.count(sector) != 0});
    }
    return points;
}

/// Adds the disc sector of the title VOBS of each set to its points.
Result<std::vector<BreakPoint>> disc_break_points(std::span<const TitleSetFile> title_sets) {
    std::vector<BreakPoint> points;
    for (const auto& set : title_sets) {
        auto vobs = title_vobs_sector(set.bytes);
        if (!vobs.ok()) {
            return vobs.error();
        }
        auto set_points = title_break_points(set.bytes);
        if (!set_points.ok()) {
            return set_points.error();
        }
        for (const auto& p : set_points.value()) {
            points.push_back({set.sector + vobs.value() + p.sector, p.cell_start});
        }
    }
    return points;
}

/// Tries each point with the padding that puts it on an ECC block, and keeps the best one that fits.
Result<LayerBreak> choose_layer_break(std::span<const BreakPoint> points, u64 total, u64 layer0_max) {
    std::optional<LayerBreak> best;
    for (const auto& p : points) {
        const u32 padding = static_cast<u32>((kEccSectors - p.sector % kEccSectors) % kEccSectors);
        const u64 layer0 = p.sector + padding;
        const u64 all = total + padding;
        if (layer0 == 0 || layer0 * 2 < all || layer0 > layer0_max || all - layer0 > layer0_max) {
            continue;
        }
        const bool better = !best || (p.cell_start && !best->cell_start) ||
                            (p.cell_start == best->cell_start && layer0 < best->layer0_sectors);
        if (better) {
            best = LayerBreak{layer0, padding, p.cell_start};
        }
    }
    if (!best) {
        return fail(ErrorCode::unsupported,
                    "No VOBU of a title can start layer 1: the titles do not fit on two layers or have no VOBU near "
                    "the middle of the disc");
    }
    return *best;
}

}  // namespace dc::dvd
