// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/text.hpp>
#include <deckcast/cd/data_burn.hpp>
#include <deckcast/disc_jobs/dvd_layer_break.hpp>
#include <deckcast/dvd/authoring.hpp>
#include <deckcast/dvd/layer_break.hpp>

#include <string>
#include <utility>
#include <vector>

namespace dc::disc_jobs {

/// Reads each VTS IFO of /VIDEO_TS, finds the VOBU starts on an ECC block, and lets dc_dvd choose among them.
u64 dvd_video_layer_break(fs::Volume& volume, u64 sectors) {
    if (sectors <= dvd::disc_sectors(dvd::DiscSize::dvd5)) {
        return 0;
    }
    auto folder = volume.find("/VIDEO_TS");
    if (!folder.ok()) {
        return 0;
    }
    auto entries = volume.list(folder.value());
    if (!entries.ok()) {
        return 0;
    }
    std::vector<dvd::TitleSetFile> sets;
    for (const auto& e : entries.value()) {
        const std::string n = text::ascii_upper(e.name);
        if (e.folder || !n.starts_with("VTS_") || !n.ends_with("_0.IFO") || e.extents.empty() || e.size > (1U << 24)) {
            continue;
        }
        std::vector<u8> bytes(static_cast<usize>(e.size));
        auto read = volume.read(e, 0, bytes);
        if (!read.ok() || read.value() != bytes.size()) {
            continue;
        }
        sets.push_back({e.extents.front().block, std::move(bytes)});
    }
    auto points = dvd::disc_break_points(sets);
    if (!points.ok()) {
        return 0;
    }
    std::erase_if(points.value(), [](const dvd::BreakPoint& p) { return p.sector % dvd::kEccSectors != 0; });
    auto chosen = dvd::choose_layer_break(points.value(), sectors, static_cast<u64>(cd::dvd_plus_r_dl_layer0));
    return chosen.ok() ? chosen.value().layer0_sectors : 0;
}

}  // namespace dc::disc_jobs
