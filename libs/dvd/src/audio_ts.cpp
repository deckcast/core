// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dvd/audio_ts.hpp>

#include <deckcast/dvd/program_stream.hpp>

#include "bytes.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <optional>
#include <string>
#include <utility>

namespace dc::dvd {
namespace {

/// The sectors of AUDIO_PP.IFO: 8 copies of a 16 KiB block.
constexpr u64 kSamgSectors = 64;
/// The size of one SAMG block.
constexpr usize kSamgBlock = 16'384;
/// The sectors of AUDIO_TS.IFO and of its copy.
constexpr u64 kAmgSectors = 3;
/// The sectors of an ATS_NN_0.IFO file and of its copy.
constexpr u64 kAtsiSectors = 2;
/// The most chapters (tracks) on a disc, as the SAMG header allows.
constexpr usize kMaxChapters = 99;
/// The DVD specification version of the IFO files.
constexpr u32 kSpecVersion = 0x0012;
/// The SCR step of the first packs of a title, in 27 MHz units (observed on discs).
constexpr u64 kFirstScrStep = 43'885;
/// The audio bytes that the SCR can run ahead of the audio, so that the P-STD buffer (10 KiB) is not too full.
constexpr u64 kScrLead = 8'032;
/// The system header of the first pack of a title (observed on discs): the rate bound, the audio bound and the
/// buffer of the audio streams (B8) and of private stream 1 (BD).
constexpr std::array<u8, 18> kSystemHeader{0x00, 0x00, 0x01, 0xbb, 0x00, 0x0c, 0x80, 0xc4, 0xe1,
                                           0x04, 0xa0, 0x7f, 0xb8, 0xc0, 0x40, 0xbd, 0xe0, 0x0a};
/// The downmix coefficient record of an ATS (observed on discs; its meaning is not known).
constexpr std::array<u8, 16> kDownmix{0x00, 0x00, 0x1e, 0xff, 0xff, 0x1e, 0x2d, 0x2d,
                                      0x3c, 0xff, 0xff, 0x3c, 0x4b, 0x4b, 0x00, 0x00};

/// Makes an error of a kind with a message.
Error error(ErrorCode code, std::string message) {
    return Error{code, std::move(message)};
}

/// Gives the code of a sample size: 0 for 16 bits, 2 for 24 bits.
u8 size_code(u32 bits) noexcept {
    return bits == 24 ? 2 : 0;
}

/// Gives the channel assignment code: 0 for mono (C), 1 for stereo (L R).
u8 assignment_code(u32 channels) noexcept {
    return channels == 1 ? 0 : 1;
}

/// Gives a time in samples as PTS ticks, rounded.
u64 to_pts(u64 samples, u32 rate) noexcept {
    return (samples * 90'000 + rate / 2) / rate;
}

/// Puts the samples into LPCM bytes. 16-bit samples are big-endian. 24-bit samples go in groups of two sample frames:
/// the high 16 bits of each sample of the group, then the low 8 bits of each sample (the layout of DVD-Video LPCM;
/// the clean-room note marks the 24-bit order of DVD-Audio as unsure). samples.size() is a whole number of groups.
void pack_samples(std::span<const s32> samples, u32 bits, u32 channels, std::vector<u8>& out) {
    if (bits == 16) {
        for (const s32 v : samples) {
            out.push_back(static_cast<u8>(static_cast<u32>(v) >> 8));
            out.push_back(static_cast<u8>(v));
        }
        return;
    }
    const usize group = 2 * channels;
    for (usize g = 0; g + group <= samples.size(); g += group) {
        for (usize i = 0; i < group; ++i) {
            const auto v = static_cast<u32>(samples[g + i]);
            out.push_back(static_cast<u8>(v >> 16));
            out.push_back(static_cast<u8>(v >> 8));
        }
        for (usize i = 0; i < group; ++i) {
            out.push_back(static_cast<u8>(samples[g + i]));
        }
    }
}

/// Reads LPCM bytes back into samples: the inverse of pack_samples(). Bytes after the last whole group are ignored.
void unpack_samples(std::span<const u8> bytes, u32 bits, u32 channels, std::vector<s32>& out) {
    if (bits == 16) {
        for (usize i = 0; i + 2 <= bytes.size(); i += 2) {
            out.push_back(static_cast<s16>(static_cast<u16>((bytes[i] << 8) | bytes[i + 1])));
        }
        return;
    }
    const usize group = 2 * channels;
    const usize size = group * 3;
    for (usize g = 0; g + size <= bytes.size(); g += size) {
        for (usize i = 0; i < group; ++i) {
            const u32 v = (static_cast<u32>(bytes[g + 2 * i]) << 24) | (static_cast<u32>(bytes[g + 2 * i + 1]) << 16) |
                          (static_cast<u32>(bytes[g + 2 * group + i]) << 8);
            out.push_back(static_cast<s32>(v) >> 8);
        }
    }
}

/// Gives the name of a file of a title set: ATS_<set>_<part>.<ext>, with the set in two digits.
std::string ats_name(usize set, usize part, const char* ext) {
    std::string name = "ATS_";
    name += static_cast<char>('0' + set / 10 % 10);
    name += static_cast<char>('0' + set % 10);
    name += '_';
    name += std::to_string(part);
    name += '.';
    name += ext;
    return name;
}

/// Writes bytes to a new file. It fails with io when the file cannot be written.
Result<void> write_file(const std::filesystem::path& file, std::span<const u8> bytes) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!out) {
        return error(ErrorCode::io, "Cannot write " + file.string());
    }
    return {};
}

/// Writes the AOB files of one title set while the audio comes in: it makes the packs and starts a new file every
/// kAobMaxSectors sectors.
class AobWriter {
public:
    /// Uses the folder, the title set number and the format.
    AobWriter(std::filesystem::path folder, usize set, const DvdAudioFormat& format)
        : folder_(std::move(folder)),
          set_(set),
          format_(format),
          bps_(dvd_audio_bytes_per_second(format)),
          frame_(dvd_audio_frame_bytes(format)) {}

