// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/cd/accuraterip.hpp>
#include <deckcast/cd/crc.hpp>
#include <deckcast/cd/ripper.hpp>

#include <algorithm>
#include <cstring>

namespace dc::cd {

namespace {

/// The distance of the cache defeat read, in sectors.
constexpr s32 cache_distance = 2000;

/// Divides and rounds toward minus infinity.
constexpr s64 floor_div(s64 a, s64 b) noexcept {
    return a >= 0 ? a / b : -((-a + b - 1) / b);
}

/// The reads of one sector: each different result and how many reads gave it.
struct SectorVotes {
    std::vector<std::vector<u8>> versions;  ///< The different results.
    std::vector<int> counts;                ///< The number of good reads of each result.
    int reads{0};                           ///< The number of reads.
    bool resolved{false};                   ///< True when a result has min_reads good reads.

    /// Adds one read. A read with C2 errors is kept as a result but does not count.
    void add(std::span<const u8> sector, bool c2_error, int min_reads) {
        ++reads;
        for (usize v = 0; v < versions.size(); ++v) {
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
    [[nodiscard]] const std::vector<u8>* best() const {
        if (versions.empty()) {
            return nullptr;
        }
        const auto it = std::max_element(counts.begin(), counts.end());
        return &versions[static_cast<usize>(it - counts.begin())];
    }
};

/// Reads sectors securely: each sector until min_reads reads agree, at most max_reads times.
class SecureReader {
public:
    /// Makes a secure reader for a disc whose audio ends at disc_end.
    SecureReader(SectorReader& reader, s32 disc_end, const RipOptions& options)
        : reader_(reader), disc_end_(disc_end), options_(options) {}

    /// Reads count sectors from lba into out (count * 2352 bytes). Sectors outside the disc are silence.
    Result<void> read(s32 lba, u32 count, std::span<u8> out, TrackRip& rip) {
        std::vector<SectorVotes> votes(count);
        const bool c2 = options_.use_c2 && reader_.has_c2();
        const int min_reads = std::max(options_.min_reads, 1);
        const int max_reads = std::max(options_.max_reads, min_reads);
        std::fill(out.begin(), out.end(), u8{0});
        for (u32 i = 0; i < count; ++i) {
            const s32 s = lba + static_cast<s32>(i);
            if (s < 0 || s >= disc_end_) {
                votes[i].resolved = true;  // Silence: no read.
            }
        }
        for (int pass = 0; pass < max_reads; ++pass) {
            // The range of sectors that still need reads.
            u32 first = count;
            u32 last = 0;
            for (u32 i = 0; i < count; ++i) {
                if (!votes[i].resolved) {
                    first = std::min(first, i);
                    last = std::max(last, i);
                }
            }
            if (first > last) {
                break;
            }
            if (pass > 0 && options_.defeat_cache) {
                reader_.defeat_cache(lba + static_cast<s32>(first), disc_end_);
            }
            read_range(lba, first, last - first + 1, c2, votes, min_reads);
        }
        for (u32 i = 0; i < count; ++i) {
            const s32 s = lba + static_cast<s32>(i);
            if (s < 0 || s >= disc_end_) {
                continue;
            }
            const auto& v = votes[i];
            rip.extra_reads += std::max(v.reads - min_reads, 0);
            if (const auto* best = v.best()) {
                std::memcpy(out.data() + usize{i} * sector_bytes, best->data(), sector_bytes);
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
    void read_range(s32 lba, u32 first, u32 n, bool c2, std::vector<SectorVotes>& votes, int min_reads) {
        audio_.resize(usize{n} * sector_bytes);
        c2_.assign(c2 ? usize{n} * c2_bytes : 0, 0);
        const s32 start = lba + static_cast<s32>(first);
        if (reader_.read(start, n, audio_, c2_).ok()) {
            for (u32 i = 0; i < n; ++i) {
                add(votes[first + i], i, c2, min_reads);
            }
            return;
        }
        for (u32 i = 0; i < n; ++i) {
            const s32 s = start + static_cast<s32>(i);
            if (s < 0 || s >= disc_end_) {
                continue;
            }
            auto audio = std::span(audio_).subspan(usize{i} * sector_bytes, sector_bytes);
            auto c2_part = c2 ? std::span(c2_).subspan(usize{i} * c2_bytes, c2_bytes) : std::span<u8>{};
            if (reader_.read(s, 1, audio, c2_part).ok()) {
                add(votes[first + i], i, c2, min_reads);
            } else {
                ++votes[first + i].reads;
            }
        }
    }

    /// Adds sector i of the read buffers to its votes.
    void add(SectorVotes& votes, u32 i, bool c2, int min_reads) {
        const auto audio = std::span<const u8>(audio_).subspan(usize{i} * sector_bytes, sector_bytes);
        bool c2_error = false;
        if (c2) {
            const auto bits = std::span<const u8>(c2_).subspan(usize{i} * c2_bytes, c2_bytes);
            c2_error = std::any_of(bits.begin(), bits.end(), [](u8 b) { return b != 0; });
        }
        votes.add(audio, c2_error, min_reads);
    }

    SectorReader& reader_;
    s32 disc_end_;
    const RipOptions& options_;
    std::vector<u8> audio_;
    std::vector<u8> c2_;
};

}  // namespace

/// Reads sectors with READ CD.
Result<void> DriveSectorReader::read(s32 lba, u32 count, std::span<u8> audio, std::span<u8> c2) {
    if (audio.size() < usize{count} * sector_bytes || (!c2.empty() && c2.size() < usize{count} * c2_bytes)) {
        return fail(ErrorCode::invalid_argument, "The buffers are too small for the sectors");
    }
    if (c2.empty() || !c2_) {
        return drive_.read_audio(lba, count, C2Mode::none, SubchannelMode::none, audio);
    }
    const usize size = read_cd_sector_size(C2Mode::pointers, SubchannelMode::none);
    buffer_.resize(usize{count} * size);
    if (auto read = drive_.read_audio(lba, count, C2Mode::pointers, SubchannelMode::none, buffer_); !read.ok()) {
        return read;
    }
    for (usize i = 0; i < count; ++i) {
        std::memcpy(audio.data() + i * sector_bytes, buffer_.data() + i * size, sector_bytes);
        std::memcpy(c2.data() + i * c2_bytes, buffer_.data() + i * size + sector_bytes, c2_bytes);
    }
    return {};
}

/// Reads one sector far from lba.
void DriveSectorReader::defeat_cache(s32 lba, s32 disc_end) {
    s32 far = lba + cache_distance;
    if (far >= disc_end) {
        far = lba - cache_distance;
    }
    if (far < 0) {
        far = lba < disc_end / 2 ? disc_end - 1 : 0;  // A short disc: read at the other end.
    }
    std::vector<u8> sector(sector_bytes);
    (void)drive_.read_audio(far, 1, C2Mode::none, SubchannelMode::none, sector);
}

/// Rips one track securely and corrects the read offset.
Result<TrackRip> rip_track(SectorReader& reader, const Toc& toc, usize track_index, const RipOptions& options,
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
    const auto total_bytes = static_cast<s64>(rip.sectors) * static_cast<s64>(sector_bytes);
    AccurateRipChecksum checksum(static_cast<u64>(total_bytes / 4), track_index == audio.front(),
                                 track_index == audio.back());
    Crc32 crc;
    Crc32SkipZero crc_skip;
    int peak = 0;

    // The byte range on the disc that gives the corrected audio, and the sectors that hold it.
    const s64 source_start = s64{rip.first_lba} * s64{sector_bytes} + s64{options.read_offset} * 4;
    const s64 first_sector = floor_div(source_start, sector_bytes);
    s64 skip = source_start - first_sector * s64{sector_bytes};
    s64 remaining = total_bytes;

    SecureReader secure(reader, toc.audio_leadout(), options);
    const auto batch = static_cast<u32>(std::clamp(options.batch_sectors, 1, 64));
    std::vector<u8> buffer(usize{batch} * sector_bytes);
    for (s64 sector = first_sector; remaining > 0;) {
        // Read only the sectors that the track still needs.
        const s64 needed = (skip + remaining + s64{sector_bytes} - 1) / s64{sector_bytes};
        const auto count = static_cast<u32>(std::min<s64>(batch, needed));
        const auto bytes = std::span<u8>(buffer).first(usize{count} * sector_bytes);
        if (auto read = secure.read(static_cast<s32>(sector), count, bytes, rip); !read.ok()) {
            return read.error();
        }
        sector += count;
        const auto available = static_cast<s64>(bytes.size()) - skip;
        const auto n = static_cast<usize>(std::min(available, remaining));
        const auto part = std::span<const u8>(buffer).subspan(static_cast<usize>(skip), n);
        skip = 0;
        remaining -= static_cast<s64>(n);
        checksum.update(part);
        crc.update(part);
        crc_skip.update(part);
        for (usize i = 0; i + 1 < part.size(); i += 2) {
            const auto value = static_cast<s16>(part[i] | (part[i + 1] << 8U));
            peak = std::max(peak, value < 0 ? -static_cast<int>(value) : static_cast<int>(value));
        }
        if (auto written = sink(part); !written.ok()) {
            return written.error();
        }
        if (progress && !progress(1.0 - static_cast<f64>(remaining) / static_cast<f64>(total_bytes))) {
            return fail(ErrorCode::conflict, "The rip was cancelled");
        }
    }
    // The offset can read a sector of the next track; a suspicious sector there counts for this track too.
    std::sort(rip.suspicious.begin(), rip.suspicious.end());
    rip.suspicious.erase(std::unique(rip.suspicious.begin(), rip.suspicious.end()), rip.suspicious.end());
    rip.samples = static_cast<u64>(total_bytes / 4);
    rip.crc32 = crc.value();
    rip.crc32_skip_zero = crc_skip.value();
    rip.accuraterip_v1 = checksum.v1();
    rip.accuraterip_v2 = checksum.v2();
    rip.peak = static_cast<f64>(peak) / 32768.0;
    return rip;
}

}  // namespace dc::cd
