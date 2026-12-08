// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/cd/copy.hpp>

#include <algorithm>
#include <fstream>
#include <utility>

namespace dc::cd {

namespace {

/// A valid position from the Q sub-channel, and the sector that gave it.
struct Position {
    std::int32_t lba{0};  ///< The sector that was read.
    QSubchannel q;        ///< Its Q sub-channel.
};

/// Reads the Q sub-channel from lba on, until a valid position, at most tries sectors and not at or
/// after end. It gives no position when none of the sectors had one.
Result<std::optional<Position>> position_at(const QSource& source, std::int32_t lba, std::int32_t end, int tries) {
    for (int k = 0; k < std::max(tries, 1); ++k) {
        const std::int32_t at = lba + k;
        if (at >= end) {
            break;
        }
        auto q = source(at);
        if (!q.ok()) {
            return q.error();
        }
        const QSubchannel& value = q.value();
        if (value.kind == QKind::position && value.crc_ok && value.track >= 1 && value.track <= 99) {
            return std::optional<Position>(Position{at, value});
        }
    }
    return std::optional<Position>{};
}

/// Finds the first x in [lo, hi] where the predicate is true. The predicate must be false and then
/// true; it is true at hi.
template <class Predicate>
Result<std::int32_t> first_true(std::int32_t lo, std::int32_t hi, Predicate predicate) {
    while (lo < hi) {
        const std::int32_t mid = lo + (hi - lo) / 2;
        auto value = predicate(mid);
        if (!value.ok()) {
            return value.error();
        }
        if (value.value()) {
            hi = mid;
        } else {
            lo = mid + 1;
        }
    }
    return lo;
}

/// Finds the pregap of the track that starts at lba: the index 0 of the track before index 1.
Result<std::int32_t> find_pregap(const QSource& source, int number, std::int32_t previous_lba, std::int32_t lba,
                                 const ScanOptions& options) {
    // A sector is in the track when the next valid position has its number.
    const auto in_track = [&](std::int32_t x) -> Result<bool> {
        auto position = position_at(source, x, lba + options.q_tries, options.q_tries);
        if (!position.ok()) {
            return position.error();
        }
        return position.value().has_value() && position.value()->q.track == number;
    };
    const std::int32_t lo = std::max(previous_lba + 1, lba - std::max(options.max_pregap, 0));
    if (lo >= lba) {
        return std::int32_t{0};
    }
    auto before = in_track(lba - 1);
    if (!before.ok()) {
        return before.error();
    }
    if (!before.value()) {
        return std::int32_t{0};
    }
    auto start = first_true(lo, lba - 1, in_track);
    if (!start.ok()) {
        return start.error();
    }
    return lba - start.value();
}

/// Finds index 2 and higher of a track from index 1 at lba to end. It gives the sectors from index 1.
Result<std::vector<std::int32_t>> find_indexes(const QSource& source, int number, std::int32_t lba, std::int32_t end,
                                               const ScanOptions& options) {
    std::vector<std::int32_t> indexes;
    // The index of a sector: the index of the next valid position, or 100 after the track.
    const auto index_of = [&](std::int32_t x) -> Result<int> {
        auto position = position_at(source, x, end, options.q_tries);
        if (!position.ok()) {
            return position.error();
        }
        if (!position.value()) {
            return 0;
        }
        return position.value()->q.track == number ? position.value()->q.index : 100;
    };
    const std::int32_t step = std::max(options.index_step, 1);
    int current = 1;
    std::int32_t previous = lba;
    for (std::int32_t x = lba + step; x < end && current < 99; x += step) {
        auto index = index_of(x);
        if (!index.ok()) {
            return index.error();
        }
        while (index.value() > current && index.value() < 100 && current < 99) {
            const int target = current + 1;
            auto start = first_true(previous + 1, x, [&](std::int32_t y) -> Result<bool> {
                auto value = index_of(y);
                if (!value.ok()) {
                    return value.error();
                }
                return value.value() >= target;
            });
            if (!start.ok()) {
                return start.error();
            }
            indexes.push_back(start.value() - lba);
            current = target;
            previous = start.value();
        }
        previous = std::max(previous, x);
    }
    return indexes;
}

/// Reads the codes of a track: its ISRC, and for the first track also the catalogue number.
Result<void> find_codes(const QSource& source, std::int32_t lba, std::int32_t end, const ScanOptions& options,
                        BurnTrack& track, std::string* mcn) {
    const std::int32_t stop = std::min(end, lba + std::max(options.code_sectors, 0));
    for (std::int32_t x = lba; x < stop && (track.isrc.empty() || (mcn != nullptr && mcn->empty())); ++x) {
        auto q = source(x);
        if (!q.ok()) {
            return q.error();
        }
        if (!q.value().crc_ok) {
            continue;
        }
        if (q.value().kind == QKind::isrc && track.isrc.empty()) {
            track.isrc = q.value().isrc;
        } else if (q.value().kind == QKind::catalog && mcn != nullptr && mcn->empty() &&
                   q.value().catalog != std::string(13, '0')) {
            *mcn = q.value().catalog;
        }
    }
    return {};
}

/// Gives the audio tracks of a TOC (indexes into toc.tracks). It fails when the audio does not start
/// with track 1 at LBA 0.
Result<std::vector<std::size_t>> audio_from_zero(const Toc& toc) {
    const auto audio = toc.audio_tracks();
    if (audio.empty()) {
        return fail(ErrorCode::unsupported, "The disc has no audio track");
    }
    if (toc.tracks[audio.front()].lba != 0) {
        return fail(ErrorCode::unsupported, "The audio does not start at LBA 0 (a hidden track or a data track 1)");
    }
    return audio;
}

}  // namespace

/// Gives a QSource that reads a drive.
QSource drive_q_source(Drive& drive) {
    return [&drive](std::int32_t lba) -> Result<QSubchannel> {
        std::vector<std::uint8_t> buffer(read_cd_sector_size(C2Mode::none, SubchannelMode::q));
        if (auto read = drive.read_audio(lba, 1, C2Mode::none, SubchannelMode::q, buffer); !read.ok()) {
            return read.error();
        }
        return decode_q(std::span<const std::uint8_t, 12>(buffer.data() + sector_bytes, 12));
    };
}

/// Makes the layout of the audio of a disc.
Result<DiscLayout> scan_layout(const Toc& toc, const QSource& q, const ScanOptions& options,
                               const CopyProgress& progress) {
    auto audio = audio_from_zero(toc);
    if (!audio.ok()) {
        return audio.error();
    }
    const std::vector<std::size_t>& tracks = audio.value();
    const std::int32_t audio_end = toc.audio_leadout();
    // The start of each audio track (index 1), and the end of the audio.
    std::vector<std::int32_t> starts;
    for (const std::size_t t : tracks) {
        starts.push_back(toc.tracks[t].lba);
    }
    starts.push_back(audio_end);

    DiscLayout layout;
    layout.tracks.resize(tracks.size());
    for (std::size_t i = 1; i < tracks.size(); ++i) {
        auto pregap = find_pregap(q, toc.tracks[tracks[i]].number, starts[i - 1], starts[i], options);
        if (!pregap.ok()) {
            return pregap.error();
        }
        layout.tracks[i].pregap = pregap.value();
    }
    for (std::size_t i = 0; i < tracks.size(); ++i) {
        if (progress && !progress(static_cast<double>(i) / static_cast<double>(tracks.size()))) {
            return fail(ErrorCode::conflict, "The scan was cancelled");
        }
        const TocTrack& entry = toc.tracks[tracks[i]];
        BurnTrack& track = layout.tracks[i];
        // The track ends where the pregap of the next track starts.
        const std::int32_t end = starts[i + 1] - (i + 1 < tracks.size() ? layout.tracks[i + 1].pregap : 0);
        track.sectors = end - starts[i];
        track.pre_emphasis = entry.pre_emphasis;
        track.copy_permitted = entry.copy_permitted;
        if (options.find_isrc) {
            if (auto codes = find_codes(q, starts[i], end, options, track, i == 0 ? &layout.mcn : nullptr);
                !codes.ok()) {
                return codes.error();
            }
        }
        if (options.find_indexes) {
            auto indexes = find_indexes(q, entry.number, starts[i], end, options);
            if (!indexes.ok()) {
                return indexes.error();
            }
            track.indexes = std::move(indexes.value());
        }
    }
    if (progress) {
        (void)progress(1.0);
    }
    return layout;
}

/// Tells if all sectors gave min_reads equal reads.
bool DiscRip::ok() const noexcept {
    return std::all_of(tracks.begin(), tracks.end(), [](const TrackRip& t) { return t.suspicious.empty(); });
}

/// Rips the audio stream of a disc securely.
Result<DiscRip> rip_disc(SectorReader& reader, const Toc& toc, const RipOptions& options, const AudioSink& sink,
                         const CopyProgress& progress) {
    auto audio = audio_from_zero(toc);
    if (!audio.ok()) {
        return audio.error();
    }
    const std::vector<std::size_t>& tracks = audio.value();
    const auto total = static_cast<double>(toc.audio_leadout());
    DiscRip rip;
    for (const std::size_t t : tracks) {
        const auto first = static_cast<double>(toc.tracks[t].lba);
        const auto length = static_cast<double>(toc.track_sectors(t));
        auto track = rip_track(reader, toc, t, options, sink,
                               [&](double p) { return !progress || progress((first + p * length) / total); });
        if (!track.ok()) {
            return track.error();
        }
        rip.tracks.push_back(std::move(track.value()));
    }
    return rip;
}

/// Copies an audio CD from one drive to another through an image file.
Result<CopyReport> copy_disc(Drive& source, Drive& target, const std::filesystem::path& image,
                             const CopyOptions& options, const CopyProgress& progress) {
    const auto part = [&](double from, double to) -> CopyProgress {
        return [&progress, from, to](double p) { return !progress || progress(from + p * (to - from)); };
    };
    if (auto ready = source.ready(); !ready.ok()) {
        return ready.error();
    }
    auto toc = source.read_best_toc();
    if (!toc.ok()) {
        return toc.error();
    }
    CopyReport report;
    auto layout = scan_layout(toc.value(), drive_q_source(source), options.scan, part(0.0, 0.05));
    if (!layout.ok()) {
        return layout.error();
    }
    report.layout = std::move(layout.value());
    if (options.copy_cd_text) {
        // A disc without CD-TEXT, or with CD-TEXT that does not fit the layout, is copied without it.
        auto text = source.read_cd_text();
        if (text.ok()) {
            report.layout.cd_text = text.value();
            if (!validate_layout(report.layout).ok()) {
                report.layout.cd_text.reset();
            }
        }
    }
    if (auto valid = validate_layout(report.layout); !valid.ok()) {
        return valid.error();
    }

    {
        std::ofstream out(image, std::ios::binary | std::ios::trunc);
        if (!out) {
            return fail(ErrorCode::io, "Cannot write the image file " + image.string());
        }
        DriveSectorReader reader(source, options.rip.use_c2);
        auto rip = rip_disc(
            reader, toc.value(), options.rip,
            [&out](std::span<const std::uint8_t> data) -> Result<void> {
                out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
                return out ? Result<void>{} : fail(ErrorCode::io, "Cannot write the image file");
            },
            part(0.05, 0.5));
        if (!rip.ok()) {
            return rip.error();
        }
        report.rip = std::move(rip.value());
        out.close();
        if (!out) {
            return fail(ErrorCode::io, "Cannot write the image file " + image.string());
        }
    }

    std::ifstream in(image, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::io, "Cannot read the image file " + image.string());
    }
    const BurnSource stream = [&in](std::span<std::uint8_t> out) -> Result<void> {
        in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
        if (in.gcount() != static_cast<std::streamsize>(out.size())) {
            return fail(ErrorCode::io, "The image file is shorter than the disc");
        }
        return {};
    };
    auto written = write_disc(target, report.layout, stream, options.burn, part(0.5, 1.0));
    if (!written.ok()) {
        return written.error();
    }
    return report;
}

}  // namespace dc::cd
