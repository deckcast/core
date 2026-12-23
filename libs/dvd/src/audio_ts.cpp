// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dvd/audio_ts.hpp>

#include <deckcast/dvd/dvd_audio_channels.hpp>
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

/// Makes an error of a kind with a message.
Error error(ErrorCode code, std::string message) {
    return Error{code, std::move(message)};
}

/// Gives the code of a sample size: 0 for 16 bits, 2 for 24 bits.
u8 size_code(u32 bits) noexcept {
    return bits == 24 ? 2 : 0;
}

/// One block of a packing unit: two samples (frames a and b of the unit) of the channels first to first + count.
struct Block {
    usize a{0};      ///< The first frame of the unit.
    usize b{1};      ///< The second frame of the unit.
    usize first{0};  ///< The first channel.
    usize count{0};  ///< The channels.
    u32 bits{16};    ///< The sample size.
};

/// The channel groups of a format, as the writer packs them.
struct Layout {
    u32 rate1{0};       ///< The rate of group 1.
    u32 bits1{0};       ///< The bits of group 1.
    usize ch1{0};       ///< The channels of group 1.
    u32 rate2{0};       ///< The rate of group 2.
    u32 bits2{0};       ///< The bits of group 2.
    usize ch2{0};       ///< The channels of group 2 (0: no group 2).
    u8 code{0};         ///< The channel assignment code.
    bool half{false};   ///< Group 2 has half the rate of group 1.
    usize frames{2};    ///< The sample frames (at the rate of group 1) of one packing unit: 2, or 4 at half rate.
    usize channels{0};  ///< All channels.
    std::vector<Block> blocks;  ///< The blocks of one packing unit, in order.
};

/// Gives the channels of the block that dvda-author writes last (the first channels), for a channel count and a
/// sample size, or 0 when its order has no table for them.
usize dvda_author_tail(usize channels, u32 bits) noexcept {
    switch (channels) {
        case 3:
        case 4: return 2;
        case 5: return 3;
        case 6: return bits == 24 ? 2 : 3;
        default: return 0;
    }
}

/// Gives the layout of a valid format.
Layout layout_of(const DvdAudioFormat& f) {
    Layout l;
    l.rate1 = f.sample_rate;
    l.bits1 = f.bits;
    l.code = f.assignment.value_or(f.channels == 1 ? 0 : 1);
    l.channels = f.channels;
    const auto& table = channel_assignments();
    const bool surround = f.assignment && l.code < table.size();
    l.ch1 = surround ? table[l.code].group1.size() : f.channels;
    l.ch2 = surround ? table[l.code].group2.size() : 0;
    l.rate2 = f.sample_rate2 != 0 ? f.sample_rate2 : f.sample_rate;
    l.bits2 = f.bits2 != 0 ? f.bits2 : f.bits;
    l.half = l.ch2 != 0 && l.rate2 != l.rate1;
    l.frames = l.half ? 4 : 2;
    const usize tail = dvda_author_tail(l.channels, l.bits1);
    if (f.sample_order == DvdAudioSampleOrder::dvda_author && l.ch2 != 0 && !l.half && l.bits2 == l.bits1 &&
        tail != 0) {
        l.blocks = {{0, 1, tail, l.channels - tail, l.bits1}, {0, 1, 0, tail, l.bits1}};
    } else {
        l.blocks.push_back({0, 1, 0, l.ch1, l.bits1});
        if (l.ch2 != 0) {
            l.blocks.push_back({0, l.half ? 2U : 1U, l.ch1, l.ch2, l.bits2});
        }
        if (l.half) {
            l.blocks.push_back({2, 3, 0, l.ch1, l.bits1});
        }
    }
    return l;
}

/// Gives the size, rate and channel bytes of a format, as the LPCM header and the IFO records hold them: group 1 in
/// the high nibble, group 2 (or Fh) in the low nibble, then the assignment code.
std::array<u8, 3> format_bytes(const DvdAudioFormat& f) {
    const Layout l = layout_of(f);
    const u8 size2 = l.ch2 != 0 ? size_code(l.bits2) : 0x0f;
    const u8 rate2 = l.ch2 != 0 ? dvd_audio_rate_code(l.rate2) : 0x0f;
    return {static_cast<u8>((size_code(l.bits1) << 4) | size2),
            static_cast<u8>((dvd_audio_rate_code(l.rate1) << 4) | rate2), l.code};
}

/// Gives the mix bits of byte 6 of the LPCM header and of the track records: the table bit for one or two channels,
/// no bits for surround (as seen on discs).
u8 mix_bits(const DvdAudioFormat& f) noexcept {
    return f.channels <= 2 ? 0x10 : 0x00;
}

