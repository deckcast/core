// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/cd/crc.hpp>
#include <deckcast/cd/verify.hpp>

#include <algorithm>
#include <cstring>
#include <optional>

namespace dc::cd {

namespace {

/// The bytes of one stereo sample.
constexpr s64 sample_bytes = 4;

/// The samples of one sector, as a signed value.
constexpr s64 sector_samples = static_cast<s64>(samples_per_sector);

/// The largest max_shift: 10 times the largest write offset.
constexpr int shift_limit = 10 * max_write_offset;

/// Divides and rounds toward minus infinity.
constexpr s64 floor_div(s64 a, s64 b) noexcept {
    return a >= 0 ? a / b : -((-a + b - 1) / b);
}

/// Gives the byte index of a sample in a buffer.
constexpr usize at(s64 sample) noexcept {
    return static_cast<usize>(sample * sample_bytes);
}

/// Reads samples of the disc with the read offset correction. Samples outside the audio of the
/// disc are zero and are not read.
class DiscSamples {
public:
    /// Makes a sample reader for a disc of total_sectors sectors.
    DiscSamples(SectorReader& reader, s32 total_sectors, int read_offset)
        : reader_(reader), total_sectors_(total_sectors), read_offset_(read_offset) {}

    /// Reads count samples from the corrected sample first into out (count * 4 bytes). With
    /// defeat, it first makes the drive read the sectors from the disc again.
    Result<void> read(s64 first, s64 count, std::span<u8> out, bool defeat) {
        std::fill(out.begin(), out.end(), u8{0});
        const s64 raw = first + read_offset_;
        const s64 lo = std::max<s64>(floor_div(raw, sector_samples), 0);
        const s64 hi = std::min<s64>(floor_div(raw + count - 1, sector_samples), total_sectors_ - 1);
        if (count <= 0 || hi < lo) {
            return {};
        }
        const auto lba = static_cast<s32>(lo);
        const auto sectors = static_cast<u32>(hi - lo + 1);
        if (defeat) {
            reader_.defeat_cache(lba, total_sectors_);
        }
        buffer_.resize(usize{sectors} * sector_bytes);
        if (auto r = reader_.read(lba, sectors, buffer_, {}); !r) {
            return r;
        }
        // Copy the samples of the buffer that are in the asked range.
        const s64 buffer_first = lo * sector_samples;
        const s64 buffer_end = buffer_first + s64{sectors} * sector_samples;
        const s64 from = std::max(raw, buffer_first);
        const s64 to = std::min(raw + count, buffer_end);
        if (to > from) {
            std::memcpy(out.data() + at(from - raw), buffer_.data() + at(from - buffer_first), at(to - from));
        }
        return {};
    }

private:
    SectorReader& reader_;
    s32 total_sectors_;
    int read_offset_;
    std::vector<u8> buffer_;
};

/// Gives the samples of the source stream in increasing order. It keeps the start of the stream
/// that the shift search reads, so that the comparison can use it again. Samples outside the stream
/// are zero.
class SourceCursor {
public:
    /// Makes a cursor for a source of total samples.
    SourceCursor(const BurnSource& source, s64 total) : source_(source), total_(total) {}

    /// Reads the stream until the first sample that is not zero, and keeps that sample and the next
    /// probe - 1 samples. It gives the index of that sample, or -1 when the stream is silence.
    Result<s64> prime(s64 probe) {
        std::vector<u8> chunk;
        while (stream_pos_ < total_) {
            const s64 n = std::min<s64>(sector_samples * 16, total_ - stream_pos_);
            chunk.resize(at(n));
            if (auto r = source_(chunk); !r) {
                return r.error();
            }
            stream_pos_ += n;
            usize skip = 0;
            if (kept_.empty()) {
                // Find the first sample that is not zero. The samples before it are not kept.
                while (skip < chunk.size() && chunk[skip] == 0 && chunk[skip + 1] == 0 && chunk[skip + 2] == 0 &&
                       chunk[skip + 3] == 0) {
                    skip += 4;
                }
                zero_prefix_ += static_cast<s64>(skip) / sample_bytes;
            }
            kept_.insert(kept_.end(), chunk.begin() + static_cast<ssize>(skip), chunk.end());
            if (!kept_.empty() && static_cast<s64>(kept_.size()) >= probe * sample_bytes) {
                break;
            }
        }
        return kept_.empty() ? s64{-1} : zero_prefix_;
    }

