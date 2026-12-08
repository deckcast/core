// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/cd/crc.hpp>
#include <deckcast/cd/verify.hpp>

#include <algorithm>
#include <cstring>
#include <optional>

namespace dc::cd {

namespace {

/// The bytes of one stereo sample.
constexpr std::int64_t sample_bytes = 4;

/// The samples of one sector, as a signed value.
constexpr std::int64_t sector_samples = static_cast<std::int64_t>(samples_per_sector);

/// The largest max_shift: 10 times the largest write offset.
constexpr int shift_limit = 10 * max_write_offset;

/// Divides and rounds toward minus infinity.
constexpr std::int64_t floor_div(std::int64_t a, std::int64_t b) noexcept {
    return a >= 0 ? a / b : -((-a + b - 1) / b);
}

/// Gives the byte index of a sample in a buffer.
constexpr std::size_t at(std::int64_t sample) noexcept {
    return static_cast<std::size_t>(sample * sample_bytes);
}

/// Reads samples of the disc with the read offset correction. Samples outside the audio of the
/// disc are zero and are not read.
class DiscSamples {
public:
    /// Makes a sample reader for a disc of total_sectors sectors.
    DiscSamples(SectorReader& reader, std::int32_t total_sectors, int read_offset)
        : reader_(reader), total_sectors_(total_sectors), read_offset_(read_offset) {}

    /// Reads count samples from the corrected sample first into out (count * 4 bytes). With
    /// defeat, it first makes the drive read the sectors from the disc again.
    Result<void> read(std::int64_t first, std::int64_t count, std::span<std::uint8_t> out, bool defeat) {
        std::fill(out.begin(), out.end(), std::uint8_t{0});
        const std::int64_t raw = first + read_offset_;
        const std::int64_t lo = std::max<std::int64_t>(floor_div(raw, sector_samples), 0);
        const std::int64_t hi = std::min<std::int64_t>(floor_div(raw + count - 1, sector_samples), total_sectors_ - 1);
        if (count <= 0 || hi < lo) {
            return {};
        }
        const auto lba = static_cast<std::int32_t>(lo);
        const auto sectors = static_cast<std::uint32_t>(hi - lo + 1);
        if (defeat) {
            reader_.defeat_cache(lba, total_sectors_);
        }
        buffer_.resize(std::size_t{sectors} * sector_bytes);
        if (auto r = reader_.read(lba, sectors, buffer_, {}); !r) {
            return r;
        }
        // Copy the samples of the buffer that are in the asked range.
        const std::int64_t buffer_first = lo * sector_samples;
        const std::int64_t buffer_end = buffer_first + std::int64_t{sectors} * sector_samples;
        const std::int64_t from = std::max(raw, buffer_first);
        const std::int64_t to = std::min(raw + count, buffer_end);
        if (to > from) {
            std::memcpy(out.data() + at(from - raw), buffer_.data() + at(from - buffer_first), at(to - from));
        }
        return {};
    }

private:
    SectorReader& reader_;
    std::int32_t total_sectors_;
    int read_offset_;
    std::vector<std::uint8_t> buffer_;
};

/// Gives the samples of the source stream in increasing order. It keeps the start of the stream
/// that the shift search reads, so that the comparison can use it again. Samples outside the stream
/// are zero.
class SourceCursor {
public:
    /// Makes a cursor for a source of total samples.
    SourceCursor(const BurnSource& source, std::int64_t total) : source_(source), total_(total) {}

    /// Reads the stream until the first sample that is not zero, and keeps that sample and the next
    /// probe - 1 samples. It gives the index of that sample, or -1 when the stream is silence.
    Result<std::int64_t> prime(std::int64_t probe) {
        std::vector<std::uint8_t> chunk;
        while (stream_pos_ < total_) {
            const std::int64_t n = std::min<std::int64_t>(sector_samples * 16, total_ - stream_pos_);
            chunk.resize(at(n));
            if (auto r = source_(chunk); !r) {
                return r.error();
            }
            stream_pos_ += n;
            std::size_t skip = 0;
            if (kept_.empty()) {
                // Find the first sample that is not zero. The samples before it are not kept.
                while (skip < chunk.size() && chunk[skip] == 0 && chunk[skip + 1] == 0 && chunk[skip + 2] == 0 &&
                       chunk[skip + 3] == 0) {
                    skip += 4;
                }
                zero_prefix_ += static_cast<std::int64_t>(skip) / sample_bytes;
            }
            kept_.insert(kept_.end(), chunk.begin() + static_cast<std::ptrdiff_t>(skip), chunk.end());
            if (!kept_.empty() && static_cast<std::int64_t>(kept_.size()) >= probe * sample_bytes) {
                break;
            }
        }
        return kept_.empty() ? std::int64_t{-1} : zero_prefix_;
    }

    /// Gives the kept samples, from the first sample that is not zero.
    [[nodiscard]] std::span<const std::uint8_t> kept() const noexcept { return kept_; }