    /// Adds LPCM bytes of the title and writes each pack that is full.
    Result<void> add(std::span<const u8> bytes) {
        pending_.erase(pending_.begin(), pending_.begin() + static_cast<std::ptrdiff_t>(head_));
        head_ = 0;
        pending_.insert(pending_.end(), bytes.begin(), bytes.end());
        while (pending_.size() - head_ >= room(packs_ == 0)) {
            if (auto r = put_pack(room(packs_ == 0)); !r) {
                return r;
            }
        }
        return {};
    }

    /// Pads the audio to a whole frame and writes the last packs.
    Result<void> finish() {
        const u64 total = pos_ + pending_.size() - head_;
        pending_.resize(pending_.size() + static_cast<usize>((frame_ - total % frame_) % frame_), 0);
        while (head_ < pending_.size()) {
            if (auto r = put_pack(std::min(room(packs_ == 0), pending_.size() - head_)); !r) {
                return r;
            }
        }
        out_.close();
        if (!out_) {
            return error(ErrorCode::io, "Cannot write the AOB files.");
        }
        return {};
    }

    /// Gives the pack that holds a byte of the title.
    [[nodiscard]] u64 sector_of(u64 byte) const noexcept {
        const u64 first = room(true);
        return byte < first ? 0 : 1 + (byte - first) / room(false);
    }

    /// Gives the sectors of each AOB file.
    [[nodiscard]] const std::vector<u64>& files() const noexcept { return file_sectors_; }
    /// Gives all packs.
    [[nodiscard]] u64 packs() const noexcept { return packs_; }

private:
    /// Gives the audio bytes of the first pack or of the next packs.
    [[nodiscard]] usize room(bool first) const noexcept {
        PrivatePackOptions options;
        options.substream_header.resize(first ? 15 : 12);
        options.pts = 0;
        if (first) {
            options.system_header.assign(kSystemHeader.begin(), kSystemHeader.end());
            options.pstd_buffer = 10;
        }
        return first_private_pack_room(options);
    }

