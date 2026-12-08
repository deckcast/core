// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/cd/accuraterip.hpp>
#include <deckcast/cd/crc.hpp>
#include <deckcast/cd/ripper.hpp>

#include <algorithm>
#include <cstring>

namespace dc::cd {

namespace {

/// The distance of the cache defeat read, in sectors.
constexpr std::int32_t cache_distance = 2000;

/// Divides and rounds toward minus infinity.
constexpr std::int64_t floor_div(std::int64_t a, std::int64_t b) noexcept {
    return a >= 0 ? a / b : -((-a + b - 1) / b);
}

/// The reads of one sector: each different result and how many reads gave it.
struct SectorVotes {
    std::vector<std::vector<std::uint8_t>> versions;  ///< The different results.
    std::vector<int> counts;                          ///< The number of good reads of each result.
    int reads{0};                                     ///< The number of reads.
    bool resolved{false};                             ///< True when a result has min_reads good reads.

    /// Adds one read. A read with C2 errors is kept as a result but does not count.
    void add(std::span<const std::uint8_t> sector, bool c2_error, int min_reads) {
        ++reads;
        for (std::size_t v = 0; v < versions.size(); ++v) {
            if (std::equal(sector.begin(), sector.end(), versions[v].begin())) {
                counts[v] += c2_error ? 0 : 1;
                resolved = resolved || counts[v] >= min_reads;
                return;
            }
        }
        versions.emplace_back(sector.begin(), sector.end());
        counts.push_back(c2_error ? 0 : 1);
        resolved = resolved || counts.back() >= min_reads;
    }

    /// Gives the result with the most good reads, or nullptr when no read succeeded.
    [[nodiscard]] const std::vector<std::uint8_t>* best() const {
        if (versions.empty()) {
            return nullptr;
        }
        const auto it = std::max_element(counts.begin(), counts.end());
        return &versions[static_cast<std::size_t>(it - counts.begin())];
    }
};

/// Reads sectors securely: each sector until min_reads reads agree, at most max_reads times.
class SecureReader {
public:
    /// Makes a secure reader for a disc whose audio ends at disc_end.
    SecureReader(SectorReader& reader, std::int32_t disc_end, const RipOptions& options)
        : reader_(reader), disc_end_(disc_end), options_(options) {}

    /// Reads count sectors from lba into out (count * 2352 bytes). Sectors outside the disc are silence.
    Result<void> read(std::int32_t lba, std::uint32_t count, std::span<std::uint8_t> out, TrackRip& rip) {
        std::vector<SectorVotes> votes(count);
        const bool c2 = options_.use_c2 && reader_.has_c2();
        const int min_reads = std::max(options_.min_reads, 1);
        const int max_reads = std::max(options_.max_reads, min_reads);
        std::fill(out.begin(), out.end(), std::uint8_t{0});
        for (std::uint32_t i = 0; i < count; ++i) {
            const std::int32_t s = lba + static_cast<std::int32_t>(i);
            if (s < 0 || s >= disc_end_) {
                votes[i].resolved = true;  // Silence: no read.
            }
        }
        for (int pass = 0; pass < max_reads; ++pass) {
            // The range of sectors that still need reads.
            std::uint32_t first = count;
            std::uint32_t last = 0;
            for (std::uint32_t i = 0; i < count; ++i) {
                if (!votes[i].resolved) {
                    first = std::min(first, i);
                    last = std::max(last, i);
                }
            }
            if (first > last) {
                break;
            }
            if (pass > 0 && options_.defeat_cache) {
                reader_.defeat_cache(lba + static_cast<std::int32_t>(first), disc_end_);
            }
            read_range(lba, first, last - first + 1, c2, votes, min_reads);
        }
        for (std::uint32_t i = 0; i < count; ++i) {
            const std::int32_t s = lba + static_cast<std::int32_t>(i);
            if (s < 0 || s >= disc_end_) {
                continue;
            }
            const auto& v = votes[i];
            rip.extra_reads += std::max(v.reads - min_reads, 0);
            if (const auto* best = v.best()) {
                std::memcpy(out.data() + std::size_t{i} * sector_bytes, best->data(), sector_bytes);
            }
            if (!v.resolved) {
                rip.suspicious.push_back(s);
            }
        }
        return {};
    }

private:
    /// Reads a range of sectors once and adds each result to its votes. When the range read fails,
    /// it reads the sectors one at a time, and a sector that fails gets no result.
    void read_range(std::int32_t lba, std::uint32_t first, std::uint32_t n, bool c2, std::vector<SectorVotes>& votes,
                    int min_reads) {
        audio_.resize(std::size_t{n} * sector_bytes);
        c2_.assign(c2 ? std::size_t{n} * c2_bytes : 0, 0);
        const std::int32_t start = lba + static_cast<std::int32_t>(first);
        if (reader_.read(start, n, audio_, c2_).ok()) {
            for (std::uint32_t i = 0; i < n; ++i) {
                add(votes[first + i], i, c2, min_reads);
            }
            return;
        }
        for (std::uint32_t i = 0; i < n; ++i) {
            const std::int32_t s = start + static_cast<std::int32_t>(i);
            if (s < 0 || s >= disc_end_) {
                continue;
            }
            auto audio = std::span(audio_).subspan(std::size_t{i} * sector_bytes, sector_bytes);
            auto c2_part = c2 ? std::span(c2_).subspan(std::size_t{i} * c2_bytes, c2_bytes) : std::span<std::uint8_t>{};
            if (reader_.read(s, 1, audio, c2_part).ok()) {
                add(votes[first + i], i, c2, min_reads);
            } else {
                ++votes[first + i].reads;
            }
        }
    }

