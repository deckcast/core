// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/byte_order.hpp>
#include <deckcast/base/mpeg_time.hpp>
#include <deckcast/vcd/mpeg_stream.hpp>
#include <deckcast/vcd/still_stream.hpp>

#include <algorithm>
#include <array>

namespace dc::vcd {

namespace {

/// The time between the last pack of a picture and its display, in ticks: about 3 frames.
constexpr s64 kDecodeTime = 9000;
/// The bytes of a PTS.
constexpr usize kStampBytes = 5;

/// One picture of the stream.
struct Picture {
    u8 id;                      ///< The stream.
    std::span<const u8> bytes;  ///< The elementary stream.
    usize buffer;               ///< The size of the player buffer in bytes.
};

/// Writes the packs of the pictures, one after the other.
class StillMuxer {
public:
    /// Makes the multiplexer for a disc.
    explicit StillMuxer(DiscKind kind)
        : mpeg2_(kind == DiscKind::super_video_cd), sectors_per_second_(mpeg2_ ? 150 : 75) {}

    /// Writes all pictures.
    std::vector<u8> run(std::span<const Picture> pictures);

private:
    /// Appends bytes.
    void put(std::initializer_list<u8> bytes) { out_.insert(out_.end(), bytes); }
    /// Gives the arrival time of a pack in ticks.
    [[nodiscard]] s64 time_of(usize pack) const noexcept {
        return static_cast<s64>(pack) * kTicksPerSecond / sectors_per_second_;
    }
    /// Gives the multiplex rate in units of 50 bytes a second.
    [[nodiscard]] u32 rate() const noexcept {
        return static_cast<u32>(static_cast<usize>(sectors_per_second_) * kPackBytes / 50);
    }
    /// Appends a pack header.
    void put_pack_header();
    /// Appends the system header, which names the streams and their buffers.
    void put_system_header(std::span<const Picture> pictures);
    /// Appends one packet of a picture in a pack. It gives the number of bytes of the picture that are in it.
    usize put_packet(const Picture& picture, usize at, s64 time, usize pack_start);

