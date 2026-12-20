// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/path.hpp>
#include <deckcast/formats/dpm.hpp>

#include <algorithm>
#include <fstream>
#include <string>

namespace dc::formats {

namespace {

/// The first line of a DPM file.
constexpr const char* kDpmMagic = "DeckCast DPM 1";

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
    const auto i = static_cast<usize>(rel / resolution);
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
    const auto i = static_cast<usize>(rel / resolution);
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

}  // namespace dc::formats
