// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/byte_order.hpp>
#include <deckcast/base/cancel.hpp>
#include <deckcast/base/mpeg_time.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/vcd/mpeg_stream.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <iterator>
#include <limits>
#include <optional>
#include <string>
#include <string_view>

namespace dc::vcd {

using endian::be16;
using endian::be32;

namespace {

/// A time that is not known.
constexpr s64 kNoTime = std::numeric_limits<s64>::min();
/// The number of bytes that one read takes from the file.
constexpr usize kReadBytes = usize{1} << 20U;
/// The first bytes of a scan information block, after the start code 00 00 01 B2.
constexpr std::array<u8, 2> kScanTag{0x10, 0x0E};
/// The start code of a pack.
constexpr u32 kPackCode = 0x000001BA;
/// The start code at the end of a program stream.
constexpr u32 kEndCode = 0x000001B9;
/// The ID of the system header.
constexpr u8 kSystemHeader = 0xBB;
/// No pack.
constexpr u32 kNoPack = 0xFFFFFFFF;
/// No access point.
constexpr u32 kNoPoint = 0xFFFFFFFF;
/// The bit rate value of a variable rate.
constexpr u32 kVariableRate = 0x3FFFF;
/// More packs than the largest disc has (100 minutes).
constexpr usize kMostPacks = 450000;
/// The bytes of a raw Mode 2 sector before the user data: the sync, the header and the subheader.
constexpr usize kSectorHead = 24;
/// The header of a RIFF "CDXA" file.
constexpr usize kRiffHead = 44;
/// The number of position bytes of a scan information block.
constexpr u8 kScanBytes = 12;

/// The frame rates of the MPEG video sequence header, by code.
constexpr std::array<f64, 9> kFrameRates{0, 24000.0 / 1001, 24, 25, 30000.0 / 1001, 30, 50, 60000.0 / 1001, 60};

/// The parts of a video start code that the scan uses.
enum VideoCode : u8 {
    kPicture = 0x00,
    kUserData = 0xB2,
    kSequence = 0xB3,
    kExtension = 0xB5,
    kGroup = 0xB8,
};

/// Reads the elementary stream of one video stream and finds its headers. A header can be in two packs, so the
/// scanner keeps the last bytes of each packet and reads them again together with the next packet.
class VideoScanner {
public:
    /// One access point with its PTS, or kNoTime.
    struct Start {
        u32 pack{0};        ///< The pack.
        s64 time{kNoTime};  ///< The PTS.
        u32 picture{0};     ///< The number of pictures before it.
    };

    /// Reads the bytes of one packet. offset is the place of the bytes in the pack. time is the PTS of the packet, or
    /// kNoTime.
    void feed(std::span<const u8> bytes, u32 pack, usize offset, s64 time);
    /// Reads the bytes that are still there at the end of the stream.
    void finish();

    bool mpeg2{false};              ///< A sequence extension is there.
    u32 width{0};                   ///< The width.
    u32 height{0};                  ///< The height.
    f64 rate{0};                    ///< The frame rate.
    u32 bits_per_second{0};         ///< The bit rate, 0 for variable.
    u32 pictures{0};                ///< The coded pictures.
    std::vector<Start> starts;      ///< The access points.
    std::vector<ScanField> fields;  ///< The scan information blocks.

private:
    /// Where a byte of the stream is.
    struct Source {
        u32 pack{0};        ///< The pack.
        u16 offset{0};      ///< The place in the pack.
        s64 time{kNoTime};  ///< The PTS of the packet.
    };
    /// The longest header that the scanner reads: the start code, the tag and the positions of a scan block.
    static constexpr usize kReach = 4 + kScanTag.size() + kScanBytes;

    /// Finds the start codes in work_ before a position.
    void scan(usize end);
    /// Reads the header of the start code at a position of work_.
    void header(usize at);
    /// Gives the source of a byte of work_.
    [[nodiscard]] Source source_of(usize at) const noexcept;