    /// Writes one pack with the next n audio bytes.
    Result<void> put_pack(usize n) {
        const bool first = packs_ == 0;
        const u64 off = (frame_ - pos_ % frame_) % frame_;  // The first whole frame in the pack.
        const u8 header = first ? 11 : 8;
        PrivatePackOptions options;
        options.substream_header = {0xa0,
                                    static_cast<u8>(packs_ & 0x1f),
                                    0x00,
                                    header,
                                    0x00,
                                    0x00,
                                    static_cast<u8>(format_.channels <= 2 ? 0x10 : 0x00),
                                    static_cast<u8>((size_code(format_.bits) << 4) | 0x0f),
                                    static_cast<u8>((dvd_audio_rate_code(format_.sample_rate) << 4) | 0x0f),
                                    0x00,
                                    assignment_code(format_.channels),
                                    0x80};
        options.substream_header.resize(4U + header, 0);
        if (off < n) {
            detail::put16(options.substream_header.data() + 4, static_cast<u32>(header - 1 + off));
            options.pts = static_cast<s64>(kDvdAudioFirstPts + ((pos_ + off) * 90'000 + bps_ / 2) / bps_);
        }
        if (first) {
            options.system_header.assign(kSystemHeader.begin(), kSystemHeader.end());
            options.pstd_buffer = 10;
        }
        options.scr = static_cast<s64>(scr_ / 300);
        options.mux_rate = 25'200;
        auto packs = private_stream_packs(std::span<const u8>(pending_.data() + head_, n), options);
        // put_pack_header() writes no SCR extension, so add it (9 bits) for the exact 27 MHz clock.
        Pack& pack = packs.front();
        const auto ext = static_cast<u32>(scr_ % 300);
        pack[8] = static_cast<u8>((pack[8] & 0xfc) | ((ext >> 7) & 0x03));
        pack[9] = static_cast<u8>(((ext << 1) & 0xfe) | 0x01);
        if (!out_.is_open() || in_file_ == kAobMaxSectors) {
            if (auto r = next_file(); !r) {
                return r;
            }
        }
        out_.write(reinterpret_cast<const char*>(pack.data()), static_cast<std::streamsize>(pack.size()));
        if (!out_) {
            return error(ErrorCode::io, "Cannot write the AOB files.");
        }
        ++in_file_;
        ++file_sectors_.back();
        head_ += n;
        pos_ += n;
        ++packs_;
        // The next SCR: the first packs come at a fixed step, then the clock follows the audio with a lead.
        const u64 follow = pos_ > kScrLead ? ((pos_ - kScrLead) * 27'000'000 + bps_ / 2) / bps_ : 0;
        const u64 step = packs_ <= 3 ? packs_ * kFirstScrStep : 0;
        scr_ = std::max({scr_ + 1, follow, step});
        return {};
    }

    /// Closes the current AOB file and opens the next one.
    Result<void> next_file() {
        out_.close();
        const auto name = ats_name(set_, file_sectors_.size() + 1, "AOB");
        if (file_sectors_.size() == 9) {
            return error(ErrorCode::invalid_argument, "A group needs more than 9 AOB files.");
        }
        out_.open(folder_ / name, std::ios::binary | std::ios::trunc);
        if (!out_) {
            return error(ErrorCode::io, "Cannot write " + (folder_ / name).string());
        }
        file_sectors_.push_back(0);
        in_file_ = 0;
        return {};
    }

    std::filesystem::path folder_;   ///< The AUDIO_TS folder.
    usize set_;                      ///< The title set number.
    DvdAudioFormat format_;          ///< The format.
    u64 bps_;                        ///< The bytes of one second.
    u64 frame_;                      ///< The bytes of one frame.
    std::vector<u8> pending_;        ///< The audio bytes that are not in a pack yet, from head_.
    usize head_{0};                  ///< The first byte of pending_ that is not in a pack.
    u64 pos_{0};                     ///< The audio bytes in packs.
    u64 packs_{0};                   ///< The packs written.
    u64 scr_{0};                     ///< The SCR of the next pack, in 27 MHz units.
    std::ofstream out_;              ///< The current AOB file.
    u64 in_file_{0};                 ///< The packs in the current file.
    std::vector<u64> file_sectors_;  ///< The sectors of each AOB file.
};

/// Puts the bytes of a format into an IFO record: the size byte, the rate byte, the channel byte.
void put_format(u8* p, const DvdAudioFormat& f) noexcept {
    p[0] = static_cast<u8>((size_code(f.bits) << 4) | 0x0f);
    p[1] = static_cast<u8>((dvd_audio_rate_code(f.sample_rate) << 4) | 0x0f);
    p[2] = assignment_code(f.channels);
}

/// Makes ATS_NN_0.IFO: the title set table, the format of the title, the downmix record, and the title table with
/// the tracks and their sectors.
std::vector<u8> make_atsi(const DvdAudioGroup& group, const std::vector<AudioTsTrack>& tracks, u64 aob_sectors) {
    std::vector<u8> f(kAtsiSectors * kPackBytes, 0);
    u8* p = f.data();
    std::memcpy(p, "DVDAUDIO-ATS", 12);
    detail::put32(p + 12, static_cast<u32>(kAtsiSectors + aob_sectors + kAtsiSectors - 1));
    detail::put32(p + 28, static_cast<u32>(kAtsiSectors - 1));
    detail::put16(p + 32, kSpecVersion);
    detail::put32(p + 128, 0x07ff);
    detail::put32(p + 196, static_cast<u32>(kAtsiSectors));
    detail::put32(p + 204, 1);
    put_format(p + 256 + 2, group.format);
    std::memcpy(p + 384, kDownmix.data(), kDownmix.size());

    u8* t = p + kPackBytes;
    const usize n = tracks.size();
    detail::put16(t, 1);
    const usize title = 8 + 8;
    // The title record has a 16-byte header: the tracks at 2, the cells at 3, the length at 4, the place of the
    // track records at 10 (16), the place of the cell (sector) records at 12, and of the still picture table at 14
    // (0: none). The track records follow the header.
    constexpr usize kTitleHeader = 16;
    const usize timestamps = title + kTitleHeader;
    const usize pointers = timestamps + 20 * n;
    const usize end = pointers + 12 * n;
    detail::put32(t + 4, static_cast<u32>(end - 1));
    detail::put16(t + 8, 0x8100);
    detail::put32(t + 12, static_cast<u32>(title));
    u64 length = 0;
    for (const auto& tr : tracks) {
        length += tr.length_pts;
    }
    detail::put16(t + title + 2, static_cast<u32>((n << 8) | n));
    detail::put32(t + title + 4, static_cast<u32>(length));
    detail::put16(t + title + 10, static_cast<u32>(kTitleHeader));
    detail::put16(t + title + 12, static_cast<u32>(pointers - title));
    for (usize i = 0; i < n; ++i) {
        u8* r = t + timestamps + 20 * i;
        detail::put16(r, i == 0 ? 0xc010 : 0x0010);
        r[4] = static_cast<u8>(i + 1);
        detail::put32(r + 6, static_cast<u32>(tracks[i].first_pts));
        detail::put32(r + 10, static_cast<u32>(tracks[i].length_pts));
        u8* s = t + pointers + 12 * i;
        detail::put32(s, 0x01000000);
        detail::put32(s + 4, static_cast<u32>(tracks[i].first_sector));
        detail::put32(s + 8, static_cast<u32>(tracks[i].last_sector));
    }
    return f;
}

/// Puts the title table of sector 2 or 3 of AUDIO_TS.IFO: one record for each group (one title each).
void put_amg_titles(u8* t, const std::vector<DvdAudioGroup>& groups,
                    const std::vector<std::vector<AudioTsTrack>>& tracks, const std::vector<u64>& atsi_sectors) {
    detail::put16(t, static_cast<u32>(groups.size()));
    detail::put16(t + 2, static_cast<u32>(4 + 14 * groups.size() - 1));
    for (usize g = 0; g < groups.size(); ++g) {
        u8* r = t + 4 + 14 * g;
        r[0] = static_cast<u8>(0x80 | (g + 1));
        r[1] = static_cast<u8>(tracks[g].size());
        u64 length = 0;
        for (const auto& tr : tracks[g]) {
            length += tr.length_pts;
        }
        detail::put32(r + 4, static_cast<u32>(length));
        r[8] = static_cast<u8>(g + 1);
        r[9] = 1;
        detail::put32(r + 10, static_cast<u32>(atsi_sectors[g]));
    }
}

/// Makes AUDIO_TS.IFO: the manager table and the two title tables.
std::vector<u8> make_amgi(const std::vector<DvdAudioGroup>& groups,
                          const std::vector<std::vector<AudioTsTrack>>& tracks, const std::vector<u64>& atsi_sectors) {
    std::vector<u8> f(kAmgSectors * kPackBytes, 0);
    u8* p = f.data();
    std::memcpy(p, "DVDAUDIO-AMG", 12);
    detail::put32(p + 12, static_cast<u32>(2 * kAmgSectors - 1));
    detail::put32(p + 28, static_cast<u32>(kAmgSectors - 1));
    detail::put16(p + 32, kSpecVersion);
    detail::put16(p + 38, 1);
    detail::put16(p + 40, 1);
    p[42] = 1;
    p[63] = static_cast<u8>(groups.size());
    detail::put32(p + 128, 0x07ff);
    put_amg_titles(p + kPackBytes, groups, tracks, atsi_sectors);
    put_amg_titles(p + 2 * kPackBytes, groups, tracks, atsi_sectors);
    return f;
}

/// Makes AUDIO_PP.IFO: the header and one record for each track, in 8 copies.
std::vector<u8> make_samg(const std::vector<DvdAudioGroup>& groups,
                          const std::vector<std::vector<AudioTsTrack>>& tracks, const std::vector<u64>& aob_starts) {
    std::vector<u8> block(kSamgBlock, 0);
    std::memcpy(block.data(), "DVDAUDIOSAPP", 12);
    usize count = 0;
    for (usize g = 0; g < groups.size(); ++g) {
        for (usize i = 0; i < tracks[g].size(); ++i) {
            u8* r = block.data() + 16 + 52 * count++;
            r[2] = static_cast<u8>(g + 1);
            r[3] = static_cast<u8>(i + 1);
            detail::put32(r + 4, static_cast<u32>(tracks[g][i].first_pts));
            detail::put32(r + 8, static_cast<u32>(tracks[g][i].length_pts));
            r[16] = i == 0 ? 0xc8 : 0x48;
            r[17] = static_cast<u8>((size_code(groups[g].format.bits) << 4) | 0x0f);
            r[18] = static_cast<u8>((dvd_audio_rate_code(groups[g].format.sample_rate) << 4) | 0x0f);
            r[19] = assignment_code(groups[g].format.channels);
            detail::put32(r + 40, static_cast<u32>(aob_starts[g] + tracks[g][i].first_sector));
            detail::put32(r + 44, static_cast<u32>(aob_starts[g] + tracks[g][i].first_sector));
            detail::put32(r + 48, static_cast<u32>(aob_starts[g] + tracks[g][i].last_sector));
        }
    }
    detail::put16(block.data() + 12, static_cast<u32>(count));
    detail::put16(block.data() + 14, kSpecVersion);
    std::vector<u8> f;
    f.reserve(kSamgSectors * kPackBytes);
    for (usize c = 0; c < kSamgSectors * kPackBytes / kSamgBlock; ++c) {
        f.insert(f.end(), block.begin(), block.end());
    }
    return f;
}

}  // namespace

/// Checks the rate, the bits and the channels.
bool is_valid_dvd_audio_format(const DvdAudioFormat& format) noexcept {
    return dvd_audio_rate_code(format.sample_rate) != 15 && (format.bits == 16 || format.bits == 24) &&
           (format.channels == 1 || format.channels == 2);
}

/// Gives 40 samples for each multiple of 44.1 or 48 kHz.
u32 dvd_audio_frame_samples(u32 sample_rate) noexcept {
    const u32 base = sample_rate % 44'100 == 0 ? 44'100 : 48'000;
    return 40 * (sample_rate / base);
}

/// Multiplies the frame samples by the channels and the bytes of a sample.
u32 dvd_audio_frame_bytes(const DvdAudioFormat& format) noexcept {
    return dvd_audio_frame_samples(format.sample_rate) * format.channels * format.bits / 8;
}

/// Multiplies the rate by the channels and the bytes of a sample.
u64 dvd_audio_bytes_per_second(const DvdAudioFormat& format) noexcept {
    return u64{format.sample_rate} * format.channels * format.bits / 8;
}

/// Gives the code of the LPCM header.
u8 dvd_audio_rate_code(u32 sample_rate) noexcept {
    switch (sample_rate) {
        case 48'000: return 0;
        case 96'000: return 1;
        case 192'000: return 2;
        case 44'100: return 8;
        case 88'200: return 9;
        case 176'400: return 10;
        default: return 15;
    }
}

/// Checks the groups, writes the AOB files of each group as the audio comes in, then the IFO files and their copies.
Result<AudioTsReport> write_audio_ts(const std::filesystem::path& folder, const std::vector<DvdAudioGroup>& groups,
                                     const DvdAudioReadFn& read, u64 first_sector, const DvdAudioProgressFn& progress,
                                     const std::atomic<bool>* cancel) {
    if (groups.empty() || groups.size() > 9) {
        return error(ErrorCode::invalid_argument, "A DVD-Audio disc needs 1 to 9 groups.");
    }
    usize chapters = 0;
    u64 total = 0;
    for (const auto& g : groups) {
        if (!is_valid_dvd_audio_format(g.format)) {
            return error(ErrorCode::invalid_argument, "A group has a format that DVD-Audio LPCM cannot hold.");
        }
        if (g.tracks.empty() || g.tracks.size() > 99) {
            return error(ErrorCode::invalid_argument, "A group needs 1 to 99 tracks.");
        }
        for (const auto& t : g.tracks) {
            if (t.samples == 0) {
                return error(ErrorCode::invalid_argument, "A track has no samples.");
            }
            total += t.samples;
        }
        chapters += g.tracks.size();
    }
    if (chapters > kMaxChapters) {
        return error(ErrorCode::invalid_argument, "A DVD-Audio disc has at most 99 tracks.");
    }
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);