    /// Adds sector i of the read buffers to its votes.
    void add(SectorVotes& votes, std::uint32_t i, bool c2, int min_reads) {
        const auto audio = std::span<const std::uint8_t>(audio_).subspan(std::size_t{i} * sector_bytes, sector_bytes);
        bool c2_error = false;
        if (c2) {
            const auto bits = std::span<const std::uint8_t>(c2_).subspan(std::size_t{i} * c2_bytes, c2_bytes);
            c2_error = std::any_of(bits.begin(), bits.end(), [](std::uint8_t b) { return b != 0; });
        }
        votes.add(audio, c2_error, min_reads);
    }

    SectorReader& reader_;
    std::int32_t disc_end_;
    const RipOptions& options_;
    std::vector<std::uint8_t> audio_;
    std::vector<std::uint8_t> c2_;
};

}  // namespace

/// Reads sectors with READ CD.
Result<void> DriveSectorReader::read(std::int32_t lba, std::uint32_t count, std::span<std::uint8_t> audio,
                                     std::span<std::uint8_t> c2) {
    if (audio.size() < std::size_t{count} * sector_bytes ||
        (!c2.empty() && c2.size() < std::size_t{count} * c2_bytes)) {
        return fail(ErrorCode::invalid_argument, "The buffers are too small for the sectors");
    }
    if (c2.empty() || !c2_) {
        return drive_.read_audio(lba, count, C2Mode::none, SubchannelMode::none, audio);
    }
    const std::size_t size = read_cd_sector_size(C2Mode::pointers, SubchannelMode::none);
    buffer_.resize(std::size_t{count} * size);
    if (auto read = drive_.read_audio(lba, count, C2Mode::pointers, SubchannelMode::none, buffer_); !read.ok()) {
        return read;
    }
    for (std::size_t i = 0; i < count; ++i) {
        std::memcpy(audio.data() + i * sector_bytes, buffer_.data() + i * size, sector_bytes);
        std::memcpy(c2.data() + i * c2_bytes, buffer_.data() + i * size + sector_bytes, c2_bytes);
    }
    return {};
}

/// Reads one sector far from lba.
void DriveSectorReader::defeat_cache(std::int32_t lba, std::int32_t disc_end) {
    std::int32_t far = lba + cache_distance;
    if (far >= disc_end) {
        far = lba - cache_distance;
    }
    if (far < 0) {
        far = lba < disc_end / 2 ? disc_end - 1 : 0;  // A short disc: read at the other end.
    }
    std::vector<std::uint8_t> sector(sector_bytes);
    (void)drive_.read_audio(far, 1, C2Mode::none, SubchannelMode::none, sector);
}

/// Rips one track securely and corrects the read offset.
Result<TrackRip> rip_track(SectorReader& reader, const Toc& toc, std::size_t track_index, const RipOptions& options,
                           const AudioSink& sink, const RipProgress& progress) {
    if (track_index >= toc.tracks.size() || !toc.tracks[track_index].audio) {
        return fail(ErrorCode::invalid_argument, "The track is not an audio track of the TOC");
    }
    const auto audio = toc.audio_tracks();
    TrackRip rip;
    rip.number = toc.tracks[track_index].number;
    rip.first_lba = toc.tracks[track_index].lba;
    rip.sectors = toc.track_sectors(track_index);
    if (rip.sectors <= 0) {
        return fail(ErrorCode::invalid_argument, "The track has no sectors");
    }
    const auto total_bytes = static_cast<std::int64_t>(rip.sectors) * static_cast<std::int64_t>(sector_bytes);
    AccurateRipChecksum checksum(static_cast<std::uint64_t>(total_bytes / 4), track_index == audio.front(),
                                 track_index == audio.back());
    Crc32 crc;
    Crc32SkipZero crc_skip;
    int peak = 0;

    // The byte range on the disc that gives the corrected audio, and the sectors that hold it.
    const std::int64_t source_start =
        std::int64_t{rip.first_lba} * std::int64_t{sector_bytes} + std::int64_t{options.read_offset} * 4;
    const std::int64_t first_sector = floor_div(source_start, sector_bytes);
    std::int64_t skip = source_start - first_sector * std::int64_t{sector_bytes};
    std::int64_t remaining = total_bytes;

    SecureReader secure(reader, toc.audio_leadout(), options);
    const auto batch = static_cast<std::uint32_t>(std::clamp(options.batch_sectors, 1, 64));
    std::vector<std::uint8_t> buffer(std::size_t{batch} * sector_bytes);
    for (std::int64_t sector = first_sector; remaining > 0;) {
        // Read only the sectors that the track still needs.
        const std::int64_t needed = (skip + remaining + std::int64_t{sector_bytes} - 1) / std::int64_t{sector_bytes};
        const auto count = static_cast<std::uint32_t>(std::min<std::int64_t>(batch, needed));
        const auto bytes = std::span<std::uint8_t>(buffer).first(std::size_t{count} * sector_bytes);
        if (auto read = secure.read(static_cast<std::int32_t>(sector), count, bytes, rip); !read.ok()) {
            return read.error();
        }
        sector += count;
        const auto available = static_cast<std::int64_t>(bytes.size()) - skip;
        const auto n = static_cast<std::size_t>(std::min(available, remaining));
        const auto part = std::span<const std::uint8_t>(buffer).subspan(static_cast<std::size_t>(skip), n);
        skip = 0;
        remaining -= static_cast<std::int64_t>(n);
        checksum.update(part);
        crc.update(part);
        crc_skip.update(part);
        for (std::size_t i = 0; i + 1 < part.size(); i += 2) {
            const auto value = static_cast<std::int16_t>(part[i] | (part[i + 1] << 8U));
            peak = std::max(peak, value < 0 ? -static_cast<int>(value) : static_cast<int>(value));
        }
        if (auto written = sink(part); !written.ok()) {
            return written.error();
        }
        if (progress && !progress(1.0 - static_cast<double>(remaining) / static_cast<double>(total_bytes))) {
            return fail(ErrorCode::conflict, "The rip was cancelled");
        }
    }
    // The offset can read a sector of the next track; a suspicious sector there counts for this track too.
    std::sort(rip.suspicious.begin(), rip.suspicious.end());
    rip.suspicious.erase(std::unique(rip.suspicious.begin(), rip.suspicious.end()), rip.suspicious.end());
    rip.samples = static_cast<std::uint64_t>(total_bytes / 4);
    rip.crc32 = crc.value();
    rip.crc32_skip_zero = crc_skip.value();
    rip.accuraterip_v1 = checksum.v1();
    rip.accuraterip_v2 = checksum.v2();
    rip.peak = static_cast<double>(peak) / 32768.0;
    return rip;
}

}  // namespace dc::cd