    /// Gives the kept samples, from the first sample that is not zero.
    [[nodiscard]] std::span<const u8> kept() const noexcept { return kept_; }

    /// Gives count samples from the sample first into out. Each call must start at or after the
    /// end of the call before.
    Result<void> take(s64 first, s64 count, std::span<u8> out) {
        std::fill(out.begin(), out.end(), u8{0});
        const s64 kept_end = zero_prefix_ + static_cast<s64>(kept_.size()) / sample_bytes;
        for (s64 i = std::max<s64>(first, 0); i < std::min(first + count, total_);) {
            if (i < zero_prefix_) {
                i = std::min(zero_prefix_, first + count);
            } else if (i < kept_end) {
                const s64 n = std::min(kept_end, first + count) - i;
                std::memcpy(out.data() + at(i - first), kept_.data() + at(i - zero_prefix_), at(n));
                i += n;
            } else {
                // Skip the stream to i, then read from the stream.
                while (stream_pos_ < i) {
                    const s64 n = std::min<s64>(i - stream_pos_, sector_samples * 16);
                    scratch_.resize(at(n));
                    if (auto r = source_(scratch_); !r) {
                        return r;
                    }
                    stream_pos_ += n;
                }
                const s64 n = std::min(first + count, total_) - i;
                if (auto r = source_(out.subspan(at(i - first), at(n))); !r) {
                    return r;
                }
                stream_pos_ += n;
                i += n;
            }
        }
        if (first > kept_end && !kept_.empty()) {
            kept_.clear();
            kept_.shrink_to_fit();
            zero_prefix_ = 0;  // The kept range is no longer used.
        }
        return {};
    }

private:
    const BurnSource& source_;
    s64 total_;
    s64 stream_pos_{0};   ///< The next sample that the source gives.
    s64 zero_prefix_{0};  ///< The samples of silence before the kept samples.
    std::vector<u8> kept_;
    std::vector<u8> scratch_;
};

/// Finds the shift of the disc audio against the probe that starts at the source sample first.
/// It tries the shifts in order of size (0, 1, -1, 2, -2 ...) and gives the first that matches.
Result<std::optional<int>> find_shift(DiscSamples& disc, s64 first, std::span<const u8> probe, int max_shift,
                                      s64 total) {
    const s64 probe_samples = static_cast<s64>(probe.size()) / sample_bytes;
    const s64 window_first = first - max_shift;
    const s64 window_count = probe_samples + 2 * s64{max_shift};
    std::vector<u8> window(at(window_count));
    if (auto r = disc.read(window_first, window_count, window, false); !r) {
        return r.error();
    }
    for (int k = 0; k <= 2 * max_shift; ++k) {
        const int shift = (k % 2 == 1) ? (k + 1) / 2 : -(k / 2);
        const s64 start = first + shift;
        if (start < 0 || start + probe_samples > total) {
            continue;
        }
        const auto offset = at(start - window_first);
        if (std::memcmp(window.data() + offset, probe.data(), 4) == 0 &&
            std::memcmp(window.data() + offset, probe.data(), probe.size()) == 0) {
            return std::optional<int>{shift};
        }
    }
    return std::optional<int>{};
}

/// Counts the stereo samples that are not the same in two buffers of the same size.
s64 count_different(std::span<const u8> a, std::span<const u8> b) noexcept {
    s64 n = 0;
    for (usize i = 0; i + 4 <= a.size(); i += 4) {
        n += std::memcmp(a.data() + i, b.data() + i, 4) != 0 ? 1 : 0;
    }
    return n;
}

}  // namespace

/// Tells if all tracks are the same as the source.
bool VerifyReport::ok() const noexcept {
    return shift_found && std::all_of(tracks.begin(), tracks.end(), [](const TrackVerify& t) { return t.ok(); });
}

/// Reads the disc again and compares it with the source.
Result<VerifyReport> verify_disc(SectorReader& reader, const DiscLayout& layout, const BurnSource& source,
                                 const VerifyOptions& options, const VerifyProgress& progress) {
    if (auto r = validate_layout(layout); !r) {
        return r.error();
    }
    if (options.batch_sectors < 1 || options.max_reads < 1 || options.max_shift < 0 ||
        options.max_shift > shift_limit || options.probe_samples < 1) {
        return fail(ErrorCode::invalid_argument, "The verify options are not valid");
    }
    const s32 total_sectors = layout_sectors(layout);
    const s64 total = s64{total_sectors} * sector_samples;
    const std::vector<s32> starts = layout_track_starts(layout);

    VerifyReport report;
    for (usize t = 0; t < starts.size(); ++t) {
        TrackVerify track;
        track.number = static_cast<int>(t) + 1;
        track.first_lba = starts[t];
        track.sectors = (t + 1 < starts.size() ? starts[t + 1] : total_sectors) - starts[t];
        report.tracks.push_back(track);
    }

    DiscSamples disc(reader, total_sectors, options.read_offset);
    SourceCursor cursor(source, total);
    auto first = cursor.prime(options.probe_samples);
    if (!first) {
        return first.error();
    }
    if (first.value() < 0) {
        report.shift_found = true;  // The source is silence: no shift can be found or is needed.
    } else {
        auto shift = find_shift(disc, first.value(),
                                cursor.kept().first(std::min<usize>(cursor.kept().size(), at(options.probe_samples))),
                                options.max_shift, total);
        if (!shift) {
            return shift.error();
        }
        report.shift_found = shift.value().has_value();
        report.shift = shift.value().value_or(0);
    }

    std::vector<Crc32> source_crc(report.tracks.size());
    std::vector<Crc32> disc_crc(report.tracks.size());
    const s64 chunk = s64{options.batch_sectors} * sector_samples;
    std::vector<u8> expected(at(chunk));
    std::vector<u8> actual(at(chunk));
    std::vector<u8> again(at(sector_samples));
    // The samples p of the disc that have a source sample p - shift.
    const s64 compare_first = std::max<s64>(report.shift, 0);
    const s64 compare_end = std::min<s64>(total, total + report.shift);

    for (s64 p = 0; p < total; p += chunk) {
        const s64 n = std::min(chunk, total - p);
        auto e = std::span<u8>(expected).first(at(n));
        auto d = std::span<u8>(actual).first(at(n));
        if (auto r = cursor.take(p - report.shift, n, e); !r) {
            return r.error();
        }
        if (auto r = disc.read(p, n, d, false); !r) {
            return r.error();
        }
        for (s64 s = p; s < p + n; s += sector_samples) {
            const s64 lo = std::max(s, compare_first);
            const s64 hi = std::min(s + sector_samples, compare_end);
            if (hi <= lo) {
                continue;
            }
            const auto lba = static_cast<s32>(s / sector_samples);
            const auto t = static_cast<usize>(std::upper_bound(starts.begin(), starts.end(), lba) - starts.begin() - 1);
            auto want = std::span<const u8>(e).subspan(at(lo - p), at(hi - lo));
            auto got = std::span<u8>(d).subspan(at(lo - p), at(hi - lo));
            s64 different = count_different(want, got);
            // Read a sector that does not agree again, with the cache defeated.
            for (int read = 1; different > 0 && read < options.max_reads; ++read) {
                ++report.read_retries;
                auto retry = std::span<u8>(again).first(at(hi - lo));
                if (auto r = disc.read(lo, hi - lo, retry, options.defeat_cache); !r) {
                    return r.error();
                }
                const s64 n_retry = count_different(want, retry);
                if (n_retry < different) {
                    different = n_retry;
                    std::copy(retry.begin(), retry.end(), got.begin());
                }
            }
            source_crc[t].update(want);
            disc_crc[t].update(got);
            if (different > 0) {
                report.tracks[t].different_samples += different;
                report.tracks[t].different_sectors.push_back(lba);
            }
        }
        if (progress && !progress(static_cast<f64>(p + n) / static_cast<f64>(total))) {
            return fail(ErrorCode::conflict, "The verification was cancelled");
        }
    }
    for (usize t = 0; t < report.tracks.size(); ++t) {
        report.tracks[t].source_crc32 = source_crc[t].value();
        report.tracks[t].disc_crc32 = disc_crc[t].value();
    }
    return report;
}

}  // namespace dc::cd