    AudioTsReport report;
    report.tracks.resize(groups.size());
    std::vector<std::vector<u64>> aob_files(groups.size());
    u64 done = 0;
    std::vector<s32> samples;
    std::vector<u8> bytes;
    for (usize g = 0; g < groups.size(); ++g) {
        const auto& group = groups[g];
        const u32 ch = group.format.channels;
        AobWriter writer(folder, g + 1, group.format);
        const u64 bytes_per_sample = u64{ch} * group.format.bits / 8;
        u64 start = 0;           // The first sample of the track in the title.
        std::vector<s32> carry;  // A sample frame that waits for its pair (24 bits).
        for (usize t = 0; t < group.tracks.size(); ++t) {
            const u64 count = group.tracks[t].samples;
            for (u64 at = 0; at < count;) {
                if (cancel != nullptr && cancel->load()) {
                    return error(ErrorCode::conflict, "The DVD-Audio write was cancelled.");
                }
                const u64 n = std::min<u64>(count - at, 4800);
                samples.assign(carry.begin(), carry.end());
                const usize old = samples.size();
                samples.resize(old + static_cast<usize>(n * ch));
                if (auto r = read(g, t, std::span<s32>(samples).subspan(old)); !r) {
                    return r.error();
                }
                const usize whole = group.format.bits == 24 ? samples.size() / (2 * ch) * (2 * ch) : samples.size();
                carry.assign(samples.begin() + static_cast<std::ptrdiff_t>(whole), samples.end());
                bytes.clear();
                pack_samples(std::span<const s32>(samples).first(whole), group.format.bits, ch, bytes);
                if (auto r = writer.add(bytes); !r) {
                    return r.error();
                }
                at += n;
                done += n;
                if (progress) {
                    progress(done, total);
                }
            }
            AudioTsTrack tr;
            tr.first_pts = kDvdAudioFirstPts + to_pts(start, group.format.sample_rate);
            tr.length_pts = to_pts(start + count, group.format.sample_rate) - to_pts(start, group.format.sample_rate);
            tr.first_sector = writer.sector_of(start * bytes_per_sample);
            tr.last_sector = writer.sector_of((start + count) * bytes_per_sample - 1);
            report.tracks[g].push_back(tr);
            start += count;
        }
        if (!carry.empty()) {
            carry.resize(2 * ch, 0);
            bytes.clear();
            pack_samples(carry, group.format.bits, ch, bytes);
            if (auto r = writer.add(bytes); !r) {
                return r.error();
            }
        }
        if (auto r = writer.finish(); !r) {
            return r.error();
        }
        aob_files[g] = writer.files();
    }

