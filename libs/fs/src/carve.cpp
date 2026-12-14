// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The search for lost files by their headers (find_lost_files). The structure of each format comes from its public
// specification: JPEG (ITU-T T.81), PNG (ISO/IEC 15948), GIF89a, BMP, RIFF, ISO/IEC 14496-12 (MP4 boxes), MPEG-1 and
// MPEG-2 audio frame headers with ID3v2, Ogg (RFC 3533), FLAC (RFC 9639), PDF (ISO 32000), the ZIP APPNOTE and the
// 7z format description.

#include "deckcast/fs/recover.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
#include <utility>

namespace dc::fs {

namespace {

/// The bytes of one cached window of the search stream.
constexpr u64 kWindow = 64 * 1024;
/// The bytes after the start of a PDF or FLAC file that the search reads at most to find its end.
constexpr u64 kOpenEndedLimit = u64{64} << 20U;

/// The byte ranges of a source, read as one stream, through a cache of one window.
class SpaceReader {
public:
    /// Keeps the source and the ranges, without empty ranges.
    SpaceReader(BlockSource& source, const std::vector<Extent>& ranges) : source_(&source) {
        for (const auto& e : ranges) {
            if (e.length > 0) {
                starts_.push_back(total_);
                ranges_.push_back(e);
                total_ += e.length;
            }
        }
    }

    /// Gives the bytes of the stream.
    [[nodiscard]] u64 size() const noexcept { return total_; }

    /// Copies bytes of the stream from a position. Bytes after the end of the stream are zeros; gives false when a
    /// read of the source fails.
    bool read(u64 at, std::span<u8> out) {
        for (usize done = 0; done < out.size();) {
            const u64 pos = at + done;
            if (pos >= total_) {
                std::fill(out.begin() + static_cast<std::ptrdiff_t>(done), out.end(), u8{0});
                return true;
            }
            const u64 window = pos / kWindow * kWindow;
            if (window != window_at_ || window_.empty()) {
                if (!load(window)) {
                    return false;
                }
            }
            const usize inside = static_cast<usize>(pos - window);
            const usize n = std::min(out.size() - done, window_.size() - inside);
            std::copy_n(window_.begin() + static_cast<std::ptrdiff_t>(inside), n,
                        out.begin() + static_cast<std::ptrdiff_t>(done));
            done += n;
        }
        return true;
    }

    /// Gives one byte of the stream, or 0 after its end.
    u8 byte(u64 at) {
        std::array<u8, 1> b{};
        (void)read(at, b);
        return b[0];
    }

    /// Gives the byte ranges of the source that hold bytes of the stream.
    [[nodiscard]] std::vector<Extent> map(u64 at, u64 length) const {
        std::vector<Extent> out;
        auto it = std::upper_bound(starts_.begin(), starts_.end(), at);
        usize i = static_cast<usize>(it - starts_.begin()) - 1;
        while (length > 0 && i < ranges_.size()) {
            const u64 inside = at - starts_[i];
            const u64 n = std::min(length, ranges_[i].length - inside);
            const u64 block = ranges_[i].block + inside;
            if (!out.empty() && out.back().block + out.back().length == block) {
                out.back().length += n;
            } else {
                out.push_back({block, n});
            }
            at += n;
            length -= n;
            ++i;
        }
        return out;
    }

private:
    /// Reads a window of the stream from the ranges.
    bool load(u64 window) {
        window_.assign(static_cast<usize>(std::min(kWindow, total_ - window)), 0);
        window_at_ = window;
        auto it = std::upper_bound(starts_.begin(), starts_.end(), window);
        usize i = static_cast<usize>(it - starts_.begin()) - 1;
        for (usize done = 0; done < window_.size() && i < ranges_.size(); ++i) {
            const u64 inside = window + done - starts_[i];
            const usize n = static_cast<usize>(std::min<u64>(window_.size() - done, ranges_[i].length - inside));
            if (!source_->read_bytes(ranges_[i].block + inside, std::span<u8>(window_).subspan(done, n)).ok()) {
                window_.clear();
                return false;
            }
            done += n;
        }
        return true;
    }