/// Gives a time in samples as PTS ticks, rounded.
u64 to_pts(u64 samples, u32 rate) noexcept {
    return (samples * 90'000 + rate / 2) / rate;
}

/// Gives the LPCM bytes of the first sample frames of a title (at the rate of group 1).
u64 lpcm_bytes(const Layout& l, u64 frames) noexcept {
    return frames * l.ch1 * l.bits1 / 8 + (l.half ? frames / 2 : frames) * l.ch2 * l.bits2 / 8;
}

/// Puts two samples of each channel of one group: the high 16 bits of the channels of the first sample, then of the
/// second sample, then for 24 bits the low 8 bits in the same order (the pair layout of the Toshiba patent
/// DE69926693T2, figures 1B and 15, which is also the layout of DVD-Video LPCM).
void pack_pair(const s32* a, const s32* b, usize first, usize count, u32 bits, std::vector<u8>& out) {
    for (const s32* s : {a, b}) {
        for (usize c = first; c < first + count; ++c) {
            const auto v = static_cast<u32>(s[c]);
            out.push_back(static_cast<u8>(bits == 16 ? v >> 8 : v >> 16));
            out.push_back(static_cast<u8>(bits == 16 ? v : v >> 8));
        }
    }
    if (bits == 24) {
        for (const s32* s : {a, b}) {
            for (usize c = first; c < first + count; ++c) {
                out.push_back(static_cast<u8>(s[c]));
            }
        }
    }
}

/// Reads two samples of each channel of one group: the inverse of pack_pair(). It gives the bytes that it read.
usize unpack_pair(const u8* in, s32* a, s32* b, usize first, usize count, u32 bits) {
    usize i = 0;
    for (s32* s : {a, b}) {
        for (usize c = first; c < first + count; ++c, i += 2) {
            s[c] = static_cast<s32>((static_cast<u32>(in[i]) << 24) | (static_cast<u32>(in[i + 1]) << 16)) >> 16;
        }
    }
    if (bits == 24) {
        for (s32* s : {a, b}) {
            for (usize c = first; c < first + count; ++c, ++i) {
                s[c] = static_cast<s32>(static_cast<u32>(s[c]) << 8 | in[i]);
            }
        }
    }
    return i;
}

/// Puts the samples into LPCM bytes, one packing unit at a time, block after block (see DvdAudioSampleOrder). 16-bit
/// words are big-endian. samples.size() is a whole number of units.
void pack_samples(std::span<const s32> samples, const Layout& l, std::vector<u8>& out) {
    const usize unit = l.frames * l.channels;
    for (usize u = 0; u + unit <= samples.size(); u += unit) {
        const s32* f = samples.data() + u;
        const auto frame = [&](usize i) { return f + i * l.channels; };
        for (const Block& b : l.blocks) {
            pack_pair(frame(b.a), frame(b.b), b.first, b.count, b.bits, out);
        }
    }
}

/// Reads LPCM bytes back into samples: the inverse of pack_samples(). A half-rate group 2 sample comes in two sample
/// frames. Bytes after the last whole unit are ignored.
void unpack_samples(std::span<const u8> bytes, const Layout& l, std::vector<s32>& out) {
    const auto size = static_cast<usize>(lpcm_bytes(l, l.frames));
    std::vector<s32> unit(l.frames * l.channels);
    for (usize g = 0; g + size <= bytes.size(); g += size) {
        const u8* in = bytes.data() + g;
        const auto frame = [&](usize i) { return unit.data() + i * l.channels; };
        for (const Block& b : l.blocks) {
            in += unpack_pair(in, frame(b.a), frame(b.b), b.first, b.count, b.bits);
        }
        if (l.half) {
            for (usize c = l.ch1; c < l.channels; ++c) {
                frame(1)[c] = frame(0)[c];
                frame(3)[c] = frame(2)[c];
            }
        }
        out.insert(out.end(), unit.begin(), unit.end());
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
          frame_(dvd_audio_frame_bytes(format)),
          fmt_(format_bytes(format)) {}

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
                                    mix_bits(format_),
                                    fmt_[0],
                                    fmt_[1],
                                    0x00,
                                    fmt_[2],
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
    std::array<u8, 3> fmt_;          ///< The size, rate and channel bytes of the LPCM header.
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
void put_format(u8* p, const DvdAudioFormat& f) {
    const auto b = format_bytes(f);
    std::memcpy(p, b.data(), b.size());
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
    const auto mix = encode_mix_table(default_mix_table());
    std::memcpy(p + 384, mix.data(), mix.size());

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
    detail::put16(t + 8, group.format.channels > 2 ? 0x8101 : 0x8100);  // Bits 19–16: more than two channels.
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
        detail::put16(r, (i == 0 ? 0xc000U : 0U) | mix_bits(group.format));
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
            put_format(r + 17, groups[g].format);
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

/// Checks the rate, the bits and the channels, then the assignment and its group rules.
bool is_valid_dvd_audio_format(const DvdAudioFormat& format) noexcept {
    const auto writable = [](u32 bits) { return bits == 16 || bits == 24; };
    if (dvd_audio_rate_code(format.sample_rate) == 15 || !writable(format.bits)) {
        return false;
    }
    if (!format.assignment) {
        return (format.channels == 1 || format.channels == 2) && format.sample_rate2 == 0 && format.bits2 == 0;
    }
    const auto& table = channel_assignments();
    if (*format.assignment >= table.size()) {
        return false;
    }
    const ChannelAssignment* a = &table[*format.assignment];
    if (format.channels != a->group1.size() + a->group2.size()) {
        return false;
    }
    const ChannelGroupFormat groups{format.sample_rate, format.bits,
                                    format.sample_rate2 != 0 ? format.sample_rate2 : format.sample_rate,
                                    format.bits2 != 0 ? format.bits2 : format.bits};
    if (!a->group2.empty() && !writable(groups.bits2)) {
        return false;
    }
    if (a->group2.empty() && (format.sample_rate2 != 0 || format.bits2 != 0)) {
        return false;
    }
    return is_valid_channel_groups(*a, groups);
}

/// Gives 40 samples for each multiple of 44.1 or 48 kHz.
u32 dvd_audio_frame_samples(u32 sample_rate) noexcept {
    const u32 base = sample_rate % 44'100 == 0 ? 44'100 : 48'000;
    return 40 * (sample_rate / base);
}

/// Gives the bytes of the frame samples of group 1 in each group.
u32 dvd_audio_frame_bytes(const DvdAudioFormat& format) noexcept {
    return static_cast<u32>(lpcm_bytes(layout_of(format), dvd_audio_frame_samples(format.sample_rate)));
}

/// Gives the bytes of one second of group 1 samples in each group.
u64 dvd_audio_bytes_per_second(const DvdAudioFormat& format) noexcept {
    return lpcm_bytes(layout_of(format), format.sample_rate);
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
        const Layout layout = layout_of(group.format);
        const usize unit = layout.frames * ch;
        AobWriter writer(folder, g + 1, group.format);
        u64 start = 0;           // The first sample of the track in the title.
        std::vector<s32> carry;  // The sample frames that wait for a whole packing unit.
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
                const usize whole = samples.size() / unit * unit;
                carry.assign(samples.begin() + static_cast<std::ptrdiff_t>(whole), samples.end());
                bytes.clear();
                pack_samples(std::span<const s32>(samples).first(whole), layout, bytes);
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
            tr.first_sector = writer.sector_of(lpcm_bytes(layout, start));
            tr.last_sector = writer.sector_of(lpcm_bytes(layout, start + count) - 1);
            report.tracks[g].push_back(tr);
            start += count;
        }
        if (!carry.empty()) {
            carry.resize(unit, 0);
            bytes.clear();
            pack_samples(carry, layout, bytes);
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
Result<AobAudio> read_aob_lpcm(std::span<const u8> bytes, DvdAudioSampleOrder order) {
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
        f.sample_order = order;
        /// Gives the bits of a size code.
        const auto bits_of = [](u8 size) -> u32 { return size == 0 ? 16 : size == 1 ? 20 : size == 2 ? 24 : 0; };
        /// Gives the rate of a rate code.
        const auto rate_of = [](u8 rate) -> u32 {
            constexpr std::array<u32, 11> kRates{48'000, 96'000, 192'000, 0, 0, 0, 0, 0, 44'100, 88'200, 176'400};
            return rate < kRates.size() ? kRates[rate] : 0;
        };
        f.bits = bits_of(p[sub + 7] >> 4);
        f.sample_rate = rate_of(p[sub + 8] >> 4);
        const u8 code = p[sub + 10] & 0x1f;
        const auto& table = channel_assignments();
        const ChannelAssignment* a = code < table.size() ? &table[code] : nullptr;
        if (code <= 1) {
            f.channels = code + 1U;
        } else if (a) {
            f.assignment = code;
            f.channels = static_cast<u32>(a->group1.size() + a->group2.size());
            const u32 bits2 = bits_of(p[sub + 7] & 0x0f);
            const u32 rate2 = rate_of(p[sub + 8] & 0x0f);
            f.bits2 = bits2 == f.bits ? 0 : bits2 == 0 ? 1 : bits2;
            f.sample_rate2 = rate2 == f.sample_rate ? 0 : rate2 == 0 ? 1 : rate2;
        }
        if (!a || (p[sub + 10] & 0xe0) != 0 || !is_valid_dvd_audio_format(f)) {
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
    unpack_samples(lpcm, layout_of(*format), audio.samples);
    return audio;
}

}  // namespace dc::dvd