    bool mpeg2_;
    s64 sectors_per_second_;
    usize pack_{0};
    std::vector<u8> out_;
};

/// Writes the arrival time of the pack and the multiplex rate in the form of the MPEG version.
void StillMuxer::put_pack_header() {
    put({0, 0, 1, 0xBA});
    const s64 time = time_of(pack_);
    if (mpeg2_) {
        // The time has marker bits at other places than a PTS, and 9 bits of a finer clock, which stay 0.
        const u64 t = static_cast<u64>(time);
        put({static_cast<u8>(0x44U | ((t >> 27U) & 0x38U) | ((t >> 28U) & 0x03U)), static_cast<u8>(t >> 20U),
             static_cast<u8>(((t >> 12U) & 0xF8U) | 0x04U | ((t >> 13U) & 0x03U)), static_cast<u8>(t >> 5U),
             static_cast<u8>(((t << 3U) & 0xF8U) | 0x04U), 0x01});
        put({static_cast<u8>(rate() >> 14U), static_cast<u8>(rate() >> 6U), static_cast<u8>((rate() << 2U) | 3U),
             0xF8});
        return;
    }
    std::array<u8, kStampBytes> stamp{};
    mpeg::put_pts(stamp.data(), time);
    out_.insert(out_.end(), stamp.begin(), stamp.end());
    put({static_cast<u8>(0x80U | (rate() >> 15U)), static_cast<u8>(rate() >> 7U),
         static_cast<u8>((rate() << 1U) | 1U)});
}

/// Writes the rate, the number of streams and the buffer size of each stream.
void StillMuxer::put_system_header(std::span<const Picture> pictures) {
    put({0, 0, 1, 0xBB});
    endian::append_be(out_, 6 + 3 * pictures.size(), 2);
    put({static_cast<u8>(0x80U | (rate() >> 15U)), static_cast<u8>(rate() >> 7U),
         static_cast<u8>((rate() << 1U) | 1U)});
    // No audio, then the marker bit and the number of video streams.
    put({0x00, static_cast<u8>(0x20U | pictures.size()), static_cast<u8>(mpeg2_ ? 0x7F : 0xFF)});
    for (const Picture& picture : pictures) {
        put({picture.id});
        endian::append_be(out_, 0xE000U | (picture.buffer / 1024), 2);
    }
}

/// Writes the packet header, with a PTS in the first packet of the picture, then as many bytes as the pack can hold.
usize StillMuxer::put_packet(const Picture& picture, usize at, s64 time, usize pack_start) {
    const usize packet = out_.size();
    put({0, 0, 1, picture.id, 0, 0});
    std::array<u8, kStampBytes> stamp{};
    mpeg::put_pts(stamp.data(), time);
    const bool first = at == 0;
    if (mpeg2_) {
        put({0x81, static_cast<u8>(first ? 0x80 : 0), static_cast<u8>(first ? kStampBytes : 0)});
    } else if (first) {
        endian::append_be(out_, 0x6000U | (picture.buffer / 1024), 2);
    }
    if (first) {
        out_.insert(out_.end(), stamp.begin(), stamp.end());
    } else if (!mpeg2_) {
        put({0x0F});
    }
    const usize room = kPackBytes - (out_.size() - pack_start);
    const auto part = picture.bytes.subspan(at, std::min(room, picture.bytes.size() - at));
    out_.insert(out_.end(), part.begin(), part.end());
    endian::put_be16(&out_[packet + 4], static_cast<u32>(out_.size() - packet - 6));
    return part.size();
}

/// Writes the packs of each picture. The picture shows after its last pack arrives.
std::vector<u8> StillMuxer::run(std::span<const Picture> pictures) {
    for (const Picture& picture : pictures) {
        // The picture shows when all its packs are there. 64 bytes is more than the headers of each pack.
        const usize packs = picture.bytes.size() / (kPackBytes - 64) + 1;
        const s64 time = time_of(pack_ + packs) + kDecodeTime;
        for (usize at = 0; at < picture.bytes.size(); ++pack_) {
            const usize start = out_.size();
            put_pack_header();
            if (pack_ == 0) {
                put_system_header(pictures);
            }
            at += put_packet(picture, at, time, start);
            // A full sector for each pack: the rest is a run of zeros.
            out_.resize(start + kPackBytes, 0);
        }
    }
    return std::move(out_);
}

/// Tells if the bytes are an elementary stream that starts with a sequence header.
bool is_video(std::span<const u8> bytes) noexcept {
    return bytes.size() > 12 && endian::be32(bytes.data()) == 0x000001B3;
}

}  // namespace

/// Selects the size by the disc, the TV system and the resolution.
StillSize still_size(DiscKind kind, VideoSystem system, bool high) noexcept {
    const bool pal = system == VideoSystem::pal;
    if (high) {
        return {704, pal ? 576U : 480U};
    }
    return kind == DiscKind::video_cd ? StillSize{352, pal ? 288U : 240U} : StillSize{480, pal ? 576U : 480U};
}

/// Checks the pictures, then puts them into streams E1 and E2.
Result<std::vector<u8>> make_still_stream(DiscKind kind, std::span<const u8> normal, std::span<const u8> high) {
    if (!is_video(normal) || (!high.empty() && !is_video(high))) {
        return fail(ErrorCode::invalid_argument, "The still is not an MPEG video stream");
    }
    if (normal.size() > kStillBytes || high.size() > kHighStillBytes) {
        return fail(ErrorCode::invalid_argument, "The still is too large for the buffer of a player");
    }
    std::vector<Picture> pictures{{0xE1, normal, kStillBytes}};
    if (!high.empty()) {
        pictures.push_back({0xE2, high, kHighStillBytes});
    }
    return StillMuxer(kind).run(pictures);
}

}  // namespace dc::vcd