    BlockSource* source_;
    std::vector<Extent> ranges_;
    std::vector<u64> starts_;
    u64 total_{0};
    std::vector<u8> window_;
    u64 window_at_{0};
};

/// Reads a big-endian u16 of the stream.
u16 be16(SpaceReader& r, u64 at) {
    std::array<u8, 2> b{};
    (void)r.read(at, b);
    return static_cast<u16>((b[0] << 8U) | b[1]);
}

/// Reads a big-endian u32 of the stream.
u32 be32(SpaceReader& r, u64 at) {
    std::array<u8, 4> b{};
    (void)r.read(at, b);
    return (static_cast<u32>(b[0]) << 24U) | (static_cast<u32>(b[1]) << 16U) | (static_cast<u32>(b[2]) << 8U) | b[3];
}

/// Reads a little-endian u16 of the stream.
u16 le16(SpaceReader& r, u64 at) {
    std::array<u8, 2> b{};
    (void)r.read(at, b);
    return static_cast<u16>(b[0] | (b[1] << 8U));
}

/// Reads a little-endian u32 of the stream.
u32 le32(SpaceReader& r, u64 at) {
    std::array<u8, 4> b{};
    (void)r.read(at, b);
    return static_cast<u32>(b[0]) | (static_cast<u32>(b[1]) << 8U) | (static_cast<u32>(b[2]) << 16U) |
           (static_cast<u32>(b[3]) << 24U);
}

/// Reads a little-endian u64 of the stream.
u64 le64(SpaceReader& r, u64 at) {
    return static_cast<u64>(le32(r, at)) | (static_cast<u64>(le32(r, at + 4)) << 32U);
}

/// Tells if bytes of the stream are the same as text.
bool has(SpaceReader& r, u64 at, std::string_view text) {
    std::array<u8, 16> b{};
    const usize n = std::min(text.size(), b.size());
    (void)r.read(at, std::span<u8>(b.data(), n));
    return std::memcmp(b.data(), text.data(), n) == 0;
}

/// A file that a format parser found: its length, its extension and the confidence.
struct Found {
    u64 length{0};
    std::string extension;
    Confidence confidence{Confidence::high};
};

/// The end of a JPEG file: the markers with their lengths, and the entropy-coded data after each SOS marker up to
/// the next marker that is not a stuffed byte or a restart marker. The file ends after EOI (FFD9).
std::optional<Found> jpeg_length(SpaceReader& r, u64 start, u64 limit) {
    u64 at = start + 2;
    bool frame = false;
    while (at - start < limit) {
        if (r.byte(at) != 0xFF) {
            return std::nullopt;
        }
        u8 m = r.byte(at + 1);
        while (m == 0xFF) {  // Fill bytes.
            ++at;
            m = r.byte(at + 1);
        }
        if (m == 0xD9) {
            return frame ? std::optional<Found>(Found{at + 2 - start, "jpg"}) : std::nullopt;
        }
        if (m == 0x01 || (m >= 0xD0 && m <= 0xD7)) {
            at += 2;
            continue;
        }
        if (m < 0xC0 || m == 0xD8) {
            return std::nullopt;
        }
        const u16 length = be16(r, at + 2);
        if (length < 2) {
            return std::nullopt;
        }
        if ((m >= 0xC0 && m <= 0xC3) || (m >= 0xC5 && m <= 0xC7) || (m >= 0xC9 && m <= 0xCB) ||
            (m >= 0xCD && m <= 0xCF)) {
            frame = true;
        }
        at += 2 + u64{length};
        if (m != 0xDA) {
            continue;
        }
        // The entropy-coded data: find the next marker.
        std::array<u8, 4096> buffer{};
        bool marker = false;
        while (!marker && at - start < limit) {
            if (!r.read(at, buffer)) {
                return std::nullopt;
            }
            for (usize i = 0; i + 1 < buffer.size(); ++i) {
                if (buffer[i] == 0xFF && buffer[i + 1] != 0x00 && !(buffer[i + 1] >= 0xD0 && buffer[i + 1] <= 0xD7)) {
                    at += i;
                    marker = true;
                    break;
                }
            }
            if (!marker) {
                at += buffer.size() - 1;
            }
        }
    }
    return std::nullopt;
}

/// The end of a PNG file: the chunks after the signature, up to IEND. The first chunk must be IHDR.
std::optional<Found> png_length(SpaceReader& r, u64 start, u64 limit) {
    u64 at = start + 8;
    if (!has(r, at + 4, "IHDR")) {
        return std::nullopt;
    }
    while (at - start < limit) {
        const u32 length = be32(r, at);
        std::array<u8, 4> type{};
        (void)r.read(at + 4, type);
        if (length > 0x7FFFFFFFU || !std::all_of(type.begin(), type.end(), [](u8 c) {
                return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
            })) {
            return std::nullopt;
        }
        at += 12 + u64{length};
        if (std::memcmp(type.data(), "IEND", 4) == 0) {
            return Found{at - start, "png"};
        }
    }
    return std::nullopt;
}

/// Skips the data sub-blocks of a GIF block: each has a size byte, and a size of 0 ends them.
u64 gif_sub_blocks(SpaceReader& r, u64 at, u64 end) {
    while (at < end) {
        const u8 size = r.byte(at);
        ++at;
        if (size == 0) {
            break;
        }
        at += size;
    }
    return at;
}

/// The end of a GIF file: the screen descriptor with its color table, then the image and extension blocks, up to
/// the trailer (3Bh).
std::optional<Found> gif_length(SpaceReader& r, u64 start, u64 limit) {
    if (!has(r, start, "GIF87a") && !has(r, start, "GIF89a")) {
        return std::nullopt;
    }
    const u8 flags = r.byte(start + 10);
    u64 at = start + 13;
    if ((flags & 0x80U) != 0) {
        at += 3 * (u64{2} << (flags & 7U));
    }
    const u64 end = start + limit;
    while (at < end) {
        const u8 block = r.byte(at);
        if (block == 0x3B) {
            return Found{at + 1 - start, "gif"};
        }
        if (block == 0x21) {
            at = gif_sub_blocks(r, at + 2, end);
        } else if (block == 0x2C) {
            const u8 local = r.byte(at + 9);
            at += 10;
            if ((local & 0x80U) != 0) {
                at += 3 * (u64{2} << (local & 7U));
            }
            at = gif_sub_blocks(r, at + 1, end);  // After the LZW minimum code size.
        } else {
            return std::nullopt;
        }
    }
    return std::nullopt;
}

/// The size of a BMP file from its file header, when the header is valid.
std::optional<Found> bmp_length(SpaceReader& r, u64 start, u64 limit) {
    const u32 size = le32(r, start + 2);
    const u32 offset = le32(r, start + 10);
    const u32 dib = le32(r, start + 14);
    const bool dib_ok = dib == 12 || dib == 40 || dib == 52 || dib == 56 || dib == 108 || dib == 124;
    if (le32(r, start + 6) != 0 || !dib_ok || offset < 14 + dib || offset >= size || size > limit) {
        return std::nullopt;
    }
    return Found{size, "bmp"};
}

/// The size of a RIFF file (WAV, AVI or WebP) from its header.
std::optional<Found> riff_length(SpaceReader& r, u64 start, u64 limit) {
    const u64 size = u64{le32(r, start + 4)} + 8;
    std::string extension;
    if (has(r, start + 8, "WAVE")) {
        extension = "wav";
    } else if (has(r, start + 8, "AVI ")) {
        extension = "avi";
    } else if (has(r, start + 8, "WEBP")) {
        extension = "webp";
    } else {
        return std::nullopt;
    }
    if (size < 12 || size > limit) {
        return std::nullopt;
    }
    return Found{size, extension};
}

/// Tells if four bytes are a top-level box type of an MP4 or QuickTime file.
bool top_level_box(const std::array<u8, 4>& t) {
    static constexpr std::array<std::string_view, 14> kTypes{"ftyp", "moov", "mdat", "free", "skip", "wide", "uuid",
                                                             "meta", "moof", "mfra", "pdin", "styp", "sidx", "pnot"};
    return std::any_of(kTypes.begin(), kTypes.end(),
                       [&](std::string_view k) { return std::memcmp(k.data(), t.data(), 4) == 0; });
}

/// The end of an MP4 or QuickTime file: the top-level boxes from ftyp, while the next box has a known type. It
/// needs a moov box and a mdat box. The major brand gives the extension.
std::optional<Found> mp4_length(SpaceReader& r, u64 start, u64 limit) {
    u64 at = start;
    bool moov = false;
    bool mdat = false;
    while (at - start < limit) {
        u64 size = be32(r, at);
        std::array<u8, 4> type{};
        (void)r.read(at + 4, type);
        if (!top_level_box(type)) {
            break;
        }
        if (size == 1) {
            size = (static_cast<u64>(be32(r, at + 8)) << 32U) | be32(r, at + 12);
        }
        if (size < 8) {
            break;  // A box of size 0 goes to the end of the file, which the search does not know.
        }
        moov = moov || std::memcmp(type.data(), "moov", 4) == 0;
        mdat = mdat || std::memcmp(type.data(), "mdat", 4) == 0;
        at += size;
    }
    if (!moov || !mdat || at - start > limit) {
        return std::nullopt;
    }
    std::string extension = "mp4";
    if (has(r, start + 8, "qt  ")) {
        extension = "mov";
    } else if (has(r, start + 8, "M4A ")) {
        extension = "m4a";
    }
    return Found{at - start, extension};
}

/// Gives the bytes of an MPEG audio frame from its 4-byte header, or 0 when the header is not valid.
u64 mpeg_frame_bytes(u32 h) {
    if ((h >> 21U) != 0x7FF) {
        return 0;
    }
    const u32 version = (h >> 19U) & 3U;  // 0: MPEG 2.5, 2: MPEG 2, 3: MPEG 1.
    const u32 layer = (h >> 17U) & 3U;    // 1: III, 2: II, 3: I.
    const u32 bitrate_index = (h >> 12U) & 15U;
    const u32 rate_index = (h >> 10U) & 3U;
    const u32 padding = (h >> 9U) & 1U;
    if (version == 1 || layer == 0 || bitrate_index == 0 || bitrate_index == 15 || rate_index == 3) {
        return 0;
    }
    static constexpr std::array<std::array<u16, 15>, 5> kBitrates{{
        {0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448},  // MPEG 1, layer I.
        {0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384},     // MPEG 1, layer II.
        {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320},      // MPEG 1, layer III.
        {0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256},     // MPEG 2 and 2.5, layer I.
        {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160},          // MPEG 2 and 2.5, layers II and III.
    }};
    static constexpr std::array<u32, 3> kRates{44100, 48000, 32000};
    const bool mpeg1 = version == 3;
    const u32 rate = kRates[rate_index] >> (version == 3 ? 0U : version == 2 ? 1U : 2U);
    const usize row = mpeg1 ? 3 - layer : layer == 3 ? 3 : 4;
    const u64 bitrate = u64{kBitrates[row][bitrate_index]} * 1000;
    if (layer == 3) {
        return (12 * bitrate / rate + padding) * 4;
    }
    if (layer == 1 && !mpeg1) {
        return 72 * bitrate / rate + padding;
    }
    return 144 * bitrate / rate + padding;
}

/// The end of an MP3 file with an ID3v2 tag: the tag, then the frames while their headers are valid, then an ID3v1
/// tag ("TAG", 128 bytes) when one follows. It needs at least two frames.
std::optional<Found> mp3_length(SpaceReader& r, u64 start, u64 limit) {
    std::array<u8, 10> tag{};
    (void)r.read(start, tag);
    if (tag[3] < 2 || tag[3] > 4 || std::any_of(tag.begin() + 6, tag.end(), [](u8 b) { return b >= 0x80; })) {
        return std::nullopt;
    }
    const u64 tag_bytes = (u64{tag[6]} << 21U) | (u64{tag[7]} << 14U) | (u64{tag[8]} << 7U) | tag[9];
    u64 at = start + 10 + tag_bytes + ((tag[5] & 0x10U) != 0 ? 10 : 0);
    // Some writers put zeros between the tag and the first frame.
    for (u64 n = 0; n < 4096 && r.byte(at) == 0; ++n) {
        ++at;
    }
    u64 frames = 0;
    while (at - start < limit) {
        const u64 bytes = mpeg_frame_bytes(be32(r, at));
        if (bytes == 0) {
            break;
        }
        at += bytes;
        ++frames;
    }
    if (frames < 2) {
        return std::nullopt;
    }
    if (has(r, at, "TAG")) {
        at += 128;
    }
    return Found{at - start, "mp3"};
}

/// The end of an Ogg file: the pages from the first one (with the beginning-of-stream flag) while each next page has
/// the capture pattern; it ends after the page with the end-of-stream flag of the first stream. The first packet
/// gives the extension.
std::optional<Found> ogg_length(SpaceReader& r, u64 start, u64 limit) {
    if (r.byte(start + 4) != 0 || (r.byte(start + 5) & 0x02U) == 0) {
        return std::nullopt;
    }
    const u32 serial = le32(r, start + 14);
    u64 at = start;
    while (at - start < limit && has(r, at, "OggS") && r.byte(at + 4) == 0) {
        const u8 segments = r.byte(at + 26);
        std::vector<u8> table(segments);
        (void)r.read(at + 27, table);
        u64 body = 0;
        for (const u8 s : table) {
            body += s;
        }
        const bool last = (r.byte(at + 5) & 0x04U) != 0 && le32(r, at + 14) == serial;
        at += 27 + u64{segments} + body;
        if (last) {
            const u64 head = start + 28 + r.byte(start + 26) - 1;
            std::string extension = "ogg";
            if (has(r, head, "OpusHead")) {
                extension = "opus";
            } else if (has(r, head, "\x80theora")) {
                extension = "ogv";
            }
            return Found{at - start, extension};
        }
    }
    return std::nullopt;
}

/// The ZIP kinds that have their own extension, from the names of the central directory.
std::string zip_extension(SpaceReader& r, u64 central, u64 central_end) {
    bool content_types = false;
    std::string folder;
    bool manifest = false;
    for (u64 at = central; at + 46 <= central_end && has(r, at, "PK\x01\x02");) {
        const u16 name_length = le16(r, at + 28);
        const u64 next = at + 46 + name_length + le16(r, at + 30) + le16(r, at + 32);
        std::string name(name_length, '\0');
        (void)r.read(at + 46, std::span<u8>(reinterpret_cast<u8*>(name.data()), name.size()));
        content_types = content_types || name == "[Content_Types].xml";
        manifest = manifest || name == "META-INF/MANIFEST.MF";
        for (const char* f : {"word/", "xl/", "ppt/"}) {
            if (name.rfind(f, 0) == 0) {
                folder = f;
            }
        }
        at = next;
    }
    if (content_types && folder == "word/") {
        return "docx";
    }
    if (content_types && folder == "xl/") {
        return "xlsx";
    }
    if (content_types && folder == "ppt/") {
        return "pptx";
    }
    return manifest ? "jar" : "zip";
}

/// The end of a ZIP file: the end of central directory record after the local headers, whose offset and size of
/// the central directory agree with the place where it is found. The first local file "mimetype" gives the
/// OpenDocument and EPUB kinds.
std::optional<Found> zip_length(SpaceReader& r, u64 start, u64 limit) {
    std::array<u8, 4096> buffer{};
    for (u64 at = start + 4; at - start < limit;) {
        if (!r.read(at, buffer)) {
            return std::nullopt;
        }
        for (usize i = 0; i + 4 <= buffer.size(); ++i) {
            if (std::memcmp(buffer.data() + i, "PK\x05\x06", 4) != 0) {
                continue;
            }
            const u64 eocd = at + i;
            const u64 central_size = le32(r, eocd + 12);
            const u64 central_at = le32(r, eocd + 16);
            if (central_at + central_size != eocd - start) {
                continue;
            }
            const u64 length = eocd + 22 + le16(r, eocd + 20) - start;
            std::string extension = zip_extension(r, start + central_at, eocd);
            if (le16(r, start + 26) == 8 && has(r, start + 30, "mimetype")) {
                const u64 data = start + 30 + 8 + le16(r, start + 28);
                if (has(r, data, "application/epub")) {
                    extension = "epub";
                } else if (has(r, data, "application/vnd.oasis.opendocument.text")) {
                    extension = "odt";
                } else if (has(r, data, "application/vnd.oasis.opendocument.spreadsheet")) {
                    extension = "ods";
                } else if (has(r, data, "application/vnd.oasis.opendocument.presentation")) {
                    extension = "odp";
                }
            }
            return length <= limit ? std::optional<Found>(Found{length, extension}) : std::nullopt;
        }
        at += buffer.size() - 3;
    }
    return std::nullopt;
}

/// The size of a 7z file from its start header: 32 bytes, then the next header at its offset with its size.
std::optional<Found> sevenzip_length(SpaceReader& r, u64 start, u64 limit) {
    const u64 offset = le64(r, start + 12);
    const u64 size = le64(r, start + 20);
    if (offset > limit || size > limit || 32 + offset + size > limit || size == 0) {
        return std::nullopt;
    }
    return Found{32 + offset + size, "7z"};
}

/// Tells if an aligned position of the stream starts a file of a known format or a sector of zeros, which ends a
/// file whose end the search must guess.
bool boundary(SpaceReader& r, u64 at, u32 alignment) {
    std::vector<u8> b(alignment);
    (void)r.read(at, b);
    if (std::all_of(b.begin(), b.end(), [](u8 x) { return x == 0; })) {
        return true;
    }
    static constexpr std::array<std::string_view, 9> kHeads{
        std::string_view("\xFF\xD8\xFF", 3), "\x89PNG", "GIF8", "RIFF", "ID3", "OggS", "fLaC", "%PDF-", "PK\x03\x04"};
    return std::any_of(kHeads.begin(), kHeads.end(),
                       [&](std::string_view h) { return std::memcmp(b.data(), h.data(), h.size()) == 0; });
}

/// The end of a FLAC file is not in its header: the metadata blocks (the last one has bit 7 of its type set), then
/// the frames up to the next aligned boundary. The confidence is low.
std::optional<Found> flac_length(SpaceReader& r, u64 start, u64 limit, u32 alignment) {
    u64 at = start + 4;
    for (int n = 0; n < 128; ++n) {
        const u32 header = be32(r, at);
        at += 4 + (header & 0xFFFFFFU);
        if ((header & 0x80000000U) != 0) {
            break;
        }
    }
    if ((be16(r, at) & 0xFFFEU) != 0xFFF8U) {
        return std::nullopt;
    }
    u64 end = (at + alignment - 1) / alignment * alignment;
    while (end - start < std::min(limit, kOpenEndedLimit) && end < r.size() && !boundary(r, end, alignment)) {
        end += alignment;
    }
    // Zeros at the end of the last sector are slack, not audio.
    while (end > at && r.byte(end - 1) == 0) {
        --end;
    }
    return Found{std::min(end, r.size()) - start, "flac", Confidence::low};
}

/// The end of a PDF file: the last "%%EOF" (with its line end) before the next aligned boundary. Incremental
/// updates add more "%%EOF" lines, so the last one counts. The confidence is medium.
std::optional<Found> pdf_length(SpaceReader& r, u64 start, u64 limit, u32 alignment) {
    std::optional<u64> last;
    std::vector<u8> sector(alignment + 8);
    for (u64 at = start; at - start < std::min(limit, kOpenEndedLimit) && at < r.size(); at += alignment) {
        if (at != start && boundary(r, at, alignment)) {
            break;
        }
        (void)r.read(at, sector);
        for (usize i = 0; i + 5 <= sector.size(); ++i) {
            if (std::memcmp(sector.data() + i, "%%EOF", 5) == 0 && i < alignment) {
                u64 end = at + i + 5;
                if (r.byte(end) == '\r') {
                    ++end;
                }
                if (r.byte(end) == '\n') {
                    ++end;
                }
                last = end;
            }
        }
    }
    if (!last) {
        return std::nullopt;
    }
    return Found{*last - start, "pdf", Confidence::medium};
}

/// Finds the format of the bytes at a position and gives the file that starts there.
std::optional<Found> file_at(SpaceReader& r, u64 at, const std::array<u8, 16>& head, u64 limit, u32 alignment) {
    const auto starts = [&](std::string_view magic) {
        return std::memcmp(head.data(), magic.data(), magic.size()) == 0;
    };
    if (starts(std::string_view("\xFF\xD8\xFF", 3))) {
        return jpeg_length(r, at, limit);
    }
    if (starts("\x89PNG\r\n\x1A\n")) {
        return png_length(r, at, limit);
    }
    if (starts("GIF8")) {
        return gif_length(r, at, limit);
    }
    if (starts("BM")) {
        return bmp_length(r, at, limit);
    }
    if (starts("RIFF")) {
        return riff_length(r, at, limit);
    }
    if (std::memcmp(head.data() + 4, "ftyp", 4) == 0) {
        return mp4_length(r, at, limit);
    }
    if (starts("ID3")) {
        return mp3_length(r, at, limit);
    }
    if (starts("OggS")) {
        return ogg_length(r, at, limit);
    }
    if (starts("fLaC")) {
        return flac_length(r, at, limit, alignment);
    }
    if (starts("%PDF-")) {
        return pdf_length(r, at, limit, alignment);
    }
    if (starts(std::string_view("PK\x03\x04", 4))) {
        return zip_length(r, at, limit);
    }
    if (starts(std::string_view("7z\xBC\xAF\x27\x1C", 6))) {
        return sevenzip_length(r, at, limit);
    }
    return std::nullopt;
}

}  // namespace

/// Reads the head of each aligned position; a file that a parser finds goes to the list, and the search goes on
/// after its end.
Result<std::vector<RecoveredFile>> find_lost_files(BlockSource& source, const std::vector<Extent>& ranges,
                                                   const LostFileOptions& options) {
    if (options.alignment == 0 || (options.alignment & (options.alignment - 1)) != 0) {
        return fail(ErrorCode::invalid_argument, "The alignment of the search must be a power of two");
    }
    SpaceReader r(source, ranges);
    std::vector<RecoveredFile> out;
    std::array<u8, 16> head{};
    for (u64 at = 0; at < r.size() && out.size() < options.max_files;) {
        if (!r.read(at, head)) {
            return fail(ErrorCode::io, "A read of the source failed during the search for lost files");
        }
        const u64 limit = std::min(options.max_file_bytes, r.size() - at);
        auto found = file_at(r, at, head, limit, options.alignment);
        if (!found || found->length == 0 || found->length > limit) {
            at += options.alignment;
            continue;
        }
        RecoveredFile item;
        item.entry.extents = r.map(at, found->length);
        std::array<char, 40> name{};
        std::snprintf(name.data(), name.size(), "lost_%08llx.",
                      static_cast<unsigned long long>(item.entry.extents.front().block));
        item.entry.name = std::string(name.data()) + found->extension;
        item.entry.size = found->length;
        item.path = "/" + item.entry.name;
        item.kind = RecoveredKind::lost;
        item.confidence = found->confidence;
        out.push_back(std::move(item));
        at += (found->length + options.alignment - 1) / options.alignment * options.alignment;
    }
    return out;
}

}  // namespace dc::fs