    std::vector<u8> work_;        // The bytes that are kept, then the bytes of this packet.
    std::vector<Source> kept_;    // The source of each kept byte.
    Source packet_;               // The source of the first byte of this packet.
    u32 sequence_pack_{kNoPack};  // The pack of the last sequence header.
    u32 group_pack_{kNoPack};     // The pack of the last GOP header.
    u32 point_{kNoPoint};         // The access point of the last headers.
    bool on_point_{false};        // The last headers are of the access point itself.
};

/// Looks in the kept bytes first, then counts from the first byte of the packet.
VideoScanner::Source VideoScanner::source_of(usize at) const noexcept {
    if (at < kept_.size()) {
        return kept_[at];
    }
    return {packet_.pack, static_cast<u16>(packet_.offset + (at - kept_.size())), packet_.time};
}

/// Reads the fields of the header by its code, and remembers the pack of the sequence and group headers.
void VideoScanner::header(usize at) {
    const u8* h = work_.data() + at + 4;
    const Source source = source_of(at);
    switch (work_[at + 3]) {
        case kSequence:
            sequence_pack_ = source.pack;
            point_ = static_cast<u32>(starts.size());
            on_point_ = true;
            width = (static_cast<u32>(h[0]) << 4U) | (h[1] >> 4U);
            height = (static_cast<u32>(h[1] & 0x0FU) << 8U) | h[2];
            rate = kFrameRates[(h[3] & 0x0FU) < kFrameRates.size() ? h[3] & 0x0FU : 0];
            bits_per_second = (static_cast<u32>(h[4]) << 10U) | (static_cast<u32>(h[5]) << 2U) | (h[6] >> 6U);
            bits_per_second = bits_per_second == kVariableRate ? 0 : bits_per_second * 400;
            break;
        case kExtension: mpeg2 = mpeg2 || (h[0] >> 4U) == 1; break;
        case kGroup: group_pack_ = source.pack; break;
        case kPicture:
            // The picture type is after the 10 bits of the temporal reference. Type 1 is an I-picture.
            if (((h[1] >> 3U) & 7U) == 1 && sequence_pack_ == source.pack && group_pack_ == source.pack) {
                point_ = static_cast<u32>(starts.size());
                starts.push_back({source.pack, source.time, pictures});
                on_point_ = true;
            } else {
                on_point_ = false;
            }
            ++pictures;
            break;
        case kUserData:
            // The block can be before or after the picture header. The other pictures of a group can have a block
            // too.
            if (point_ != kNoPoint && std::equal(kScanTag.begin(), kScanTag.end(), h)) {
                for (u8 i = 0; i < kScanBytes; ++i) {
                    const Source byte = source_of(at + 4 + kScanTag.size() + i);
                    if (i == 0 || fields.back().pack != byte.pack) {
                        fields.push_back({point_, on_point_, byte.pack, byte.offset, i, 0});
                    }
                    ++fields.back().count;
                }
            }
            break;
        default: break;
    }
}

/// Looks for 00 00 01 and skips 3 bytes when the third byte is more than 1.
void VideoScanner::scan(usize end) {
    const u8* p = work_.data();
    usize at = 0;
    while (at < end) {
        // The third byte of a start code is 1, so a larger byte skips 3 positions.
        if (p[at + 2] > 1) {
            at += 3;
        } else if (p[at] == 0 && p[at + 1] == 0 && p[at + 2] == 1) {
            header(at);
            at += 4;
        } else {
            ++at;
        }
    }
}

/// Adds the bytes to the kept bytes, scans all headers that are complete, and keeps the rest.
void VideoScanner::feed(std::span<const u8> bytes, u32 pack, usize offset, s64 time) {
    packet_ = {pack, static_cast<u16>(offset), time};
    work_.insert(work_.end(), bytes.begin(), bytes.end());
    const usize end = work_.size() < kReach ? 0 : work_.size() - kReach + 1;
    scan(end);
    // Keep the bytes that a later header can need. A code that the scan read is not in them: it starts before end.
    std::vector<Source> kept;
    kept.reserve(kReach);
    for (usize i = end; i < work_.size(); ++i) {
        kept.push_back(source_of(i));
    }
    work_.erase(work_.begin(), work_.begin() + static_cast<ssize>(end));
    kept_ = std::move(kept);
}

/// Adds filler bytes, so that the last headers are complete, and scans them.
void VideoScanner::finish() {
    const usize end = work_.size();
    work_.resize(end + kReach, 0xFF);
    scan(end);
    work_.clear();
    kept_.clear();
}

/// Reads the first frame header of an MPEG audio stream. It gives nothing when the bytes have no frame header.
std::optional<AudioFacts> read_audio_header(std::span<const u8> bytes) noexcept {
    // The bit rates of MPEG-1 audio in kbit/s, by layer (1 to 3) and index.
    static constexpr std::array<std::array<u16, 15>, 3> kRates{{
        {0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448},
        {0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384},
        {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320},
    }};
    static constexpr std::array<u32, 3> kSampleRates{44100, 48000, 32000};
    for (usize i = 0; i + 4 <= bytes.size(); ++i) {
        const u8* p = bytes.data() + i;
        const u32 layer = 4U - ((p[1] >> 1U) & 3U);
        const u32 rate = p[2] >> 4U;
        const u32 sample_rate = (p[2] >> 2U) & 3U;
        // The sync word, the ID bit of MPEG-1, and values that are not reserved.
        if (p[0] == 0xFF && (p[1] & 0xF8U) == 0xF8U && layer <= 3 && rate < 15 && sample_rate < 3) {
            return AudioFacts{static_cast<u8>(layer), kSampleRates[sample_rate], kRates[layer - 1][rate] * 1000U,
                              static_cast<AudioMode>(p[3] >> 6U)};
        }
    }
    return std::nullopt;
}

/// Gives the size of the pack header at p (with its stuffing), or 0 when it is not an MPEG-1 or MPEG-2 pack header.
usize pack_header_bytes(std::span<const u8> p) noexcept {
    if (p.size() < 14 || be32(p.data()) != kPackCode) {
        return 0;
    }
    if ((p[4] & 0xF0U) == 0x20U) {
        return 12;
    }
    return (p[4] & 0xC0U) == 0x40U ? 14 + (p[13] & 7U) : 0;
}

/// Tells if a code after 00 00 01 starts a part of a pack with a 16-bit length: the system header or a packet.
bool has_length(u8 code) noexcept {
    return code >= 0xBB;
}

/// Tells if the bytes are a start code.
bool is_code(const u8* p) noexcept {
    return p[0] == 0 && p[1] == 0 && p[2] == 1;
}

}  // namespace

/// Reads a file for PackFile::open(): it finds the packs and gives their packets to the scanners.
class PackScan {
public:
    /// Makes the scan of a file.
    PackScan(PackFile& file, const OpenOptions& options) : file_(file), options_(options) {}

