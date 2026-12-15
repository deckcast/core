// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/formats/mpeg_audio.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

namespace dc::formats {

namespace {

/// The bit rates in kbit/s of MPEG-1, by layer (1 to 3) and bit rate index (1 to 14). Index 0 is the free
/// format and 15 is bad.
constexpr std::array<std::array<u16, 15>, 3> kMpeg1Kbps{{
    {0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448},
    {0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384},
    {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320},
}};

/// The bit rates in kbit/s of MPEG-2 and MPEG 2.5: layer 1, then layers 2 and 3.
constexpr std::array<std::array<u16, 15>, 2> kMpeg2Kbps{{
    {0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256},
    {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160},
}};

/// The sample rates of MPEG-1 by index. MPEG-2 has half of them, MPEG 2.5 a quarter.
constexpr std::array<u32, 3> kMpeg1Rates{44100, 48000, 32000};

/// Reads a big-endian 32-bit word.
u32 be32(const u8* p) noexcept {
    return (static_cast<u32>(p[0]) << 24) | (static_cast<u32>(p[1]) << 16) | (static_cast<u32>(p[2]) << 8) | p[3];
}

/// Tells if two headers can belong to one stream: the same version, layer and sample rate.
bool same_stream(const MpegFrameHeader& a, const MpegFrameHeader& b) noexcept {
    return a.version == b.version && a.layer == b.layer && a.sample_rate == b.sample_rate;
}

/// Gives the header at an offset, if the four bytes are in the span and make a valid header.
std::optional<MpegFrameHeader> header_at(std::span<const u8> bytes, usize at) noexcept {
    if (at + 4 > bytes.size()) {
        return std::nullopt;
    }
    return parse_mpeg_frame_header(be32(bytes.data() + at));
}

/// Gives the bytes of the Layer III side information: they come before a Xing or an Info tag.
usize side_info_bytes(const MpegFrameHeader& h) noexcept {
    const bool mono = h.channels == MpegChannelMode::mono;
    if (h.version == MpegVersion::mpeg1) {
        return mono ? 17 : 32;
    }
    return mono ? 9 : 17;
}

/// Tells if the four bytes at an offset in the frame are the ID, and the offset is in the frame.
bool id_at(std::span<const u8> frame, usize at, const char* id) noexcept {
    return at + 4 <= frame.size() && std::memcmp(frame.data() + at, id, 4) == 0;
}

/// Finds the tag of an encoder in the first frame: Xing or Info after the side information (with or without the
/// CRC), or VBRI 32 bytes after the header.
MpegVbrTag find_tag(std::span<const u8> frame, const MpegFrameHeader& h) noexcept {
    if (h.layer != 3) {
        return MpegVbrTag::none;
    }
    const usize side = 4 + side_info_bytes(h);
    for (const usize at : {side, side + 2}) {
        if (id_at(frame, at, "Xing")) {
            return MpegVbrTag::xing;
        }
        if (id_at(frame, at, "Info")) {
            return MpegVbrTag::info;
        }
    }
    if (id_at(frame, 36, "VBRI")) {
        return MpegVbrTag::vbri;
    }
    return MpegVbrTag::none;
}

}  // namespace

/// Checks each field against the reserved values, then takes the bit rate, the sample rate, the frame size and the
/// samples from the tables of the standards.
std::optional<MpegFrameHeader> parse_mpeg_frame_header(u32 word) noexcept {
    if ((word & 0xFFE00000U) != 0xFFE00000U) {
        return std::nullopt;
    }
    const u32 version_bits = (word >> 19) & 3U;
    const u32 layer_bits = (word >> 17) & 3U;
    const u32 rate_index = (word >> 12) & 15U;
    const u32 sample_index = (word >> 10) & 3U;
    const u32 emphasis = word & 3U;
    if (version_bits == 1 || layer_bits == 0 || rate_index == 0 || rate_index == 15 || sample_index == 3 ||
        emphasis == 2) {
        return std::nullopt;
    }
    MpegFrameHeader h;
    h.version = version_bits == 3 ? MpegVersion::mpeg1 : version_bits == 2 ? MpegVersion::mpeg2 : MpegVersion::mpeg2_5;
    h.layer = static_cast<u8>(4 - layer_bits);
    h.crc = ((word >> 16) & 1U) == 0;
    h.padding = ((word >> 9) & 1U) != 0;
    h.channels = static_cast<MpegChannelMode>((word >> 6) & 3U);
    const bool v1 = h.version == MpegVersion::mpeg1;
    h.bitrate_kbps = v1 ? kMpeg1Kbps[h.layer - 1][rate_index] : kMpeg2Kbps[h.layer == 1 ? 0 : 1][rate_index];
    const u32 divisor = v1 ? 1 : h.version == MpegVersion::mpeg2 ? 2 : 4;
    h.sample_rate = kMpeg1Rates[sample_index] / divisor;
    const u32 bits_per_second = h.bitrate_kbps * 1000;
    const u32 pad = h.padding ? 1 : 0;
    if (h.layer == 1) {
        h.samples = 384;
        h.frame_bytes = (12 * bits_per_second / h.sample_rate + pad) * 4;
    } else if (h.layer == 2 || v1) {
        h.samples = 1152;
        h.frame_bytes = 144 * bits_per_second / h.sample_rate + pad;
    } else {
        h.samples = 576;
        h.frame_bytes = 72 * bits_per_second / h.sample_rate + pad;
    }
    return h;
}

/// Adds the size of each ID3v2 tag in sequence: a 10-byte header, the synchsafe size, and a 10-byte footer
/// when flag bit 4 is set.
u64 id3v2_size(std::span<const u8> bytes) noexcept {
    u64 total = 0;
    while (total + 10 <= bytes.size()) {
        const u8* p = bytes.data() + total;
        if (p[0] != 'I' || p[1] != 'D' || p[2] != '3' || p[3] == 0xFF || p[4] == 0xFF ||
            ((p[6] | p[7] | p[8] | p[9]) & 0x80) != 0) {
            break;
        }
        const u64 size =
            (static_cast<u64>(p[6]) << 21) | (static_cast<u64>(p[7]) << 14) | (static_cast<u64>(p[8]) << 7) | p[9];
        total += 10 + size + ((p[5] & 0x10) != 0 ? 10 : 0);
    }
    return total;
}

/// Skips the ID3v2 tags, finds the first frame whose next frame has the same stream fields, reads the tag of the
/// encoder, then reads the frame headers until the bytes end or a header is not valid.
Result<MpegAudioInfo> scan_mpeg_audio(std::span<const u8> bytes) {
    const u64 skip = id3v2_size(bytes);
    if (skip >= bytes.size()) {
        return Error{ErrorCode::parse, "The bytes have no MPEG audio frames."};
    }
    usize start = static_cast<usize>(skip);
    std::optional<MpegFrameHeader> first;
    for (; start + 4 <= bytes.size(); ++start) {
        if (bytes[start] != 0xFF || (bytes[start + 1] & 0xE0) != 0xE0) {
            continue;
        }
        first = header_at(bytes, start);
        if (!first) {
            continue;
        }
        const usize next = start + first->frame_bytes;
        if (next == bytes.size()) {
            break;
        }
        const auto second = header_at(bytes, next);
        if (second && same_stream(*first, *second)) {
            break;
        }
        first.reset();
    }
    if (!first) {
        return Error{ErrorCode::parse, "The bytes have no MPEG audio frames."};
    }

    MpegAudioInfo info;
    info.first = *first;
    info.audio_offset = start;
    const usize first_end = std::min(bytes.size(), start + static_cast<usize>(first->frame_bytes));
    info.tag = find_tag(bytes.subspan(start, first_end - start), *first);

    // The frame of a tag has no audio, and its bit rate can differ from the stream, so the count starts after it.
    usize at = info.tag == MpegVbrTag::none ? start : start + first->frame_bytes;
    while (true) {
        const auto h = header_at(bytes, at);
        if (!h || !same_stream(*h, *first) || at + h->frame_bytes > bytes.size()) {
            break;
        }
        info.min_kbps = info.frames == 0 ? h->bitrate_kbps : std::min(info.min_kbps, h->bitrate_kbps);
        info.max_kbps = std::max(info.max_kbps, h->bitrate_kbps);
        ++info.frames;
        at += h->frame_bytes;
    }
    if (info.frames == 0) {
        info.min_kbps = first->bitrate_kbps;
        info.max_kbps = first->bitrate_kbps;
    }
    switch (info.tag) {
        case MpegVbrTag::xing:
        case MpegVbrTag::vbri: info.mode = MpegBitrateMode::variable; break;
        case MpegVbrTag::info: info.mode = MpegBitrateMode::constant; break;
        case MpegVbrTag::none:
            info.mode = info.min_kbps != info.max_kbps ? MpegBitrateMode::variable : MpegBitrateMode::constant;
            break;
    }
    return info;
}

/// Reads the tag headers one at a time to find the audio, then reads head_bytes from there and scans them.
Result<MpegAudioInfo> read_mpeg_audio_info(const std::filesystem::path& file, usize head_bytes) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(file, ec)) {
        return Error{ErrorCode::not_found, file.string() + " does not exist."};
    }
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return Error{ErrorCode::io, "Cannot open " + file.string() + "."};
    }
    u64 offset = 0;
    std::array<u8, 10> header{};
    while (true) {
        in.seekg(static_cast<std::streamoff>(offset));
        in.read(reinterpret_cast<char*>(header.data()), static_cast<std::streamsize>(header.size()));
        if (in.gcount() != static_cast<std::streamsize>(header.size())) {
            in.clear();
            break;
        }
        const u64 size = id3v2_size(header);
        if (size == 0) {
            break;
        }
        offset += size;
    }
    std::vector<u8> head(head_bytes);
    in.clear();
    in.seekg(static_cast<std::streamoff>(offset));
    in.read(reinterpret_cast<char*>(head.data()), static_cast<std::streamsize>(head.size()));
    if (in.bad()) {
        return Error{ErrorCode::io, "Cannot read " + file.string() + "."};
    }
    head.resize(static_cast<usize>(in.gcount()));
    auto info = scan_mpeg_audio(head);
    if (!info.ok()) {
        return Error{ErrorCode::parse, file.string() + " is not MPEG audio."};
    }
    info.value().audio_offset += offset;
    return info;
}

}  // namespace dc::formats
