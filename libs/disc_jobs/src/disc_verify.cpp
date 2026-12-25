// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/hash.hpp>
#include <deckcast/cd/mmc.hpp>
#include <deckcast/cd/toc.hpp>
#include <deckcast/disc_jobs/disc_verify.hpp>

#include <algorithm>
#include <cstdio>
#include <vector>

namespace dc::disc_jobs {

namespace {

/// The stereo samples in one sector.
constexpr s64 kSectorSamples = static_cast<s64>(cd::samples_per_sector);

/// The bytes of one stereo sample.
constexpr s64 kSampleBytes = 4;

/// The sectors of one read when the MD5 needs more of the disc.
constexpr s32 kTopUpSectors = 16;

/// Adds count zero samples to an MD5.
void add_zeros(Md5& md5, s64 count) {
    static const std::vector<u8> zeros(static_cast<usize>(kSectorSamples * kSampleBytes), 0);
    while (count > 0) {
        const s64 n = std::min(count, kSectorSamples);
        md5.update(std::span<const u8>(zeros).first(static_cast<usize>(n * kSampleBytes)));
        count -= n;
    }
}

/// A reader that passes each read to another reader and adds the samples of the disc, with the read
/// offset correction, to an MD5 in order. A read that does not continue the MD5 (a repeated read, or
/// a read of the sectors before) is passed on and not added.
class HashingReader final : public cd::DiscReader {
public:
    /// Makes the reader for a disc of total sectors. It adds the zero samples before the first sector.
    HashingReader(cd::DiscReader& inner, s32 total, int read_offset)
        : inner_(inner), total_(s64{total} * kSectorSamples), read_offset_(read_offset) {
        // Corrected sample p is the raw sample p + read_offset. Raw samples before 0 are zero.
        add_zeros(md5_, std::clamp<s64>(-s64{read_offset}, 0, total_));
        next_ = std::clamp<s64>(read_offset, 0, total_);
        end_ = std::clamp<s64>(total_ + read_offset, 0, total_);
    }

    /// Reads sectors and adds the new samples to the MD5.
    Result<void> read(s32 lba, u32 count, std::span<u8> audio, std::span<u8> c2) override {
        if (auto r = inner_.read(lba, count, audio, c2); !r) {
            return r;
        }
        const s64 first = s64{lba} * kSectorSamples;
        const s64 last = std::min(first + s64{count} * kSectorSamples, end_);
        if (first <= next_ && next_ < last) {
            const auto from = static_cast<usize>((next_ - first) * kSampleBytes);
            const auto size = static_cast<usize>((last - next_) * kSampleBytes);
            md5_.update(std::span<const u8>(audio).subspan(from, size));
            next_ = last;
        }
        return {};
    }

    /// Tells if the inner reader gives C2 pointers.
    [[nodiscard]] bool has_c2() const noexcept override { return inner_.has_c2(); }

    /// Passes the cache defeat to the inner reader.
    void defeat_cache(s32 lba, s32 disc_end) override { inner_.defeat_cache(lba, disc_end); }

    /// Reads the sectors that the MD5 does not have yet, adds the zero samples after the last sector,
    /// and gives the MD5. Call it one time, at the end.
    Result<std::string> finish(const JobControl& control) {
        std::vector<u8> buffer;
        while (next_ < end_) {
            if (control.cancelled()) {
                return fail(ErrorCode::conflict, "The verification was cancelled");
            }
            const auto lba = static_cast<s32>(next_ / kSectorSamples);
            const auto sectors =
                static_cast<u32>(std::min<s64>(kTopUpSectors, (end_ + kSectorSamples - 1) / kSectorSamples - lba));
            buffer.resize(usize{sectors} * static_cast<usize>(kSectorSamples * kSampleBytes));
            if (auto r = read(lba, sectors, buffer, {}); !r) {
                return r.error();
            }
        }
        add_zeros(md5_, total_ - (end_ - std::clamp<s64>(read_offset_, 0, total_)) -
                            std::clamp<s64>(-s64{read_offset_}, 0, total_));
        return md5_.finish_hex();
    }

private:
    cd::DiscReader& inner_;
    s64 total_;        ///< The samples from LBA 0 to the lead-out.
    int read_offset_;  ///< The read offset correction.
    s64 next_{0};      ///< The next raw sample to add.
    s64 end_{0};       ///< The end of the raw samples to add.
    Md5 md5_;
};

/// A source that passes each part to another source and adds it to an MD5.
class HashingSource {
public:
    /// Makes the source for a stream of total bytes.
    HashingSource(const cd::BurnSource& inner, s64 total) : inner_(inner), total_(total) {}

    /// Gives the next bytes of the stream.
    Result<void> operator()(std::span<u8> out) {
        if (auto r = inner_(out); !r) {
            return r;
        }
        md5_.update(out);
        given_ += static_cast<s64>(out.size());
        return {};
    }