    /// Gives count samples from the sample first into out. Each call must start at or after the
    /// end of the call before.
    Result<void> take(std::int64_t first, std::int64_t count, std::span<std::uint8_t> out) {
        std::fill(out.begin(), out.end(), std::uint8_t{0});
        const std::int64_t kept_end = zero_prefix_ + static_cast<std::int64_t>(kept_.size()) / sample_bytes;
        for (std::int64_t i = std::max<std::int64_t>(first, 0); i < std::min(first + count, total_);) {
            if (i < zero_prefix_) {
                i = std::min(zero_prefix_, first + count);
            } else if (i < kept_end) {
                const std::int64_t n = std::min(kept_end, first + count) - i;
                std::memcpy(out.data() + at(i - first), kept_.data() + at(i - zero_prefix_), at(n));
                i += n;
            } else {
                // Skip the stream to i, then read from the stream.
                while (stream_pos_ < i) {
                    const std::int64_t n = std::min<std::int64_t>(i - stream_pos_, sector_samples * 16);
                    scratch_.resize(at(n));
                    if (auto r = source_(scratch_); !r) {
                        return r;
                    }
                    stream_pos_ += n;
                }
                const std::int64_t n = std::min(first + count, total_) - i;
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
    std::int64_t total_;
    std::int64_t stream_pos_{0};   ///< The next sample that the source gives.
    std::int64_t zero_prefix_{0};  ///< The samples of silence before the kept samples.
    std::vector<std::uint8_t> kept_;
    std::vector<std::uint8_t> scratch_;
};

/// Finds the shift of the disc audio against the probe that starts at the source sample first.
/// It tries the shifts in order of size (0, 1, -1, 2, -2 ...) and gives the first that matches.
Result<std::optional<int>> find_shift(DiscSamples& disc, std::int64_t first, std::span<const std::uint8_t> probe,
                                      int max_shift, std::int64_t total) {
    const std::int64_t probe_samples = static_cast<std::int64_t>(probe.size()) / sample_bytes;
    const std::int64_t window_first = first - max_shift;
    const std::int64_t window_count = probe_samples + 2 * std::int64_t{max_shift};
    std::vector<std::uint8_t> window(at(window_count));
    if (auto r = disc.read(window_first, window_count, window, false); !r) {
        return r.error();
    }
    for (int k = 0; k <= 2 * max_shift; ++k) {
        const int shift = (k % 2 == 1) ? (k + 1) / 2 : -(k / 2);
        const std::int64_t start = first + shift;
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
std::int64_t count_different(std::span<const std::uint8_t> a, std::span<const std::uint8_t> b) noexcept {
    std::int64_t n = 0;
    for (std::size_t i = 0; i + 4 <= a.size(); i += 4) {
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
    const std::int32_t total_sectors = layout_sectors(layout);
    const std::int64_t total = std::int64_t{total_sectors} * sector_samples;
    const std::vector<std::int32_t> starts = layout_track_starts(layout);

    VerifyReport report;
    for (std::size_t t = 0; t < starts.size(); ++t) {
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
        auto shift =
            find_shift(disc, first.value(),
                       cursor.kept().first(std::min<std::size_t>(cursor.kept().size(), at(options.probe_samples))),
                       options.max_shift, total);
        if (!shift) {
            return shift.error();
        }
        report.shift_found = shift.value().has_value();
        report.shift = shift.value().value_or(0);
    }

    std::vector<Crc32> source_crc(report.tracks.size());
    std::vector<Crc32> disc_crc(report.tracks.size());
    const std::int64_t chunk = std::int64_t{options.batch_sectors} * sector_samples;
    std::vector<std::uint8_t> expected(at(chunk));
    std::vector<std::uint8_t> actual(at(chunk));
    std::vector<std::uint8_t> again(at(sector_samples));
    // The samples p of the disc that have a source sample p - shift.
    const std::int64_t compare_first = std::max<std::int64_t>(report.shift, 0);
    const std::int64_t compare_end = std::min<std::int64_t>(total, total + report.shift);

    for (std::int64_t p = 0; p < total; p += chunk) {
        const std::int64_t n = std::min(chunk, total - p);
        auto e = std::span<std::uint8_t>(expected).first(at(n));
        auto d = std::span<std::uint8_t>(actual).first(at(n));
        if (auto r = cursor.take(p - report.shift, n, e); !r) {
            return r.error();
        }
        if (auto r = disc.read(p, n, d, false); !r) {
            return r.error();
        }
        for (std::int64_t s = p; s < p + n; s += sector_samples) {
            const std::int64_t lo = std::max(s, compare_first);
            const std::int64_t hi = std::min(s + sector_samples, compare_end);
            if (hi <= lo) {
                continue;
            }
            const auto lba = static_cast<std::int32_t>(s / sector_samples);
            const auto t =
                static_cast<std::size_t>(std::upper_bound(starts.begin(), starts.end(), lba) - starts.begin() - 1);
            auto want = std::span<const std::uint8_t>(e).subspan(at(lo - p), at(hi - lo));
            auto got = std::span<std::uint8_t>(d).subspan(at(lo - p), at(hi - lo));
            std::int64_t different = count_different(want, got);
            // Read a sector that does not agree again, with the cache defeated.
            for (int read = 1; different > 0 && read < options.max_reads; ++read) {
                ++report.read_retries;
                auto retry = std::span<std::uint8_t>(again).first(at(hi - lo));
                if (auto r = disc.read(lo, hi - lo, retry, options.defeat_cache); !r) {
                    return r.error();
                }
                const std::int64_t n_retry = count_different(want, retry);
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
        if (progress && !progress(static_cast<double>(p + n) / static_cast<double>(total))) {
            return fail(ErrorCode::conflict, "The verification was cancelled");
        }
    }
    for (std::size_t t = 0; t < report.tracks.size(); ++t) {
        report.tracks[t].source_crc32 = source_crc[t].value();
        report.tracks[t].disc_crc32 = disc_crc[t].value();
    }
    return report;
}

}  // namespace dc::cd