    /// Runs the scan.
    Result<void> run();

private:
    /// Gives the size of the pack at the start of the bytes without the zeros after it, or 0 for a bad pack.
    [[nodiscard]] static usize pack_bytes(std::span<const u8> bytes) noexcept;
    /// Adds a pack to the index and reads its packets.
    Result<void> add_pack(std::span<const u8> pack, u64 offset);
    /// Reads one packet of a pack. The payload starts after the 6 bytes of the start code and the length.
    void read_packet(u8 id, std::span<const u8> payload, usize offset, PackKind& kind);
    /// Reads all sectors of a RIFF "CDXA" file.
    Result<void> run_sectors(u64 first, u64 size);
    /// Reads all packs of a plain file.
    Result<void> run_packs(u64 size);
    /// Gives the progress and tells if the scan must stop.
    [[nodiscard]] bool stopped(u64 done, u64 size) const;
    /// Makes the facts from the results of the scanners.
    Result<void> make_facts();

    PackFile& file_;
    const OpenOptions& options_;
    std::array<VideoScanner, 3> video_;
    std::array<std::optional<AudioFacts>, 3> audio_;
    s64 first_time_{kNoTime};
    s64 last_audio_{kNoTime};
    s64 first_video_{kNoTime};
    s64 last_video_{kNoTime};
};

/// Goes over the pack header, then from length to length over the system header and the packets.
usize PackScan::pack_bytes(std::span<const u8> bytes) noexcept {
    usize at = pack_header_bytes(bytes);
    if (at == 0) {
        return 0;
    }
    while (at + 6 <= bytes.size() && is_code(bytes.data() + at) && has_length(bytes[at + 3])) {
        at += 6U + be16(bytes.data() + at + 4);
    }
    if (at + 4 <= bytes.size() && be32(bytes.data() + at) == kEndCode) {
        at += 4;
    }
    return std::min(at, bytes.size() + 1);  // Larger than the bytes: the pack does not end here.
}

/// Finds the PTS and the start of the data in the packet header, and gives the data to the scanner of the stream.
void PackScan::read_packet(u8 id, std::span<const u8> payload, usize offset, PackKind& kind) {
    const bool video = id >= 0xE0 && id <= 0xE2;
    const bool audio = id >= 0xC0 && id <= 0xC2;
    if (!video && !audio) {
        return;
    }
    // The packet header: MPEG-2 has a fixed part with a length; MPEG-1 has stuffing, a buffer size and the PTS.
    usize at = 0;
    s64 time = kNoTime;
    if (payload.size() >= 3 && (payload[0] & 0xC0U) == 0x80U) {
        at = 3U + payload[2];
        if ((payload[1] & 0x80U) != 0 && payload.size() >= 8) {
            time = mpeg::get_pts(payload.data() + 3);
        }
    } else {
        while (at < payload.size() && payload[at] == 0xFF) {
            ++at;
        }
        if (at < payload.size() && (payload[at] & 0xC0U) == 0x40U) {
            at += 2;
        }
        const u32 prefix = at < payload.size() ? payload[at] >> 4U : 0;
        if ((prefix == 2 || prefix == 3) && at + 5 <= payload.size()) {
            time = mpeg::get_pts(payload.data() + at);
            at += prefix == 3 ? 10 : 5;
        } else {
            ++at;
        }
    }
    if (time != kNoTime) {
        first_time_ = first_time_ == kNoTime ? time : std::min(first_time_, time);
        s64& last = video ? last_video_ : last_audio_;
        last = std::max(last, time);
        if (video && first_video_ == kNoTime) {
            first_video_ = time;
        }
    }
    const auto data = payload.subspan(std::min(at, payload.size()));
    PackKind found = PackKind::empty;
    if (video) {
        found = id == 0xE0 ? PackKind::video : id == 0xE1 ? PackKind::still : PackKind::still_high;
        video_[id - 0xE0U].feed(data, file_.packs(), offset + at, time);
    } else {
        found = PackKind::audio;
        auto& facts = audio_[id - 0xC0U];
        if (!facts) {
            facts = read_audio_header(data);
        }
    }
    // The first packet gives the kind of a pack with packets of two streams.
    if (kind == PackKind::empty) {
        kind = found;
    }
}

/// Reads the multiplex rate of the first pack, then each packet, and adds the place of the pack.
Result<void> PackScan::add_pack(std::span<const u8> pack, u64 offset) {
    StreamFacts& facts = file_.facts_;
    PackKind kind = PackKind::empty;
    usize at = pack_header_bytes(pack);
    if (at != 0 && facts.mux_bytes_per_second == 0) {
        facts.mpeg2 = at >= 14;
        const u8* p = pack.data();
        // 22 bits in units of 50 bytes a second, at different places in the two versions.
        const u32 units =
            facts.mpeg2 ? (static_cast<u32>(p[10]) << 14U) | (static_cast<u32>(p[11]) << 6U) | (p[12] >> 2U)
                        : (static_cast<u32>(p[9] & 0x7FU) << 15U) | (static_cast<u32>(p[10]) << 7U) | (p[11] >> 1U);
        facts.mux_bytes_per_second = units * 50;
    }
    while (at + 6 <= pack.size() && is_code(pack.data() + at) && has_length(pack[at + 3])) {
        const u8 id = pack[at + 3];
        const usize size = std::min<usize>(be16(pack.data() + at + 4), pack.size() - at - 6);
        const auto payload = pack.subspan(at + 6, size);
        if (id == kSystemHeader) {
            // A pack with only a system header belongs to the first stream that the header names.
            for (usize i = 6; i < size && (payload[i] & 0x80U) != 0; i += 3) {
                const u8 stream = payload[i];
                if (stream >= 0xE0 && stream <= 0xE2) {
                    kind = stream == 0xE0 ? PackKind::video : stream == 0xE1 ? PackKind::still : PackKind::still_high;
                    break;
                }
                if (stream >= 0xC0 && stream <= 0xC2) {
                    kind = PackKind::audio;
                    break;
                }
            }
        } else {
            read_packet(id, payload, at + 6, kind);
        }
        at += 6 + size;
    }
    facts.largest_pack = std::max(facts.largest_pack, std::min(at, pack.size()));
    if (file_.places_.size() >= kMostPacks) {
        return fail(ErrorCode::unsupported, "The MPEG stream is too long for a disc");
    }
    file_.places_.push_back({offset, static_cast<u16>(pack.size()), kind});
    return {};
}

/// Calls the progress function and reads the cancel flag.
bool PackScan::stopped(u64 done, u64 size) const {
    if (options_.progress) {
        options_.progress(done, size);
    }
    return is_cancelled(options_.cancel);
}

/// Takes the 2324 user bytes of each raw sector as one pack, without the margins of the track.
Result<void> PackScan::run_sectors(u64 first, u64 size) {
    std::vector<u8> sectors(kReadBytes / fs::kRawSectorBytes * fs::kRawSectorBytes);
    for (u64 at = first; at + fs::kRawSectorBytes <= size;) {
        const usize n = static_cast<usize>(std::min<u64>(sectors.size(), size - at)) / fs::kRawSectorBytes;
        if (!file_.file_.read(reinterpret_cast<char*>(sectors.data()), static_cast<ssize>(n * fs::kRawSectorBytes))) {
            return fail(ErrorCode::io, "The MPEG file could not be read");
        }
        for (usize i = 0; i < n; ++i) {
            const usize data = i * fs::kRawSectorBytes + kSectorHead;
            const std::span<const u8> pack(sectors.data() + data, kPackBytes);
            if (file_.places_.empty() && pack_header_bytes(pack) == 0) {
                continue;  // The margin before the stream.
            }
            if (auto ok = add_pack(pack, at + data); !ok.ok()) {
                return ok;
            }
        }
        at += n * fs::kRawSectorBytes;
        if (stopped(at, size)) {
            return fail(ErrorCode::conflict, "The scan was cancelled");
        }
    }
    // The margin after the stream. The disc writer makes the margins again.
    auto& places = file_.places_;
    while (!places.empty() && places.back().kind == PackKind::empty) {
        places.pop_back();
    }
    return {};
}

/// Reads the file in large parts and cuts it into packs. A run of zeros after a pack belongs to its sector.
Result<void> PackScan::run_packs(u64 size) {
    std::vector<u8> bytes;
    u64 start = 0;  // The file offset of bytes[0].
    usize at = 0;   // The place of the next pack in bytes.
    // Fills the buffer until it holds enough bytes for the largest pack, a zero run and the next start code.
    auto fill = [&]() -> bool {
        if (bytes.size() - at >= 2 * kPackBytes + 4 || start + bytes.size() >= size) {
            return true;
        }
        bytes.erase(bytes.begin(), bytes.begin() + static_cast<ssize>(at));
        start += at;
        at = 0;
        const usize have = bytes.size();
        const usize more = static_cast<usize>(std::min<u64>(kReadBytes, size - start - have));
        bytes.resize(have + more);
        return static_cast<bool>(
            file_.file_.read(reinterpret_cast<char*>(bytes.data() + have), static_cast<ssize>(more)));
    };
    u64 reported = 0;
    while (true) {
        if (!fill()) {
            return fail(ErrorCode::io, "The MPEG file could not be read");
        }
        const std::span<const u8> rest = std::span<const u8>(bytes).subspan(at);
        if (rest.empty()) {
            return {};
        }
        if (start + at - reported >= kReadBytes) {
            reported = start + at;
            if (stopped(reported, size)) {
                return fail(ErrorCode::conflict, "The scan was cancelled");
            }
        }
        const usize limit = std::min(rest.size(), kPackBytes);
        const usize zeros = static_cast<usize>(
            std::find_if(rest.begin(), rest.begin() + static_cast<ssize>(limit), [](u8 b) { return b != 0; }) -
            rest.begin());
        if (zeros == limit) {
            // A sector of zeros. The rest of a file that is shorter than a sector is not a pack.
            if (limit == kPackBytes) {
                if (auto ok = add_pack(rest.first(kPackBytes), start + at); !ok.ok()) {
                    return ok;
                }
            }
            at += limit;
            continue;
        }
        const usize used = pack_bytes(rest.first(limit));
        if (used == 0) {
            const u64 where = start + at;
            return fail(ErrorCode::parse, where == 0 ? "The file is not an MPEG program stream"
                                                     : "The MPEG stream has bad data at byte " + std::to_string(where));
        }
        if (used > limit) {
            if (limit < kPackBytes) {
                return fail(ErrorCode::parse, "The last pack of the MPEG stream is not complete");
            }
            return fail(ErrorCode::unsupported,
                        "The MPEG stream has a pack of more than 2324 bytes. A Video CD needs a stream with one pack "
                        "for each sector");
        }
        // Zeros can fill the pack to the size of a sector. The next pack starts at the next start code.
        usize end = used;
        while (end < limit && rest[end] == 0 && !(end + 3 < rest.size() && be32(rest.data() + end) == kPackCode)) {
            ++end;
        }
        if (auto ok = add_pack(rest.first(end), start + at); !ok.ok()) {
            return ok;
        }
        at += end;
    }
}

/// Selects the pictures, then calculates the times of the access points and the playing time.
Result<void> PackScan::make_facts() {
    StreamFacts& facts = file_.facts_;
    for (VideoScanner& scanner : video_) {
        scanner.finish();
    }
    // The high-resolution still, then the still, then the motion video. A stream has one kind of pictures.
    const VideoScanner* pictures = nullptr;
    for (const auto& [index, kind] :
         {std::pair{2, PictureKind::still_high}, std::pair{1, PictureKind::still}, std::pair{0, PictureKind::motion}}) {
        if (video_[static_cast<usize>(index)].pictures > 0) {
            if (facts.picture == PictureKind::none) {
                facts.picture = kind;
                pictures = &video_[static_cast<usize>(index)];
            } else if (kind == PictureKind::motion) {
                return fail(ErrorCode::unsupported, "The MPEG stream has motion video and stills together");
            }
        }
    }
    for (const auto& audio : audio_) {
        if (audio) {
            facts.audio.push_back(*audio);
        }
    }
    if (facts.picture == PictureKind::none && facts.audio.empty()) {
        return fail(ErrorCode::parse, "The MPEG stream has no pictures and no sound");
    }
    const s64 first = first_time_ == kNoTime ? 0 : first_time_;
    if (last_audio_ != kNoTime) {
        facts.duration = last_audio_ - first;
    }
    if (pictures == nullptr) {
        return {};
    }
    facts.width = pictures->width;
    facts.height = pictures->height;
    facts.frames_per_second = pictures->rate;
    facts.pictures = pictures->pictures;
    facts.video_bits_per_second = pictures->bits_per_second;
    // A sequence header at the end can have a block without a picture.
    std::copy_if(pictures->fields.begin(), pictures->fields.end(), std::back_inserter(facts.scan_fields),
                 [&](const ScanField& field) { return field.point < pictures->starts.size(); });
    const f64 frame = pictures->rate > 0 ? static_cast<f64>(kTicksPerSecond) / pictures->rate : 0;
    const s64 video_first = first_video_ == kNoTime ? first : first_video_;
    for (const VideoScanner::Start& start : pictures->starts) {
        // Without a PTS, the time is the number of pictures before the access point.
        const s64 counted = static_cast<s64>(std::llround(start.picture * frame)) + video_first - first;
        facts.access_points.push_back({start.pack, start.time == kNoTime ? counted : start.time - first});
    }
    if (facts.picture == PictureKind::motion) {
        const s64 counted = static_cast<s64>(std::llround(facts.pictures * frame));
        const s64 stamped = last_video_ == kNoTime ? 0 : last_video_ - first + static_cast<s64>(std::llround(frame));
        facts.duration = std::max({facts.duration, counted, stamped});
    }
    return {};
}

/// Selects the reader by the start of the file, then makes the facts.
Result<void> PackScan::run() {
    std::error_code code;
    const u64 size = std::filesystem::file_size(file_.path_, code);
    if (code) {
        return fail(ErrorCode::not_found, "The MPEG file could not be opened: " + path_to_utf8(file_.path_));
    }
    std::array<char, kRiffHead> head{};
    const bool riff = size >= head.size() && file_.file_.read(head.data(), head.size()) &&
                      std::string_view(head.data(), 4) == "RIFF" && std::string_view(head.data() + 8, 4) == "CDXA";
    file_.file_.clear();
    file_.file_.seekg(riff ? static_cast<ssize>(kRiffHead) : 0);
    if (auto ok = riff ? run_sectors(kRiffHead, size) : run_packs(size); !ok.ok()) {
        return ok;
    }
    file_.file_.clear();
    return make_facts();
}

/// Opens the file and runs the scan.
Result<PackFile> PackFile::open(const std::filesystem::path& file, const OpenOptions& options) {
    PackFile out;
    out.path_ = file;
    out.file_.open(file, std::ios::binary);
    if (!out.file_) {
        return fail(ErrorCode::not_found, "The MPEG file could not be opened: " + path_to_utf8(file));
    }
    PackScan scan(out, options);
    if (auto ok = scan.run(); !ok.ok()) {
        return ok.error();
    }
    return out;
}

/// Reads the bytes from the first pack to the last pack at one time, then copies each pack to its place.
Result<void> PackFile::read(u32 first, std::span<u8> out) {
    const usize count = out.size() / kPackBytes;
    if (out.size() % kPackBytes != 0 || first > places_.size() || count > places_.size() - first) {
        return fail(ErrorCode::invalid_argument, "The packs are not in the MPEG file");
    }
    if (count == 0) {
        return {};
    }
    // One read of the file from the first pack to the last pack, then one copy for each pack.
    const u64 start = places_[first].offset;
    const Place& last = places_[first + count - 1];
    buffer_.resize(static_cast<usize>(last.offset + last.size - start));
    file_.seekg(static_cast<ssize>(start));
    if (!file_.read(reinterpret_cast<char*>(buffer_.data()), static_cast<ssize>(buffer_.size()))) {
        file_.clear();
        return fail(ErrorCode::io, "The MPEG file could not be read: " + path_to_utf8(path_));
    }
    for (usize i = 0; i < count; ++i) {
        const Place& place = places_[first + i];
        u8* to = out.data() + i * kPackBytes;
        std::memcpy(to, buffer_.data() + (place.offset - start), place.size);
        std::memset(to + place.size, 0, kPackBytes - place.size);
    }
    return {};
}

/// Uses the picture height, then the frame rate.
VideoSystem StreamFacts::system() const noexcept {
    const bool pal_size = height == 288 || height == 576;
    return pal_size || (height != 240 && height != 480 && frames_per_second == 25) ? VideoSystem::pal
                                                                                   : VideoSystem::ntsc;
}

/// Finds the access point after the time and compares it with the one before.
usize StreamFacts::nearest_access_point(s64 time) const noexcept {
    const auto after = std::lower_bound(access_points.begin(), access_points.end(), time,
                                        [](const AccessPoint& point, s64 t) { return point.time < t; });
    if (after == access_points.begin()) {
        return 0;
    }
    const auto before = after - 1;
    const bool take_after = after != access_points.end() && after->time - time < time - before->time;
    return static_cast<usize>((take_after ? after : before) - access_points.begin());
}

namespace {

/// The picture size that a disc format asks for.
struct PictureRule {
    u32 width;        ///< The width.
    u32 ntsc_height;  ///< The height at 29.97 Hz.
    u32 pal_height;   ///< The height at 25 Hz.
};

/// Gives the picture size of a disc format for a kind of pictures.
PictureRule picture_rule(DiscKind disc, PictureKind kind) noexcept {
    if (kind == PictureKind::still_high) {
        return {704, 480, 576};
    }
    return disc == DiscKind::video_cd ? PictureRule{352, 240, 288} : PictureRule{480, 480, 576};
}

/// Gives a bit rate in kbit/s as text.
std::string kilobits(u32 bits_per_second) {
    return std::to_string(bits_per_second / 1000) + " kbit/s";
}

/// Checks the audio streams of a stream.
void check_audio(const StreamFacts& facts, DiscKind disc, StreamUse use, std::vector<Problem>& out) {
    const bool vcd = disc == DiscKind::video_cd;
    for (const AudioFacts& audio : facts.audio) {
        if (audio.layer != 2) {
            out.push_back({Problem::Level::error,
                           "The sound is MPEG layer " + std::to_string(audio.layer) + ". The disc needs MPEG layer 2"});
        }
        if (audio.rate != 44100) {
            out.push_back({Problem::Level::error, "The sample rate of the sound is " + std::to_string(audio.rate) +
                                                      " Hz. The disc needs 44100 Hz"});
        }
        const u32 kbits = audio.bits_per_second / 1000;
        const bool mono = audio.mode == AudioMode::mono;
        bool good = true;
        if (vcd && use == StreamUse::track) {
            good = kbits == 224 && !mono;
        } else if (vcd) {
            good = mono ? kbits == 64 || kbits == 96 || kbits == 192
                        : kbits == 128 || kbits == 192 || kbits == 224 || kbits == 384;
        } else {
            good = kbits >= 32 && kbits <= 384;
        }
        if (!good) {
            out.push_back({Problem::Level::warning, "The sound has " + kilobits(audio.bits_per_second) +
                                                        (mono ? " mono" : "") +
                                                        ", which is not a rate of the standard"});
        }
    }
    if (vcd && use == StreamUse::track && facts.audio.empty()) {
        out.push_back({Problem::Level::warning, "The track has no sound. Some players need sound in each track"});
    }
}

}  // namespace

/// Checks the codec, the size, the rates and the sound.
std::vector<Problem> check_stream(const StreamFacts& facts, DiscKind disc, StreamUse use) {
    using Level = Problem::Level;
    std::vector<Problem> out;
    const bool vcd = disc == DiscKind::video_cd;
    if (facts.mpeg2 == vcd) {
        out.push_back({Level::error, vcd ? "The stream is MPEG-2. A Video CD needs MPEG-1"
                                         : "The stream is MPEG-1. A Super Video CD needs MPEG-2"});
    }
    if (use == StreamUse::track && facts.picture != PictureKind::motion) {
        out.push_back({Level::error, "A track needs motion video"});
    }
    if (facts.picture != PictureKind::none) {
        const PictureRule rule = picture_rule(disc, facts.picture);
        const bool pal = facts.system() == VideoSystem::pal;
        const u32 height = pal ? rule.pal_height : rule.ntsc_height;
        if (facts.width != rule.width || facts.height != height) {
            out.push_back({Level::error, "The picture is " + std::to_string(facts.width) + "x" +
                                             std::to_string(facts.height) + ". The disc needs " +
                                             std::to_string(rule.width) + "x" + std::to_string(height)});
        }
        const f64 rate = facts.frames_per_second;
        const bool ntsc_rate = std::abs(rate - 30000.0 / 1001) < 0.01 || std::abs(rate - 24000.0 / 1001) < 0.01;
        if (pal ? rate != 25 : !ntsc_rate) {
            out.push_back({Level::error, "The frame rate does not agree with the picture height"});
        }
    }
    if (facts.picture == PictureKind::motion) {
        if (facts.access_points.empty()) {
            out.push_back({Level::error, "The video has no picture where a player can start"});
        }
        if (vcd && facts.video_bits_per_second != 1150000 && facts.video_bits_per_second != 1151929 &&
            facts.video_bits_per_second != 1152000) {
            out.push_back(
                {Level::warning, "The video rate is " +
                                     (facts.video_bits_per_second == 0 ? std::string("variable")
                                                                       : kilobits(facts.video_bits_per_second)) +
                                     ". The standard has 1150 kbit/s"});
        }
    }
    // One sector holds one pack, so a stream with a higher rate does not arrive in time. The rate in the pack header
    // can count the full raw sectors: 75 sectors a second for a Video CD, and 150 for a Super Video CD.
    const u32 most = fs::kRawSectorBytes * (vcd ? 75 : 150);
    if (facts.mux_bytes_per_second > most) {
        out.push_back({Level::warning, "The rate of the stream is " + kilobits(facts.mux_bytes_per_second * 8) +
                                           ". The disc gives " + kilobits(most * 8)});
    }
    check_audio(facts, disc, use, out);
    return out;
}

}  // namespace dc::vcd