    /// Reads the bytes that the MD5 does not have yet and gives the MD5. Call it one time, at the end.
    Result<std::string> finish(const JobControl& control) {
        std::vector<u8> buffer(static_cast<usize>(kTopUpSectors * kSectorSamples * kSampleBytes));
        while (given_ < total_) {
            if (control.cancelled()) {
                return fail(ErrorCode::conflict, "The verification was cancelled");
            }
            const auto n = static_cast<usize>(std::min<s64>(static_cast<s64>(buffer.size()), total_ - given_));
            if (auto r = (*this)(std::span<u8>(buffer).first(n)); !r) {
                return r.error();
            }
        }
        return md5_.finish_hex();
    }

private:
    const cd::BurnSource& inner_;
    s64 total_;
    s64 given_{0};
    Md5 md5_;
};

}  // namespace

/// Tells if the disc is the same as the image, with no shift.
bool DiscVerify::ok() const noexcept {
    return compare.ok() && compare.shift == 0;
}

/// Counts the sectors with different samples.
usize DiscVerify::different_sectors() const noexcept {
    usize n = 0;
    for (const auto& track : compare.tracks) {
        n += track.different_sectors.size();
    }
    return n;
}

/// Compares the disc with the image and calculates the two MD5 values.
Result<DiscVerify> verify_against(cd::DiscReader& reader, const cd::DiscLayout& layout, const cd::BurnSource& source,
                                  const VerifySettings& settings, const JobControl& control) {
    if (settings.read_offset < -cd::max_write_offset || settings.read_offset > cd::max_write_offset) {
        return fail(ErrorCode::invalid_argument, "The read offset must be from -5880 to 5880 samples");
    }
    if (settings.max_reads < 1) {
        return fail(ErrorCode::invalid_argument, "The number of reads must be 1 or more");
    }
    if (auto valid = cd::validate_layout(layout); !valid) {
        return valid.error();
    }
    DiscVerify result;
    result.sectors = cd::layout_sectors(layout);
    HashingReader disc(reader, result.sectors, settings.read_offset);
    HashingSource image(source, s64{result.sectors} * kSectorSamples * kSampleBytes);
    const cd::BurnSource tap = [&image](std::span<u8> out) { return image(out); };

    cd::VerifyOptions options;
    options.read_offset = settings.read_offset;
    options.max_reads = settings.max_reads;
    auto compared = cd::verify_disc(disc, layout, tap, options, [&](f64 p) {
        control.report(0.99 * p);
        return !control.cancelled();
    });
    if (!compared) {
        return compared.error().code == ErrorCode::conflict && control.cancelled()
                   ? fail(ErrorCode::conflict, "The verification was cancelled")
                   : Result<DiscVerify>(compared.error());
    }
    result.compare = std::move(compared.value());
    auto image_md5 = image.finish(control);
    if (!image_md5) {
        return image_md5.error();
    }
    auto disc_md5 = disc.finish(control);
    if (!disc_md5) {
        return disc_md5.error();
    }
    result.image_md5 = std::move(image_md5.value());
    result.disc_md5 = std::move(disc_md5.value());
    control.report(1.0);
    return result;
}

/// Writes the log lines of a verification.
std::vector<std::string> verify_log(const DiscVerify& result, usize max_sectors) {
    std::vector<std::string> lines;
    const usize different = result.different_sectors();
    if (result.ok()) {
        lines.emplace_back("Verify: the disc is the same as the image");
    } else if (!result.compare.shift_found) {
        lines.emplace_back(
            "Verify: the disc is not the same as the image. No shift makes the start of the audio agree");
    } else if (different == 0) {
        lines.emplace_back("Verify: the audio agrees, but it is shifted by " + std::to_string(result.compare.shift) +
                           " samples. Check the write offset and the read offset");
    } else {
        lines.emplace_back("Verify: " + std::to_string(different) + (different == 1 ? " sector is" : " sectors are") +
                           " not the same as the image");
    }
    lines.emplace_back("Shift: " + std::to_string(result.compare.shift) + " samples");
    lines.emplace_back("Repeated reads: " + std::to_string(result.compare.read_retries));
    lines.emplace_back("Image MD5: " + result.image_md5);
    lines.emplace_back("Disc MD5:  " + result.disc_md5);
    for (const auto& track : result.compare.tracks) {
        char crc[64];
        std::snprintf(crc, sizeof crc, "image CRC %08X, disc CRC %08X", static_cast<unsigned>(track.source_crc32),
                      static_cast<unsigned>(track.disc_crc32));
        std::string line = "Track " + std::to_string(track.number) + ": " + crc;
        if (track.ok()) {
            line += ", OK";
        } else {
            const usize count = track.different_sectors.size();
            line += ", " + std::to_string(track.different_samples) + " different samples in " + std::to_string(count) +
                    (count == 1 ? " sector:" : " sectors:");
            const usize shown = std::min(max_sectors, track.different_sectors.size());
            for (usize i = 0; i < shown; ++i) {
                line += " " + cd::format_sector_time(track.different_sectors[i]);
            }
            if (shown < track.different_sectors.size()) {
                line += " and " + std::to_string(track.different_sectors.size() - shown) + " more";
            }
        }
        lines.push_back(std::move(line));
    }
    return lines;
}

}  // namespace dc::disc_jobs