    // The layout: AUDIO_PP.IFO, AUDIO_TS.IFO, AUDIO_TS.BUP, then for each group its IFO, its AOBs and its BUP.
    std::vector<u64> atsi_from_amg(groups.size());
    std::vector<u64> aob_starts(groups.size());
    u64 at = kSamgSectors + 2 * kAmgSectors;
    for (usize g = 0; g < groups.size(); ++g) {
        atsi_from_amg[g] = at - kSamgSectors;
        aob_starts[g] = first_sector + at + kAtsiSectors;
        u64 aob = 0;
        for (const u64 s : aob_files[g]) {
            aob += s;
        }
        at += 2 * kAtsiSectors + aob;
    }
    const auto samg = make_samg(groups, report.tracks, aob_starts);
    const auto amgi = make_amgi(groups, report.tracks, atsi_from_amg);
    for (const auto& [name, data] :
         {std::pair{"AUDIO_PP.IFO", &samg}, std::pair{"AUDIO_TS.IFO", &amgi}, std::pair{"AUDIO_TS.BUP", &amgi}}) {
        if (auto r = write_file(folder / name, *data); !r) {
            return r.error();
        }
        report.files.push_back({name, data->size() / kPackBytes});
    }
    for (usize g = 0; g < groups.size(); ++g) {
        u64 aob = 0;
        for (const u64 s : aob_files[g]) {
            aob += s;
        }
        const auto atsi = make_atsi(groups[g], report.tracks[g], aob);
        auto name = ats_name(g + 1, 0, "IFO");
        if (auto r = write_file(folder / name, atsi); !r) {
            return r.error();
        }
        report.files.push_back({name, kAtsiSectors});
        for (usize m = 0; m < aob_files[g].size(); ++m) {
            report.files.push_back({ats_name(g + 1, m + 1, "AOB"), aob_files[g][m]});
        }
        name = ats_name(g + 1, 0, "BUP");
        if (auto r = write_file(folder / name, atsi); !r) {
            return r.error();
        }
        report.files.push_back({name, kAtsiSectors});
    }
    for (const auto& f : report.files) {
        report.sectors += f.sectors;
    }
    return report;
}

/// Finds the first sector of the first AOB file of each group from the files of the report, then writes the file.
Result<void> write_audio_pp(const std::filesystem::path& folder, const std::vector<DvdAudioGroup>& groups,
                            const AudioTsReport& report, u64 first_sector) {
    if (report.tracks.size() != groups.size()) {
        return error(ErrorCode::invalid_argument, "The report does not belong to the groups.");
    }
    std::vector<u64> aob_starts(groups.size(), 0);
    u64 at = first_sector;
    for (const auto& f : report.files) {
        for (usize g = 0; g < groups.size(); ++g) {
            if (f.name == ats_name(g + 1, 1, "AOB")) {
                aob_starts[g] = at;
            }
        }
        at += f.sectors;
    }
    return write_file(folder / "AUDIO_PP.IFO", make_samg(groups, report.tracks, aob_starts));
}

/// Walks the packs, takes the audio bytes of each LPCM packet, then decodes them.
Result<AobAudio> read_aob_lpcm(std::span<const u8> bytes) {
    if (bytes.empty() || bytes.size() % kPackBytes != 0) {
        return error(ErrorCode::invalid_argument, "AOB data is not whole 2048-byte packs.");
    }
    AobAudio audio;
    std::optional<DvdAudioFormat> format;
    std::vector<u8> lpcm;
    for (usize at = 0; at < bytes.size(); at += kPackBytes) {
        const u8* p = bytes.data() + at;
        if (detail::get32(p) != 0x000001ba) {
            return error(ErrorCode::invalid_argument, "A pack has no pack header.");
        }
        usize i = kPackHeaderBytes + (p[13] & 0x07);
        while (i + 6 <= kPackBytes && detail::get32(p + i) >> 8 == 0x000001 && p[i + 3] != kPrivateStream1) {
            i += 6 + detail::get16(p + i + 4);  // The system header or another packet.
        }
        if (i + 9 > kPackBytes || p[i + 3] != kPrivateStream1) {
            continue;
        }
        const usize end = i + 6 + detail::get16(p + i + 4);
        if (end > kPackBytes) {
            return error(ErrorCode::invalid_argument, "A PES packet is longer than its pack.");
        }
        if ((p[i + 7] & 0x80) != 0 && audio.samples.empty() && lpcm.empty()) {
            audio.first_pts = static_cast<u64>(detail::get_pts(p + i + 9));
        }
        const usize sub = i + 9 + p[i + 8];
        if (sub + 4 > end) {
            return error(ErrorCode::invalid_argument, "A PES packet has no sub-stream header.");
        }
        if (p[sub] == 0xa1) {
            return error(ErrorCode::unsupported, "The AOB has MLP audio.");
        }
        if (p[sub] != 0xa0) {
            continue;
        }
        const usize data = sub + 4 + p[sub + 3];
        if (data > end || p[sub + 3] < 8) {
            return error(ErrorCode::invalid_argument, "An LPCM header is too short.");
        }
        DvdAudioFormat f;
        const u8 size = p[sub + 7] >> 4;
        f.bits = size == 0 ? 16 : size == 1 ? 20 : 24;
        const u8 rate = p[sub + 8] >> 4;
        constexpr std::array<u32, 11> kRates{48'000, 96'000, 192'000, 0, 0, 0, 0, 0, 44'100, 88'200, 176'400};
        f.sample_rate = rate < kRates.size() ? kRates[rate] : 0;
        f.channels = p[sub + 10] == 0 ? 1 : 2;
        if (!is_valid_dvd_audio_format(f) || p[sub + 10] > 1) {
            return error(ErrorCode::unsupported, "The AOB has an LPCM format that this reader does not decode.");
        }
        if (format && *format != f) {
            return error(ErrorCode::unsupported, "The LPCM format changes in the AOB.");
        }
        format = f;
        lpcm.insert(lpcm.end(), p + data, p + end);
    }
    if (!format) {
        return error(ErrorCode::invalid_argument, "The AOB has no LPCM packets.");
    }
    audio.format = *format;
    unpack_samples(lpcm, format->bits, format->channels, audio.samples);
    return audio;
}

}  // namespace dc::dvd
