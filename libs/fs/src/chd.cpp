// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The CHD format has no published specification. The facts are in the clean-room note of the console discs, and chdman
// is the black box of the tests.

#include "chd.hpp"

#include "bit_reader.hpp"
#include "codecs.hpp"
#include "flac_frame.hpp"
#include "image_io.hpp"

#include <deckcast/base/hash.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/fs/cd_sector.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs::detail {

namespace {

constexpr std::string_view kMagic = "MComprHD";
constexpr usize kHeaderBytes = 124;
/// The bytes of a CD frame: a raw sector and its sub-channel.
constexpr usize kFrameBytes = kRawSectorBytes + kSubchannelBytes;
/// The tracks of a CD start at a multiple of 4 frames.
constexpr u64 kTrackFrames = 4;
constexpr u32 kMaxHunk = 16U << 20U;
constexpr usize kMaxMetadata = 1U << 16U;
constexpr s32 kHighDensityLba = 45000;
constexpr std::array<u8, 12> kSync{0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0};

/// Gives the number of a tag of four characters.
constexpr u32 tag(std::string_view text) noexcept {
    u32 value = 0;
    for (const char c : text) {
        value = value << 8U | static_cast<u8>(c);
    }
    return value;
}

/// How the bytes of a hunk are compressed.
enum class Method : u8 {
    none,     ///< No codec.
    deflate,  ///< Raw deflate.
    lzma,     ///< Raw LZMA.
    zstd,     ///< Zstandard.
    huffman,  ///< Huffman codes of the bytes.
    flac,     ///< FLAC frames of 16-bit stereo sound.
};

/// One of the four codecs of a file.
struct Codec {
    u32 name{0};                  ///< The tag.
    Method method{Method::none};  ///< The method.
    bool cd{false};               ///< The hunk has CD frames: the sectors, then their sub-channel in deflate data.
};

/// The codecs that the reader knows.
constexpr std::array kCodecs{
    Codec{tag("zlib"), Method::deflate, false}, Codec{tag("lzma"), Method::lzma, false},
    Codec{tag("zstd"), Method::zstd, false},    Codec{tag("huff"), Method::huffman, false},
    Codec{tag("flac"), Method::flac, false},    Codec{tag("cdzl"), Method::deflate, true},
    Codec{tag("cdlz"), Method::lzma, true},     Codec{tag("cdzs"), Method::zstd, true},
    Codec{tag("cdfl"), Method::flac, true},
};

/// Where the bytes of a hunk are.
enum class HunkKind : u8 {
    codec0,  ///< Compressed with the first codec. The next three values are the other codecs.
    codec1,
    codec2,
    codec3,
    plain,   ///< The bytes as they are.
    self,    ///< The same bytes as an earlier hunk.
    parent,  ///< Bytes of the parent file.
    zero,    ///< No bytes in the file: zeros. Only in a file without compression.
};

/// One hunk of the map.
struct Hunk {
    u64 offset{0};                  ///< The byte in the file, or the number of the other hunk.
    u32 stored{0};                  ///< The stored bytes.
    u16 crc{0};                     ///< The CRC-16 of the hunk, when the file is compressed.
    HunkKind kind{HunkKind::zero};  ///< Where the bytes are.
};

/// Gives the error of a damaged file.
Error damaged(const char* what) {
    return {ErrorCode::parse, std::string("The CHD file has ") + what};
}

/// A decoder of canonical Huffman codes of up to 16 bits, with a table for all values of the longest code.
class HuffmanDecoder {
public:
    /// Makes the table. The longest codes have the lowest values.
    /// @param lengths The bits of the code of each symbol, or 0 for a symbol that is not used.
    /// @param max_bits The bits of the longest code.
    HuffmanDecoder(std::span<const u8> lengths, u32 max_bits) : max_bits_(max_bits), table_(usize{1} << max_bits) {
        std::array<u32, 33> first{};
        for (const u8 length : lengths) {
            first[length] += length != 0 ? 1U : 0U;
        }
        // Each length starts at half of the end of the length above it.
        u32 code = 0;
        for (u32 length = 32; length > 0; --length) {
            const u32 next = (code + first[length]) >> 1U;
            first[length] = code;
            code = next;
        }
        for (usize symbol = 0; symbol < lengths.size(); ++symbol) {
            const u32 length = lengths[symbol];
            if (length == 0 || length > max_bits_) {
                continue;
            }
            const usize start = usize{first[length]++} << (max_bits_ - length);
            const usize count = usize{1} << (max_bits_ - length);
            for (usize i = start; i < std::min(start + count, table_.size()); ++i) {
                table_[i] = {static_cast<u8>(symbol), static_cast<u8>(length)};
            }
        }
    }

    /// Reads one symbol. A code that no symbol has gives 0 and uses no bits.
    u32 decode(MsbBitReader& in) const noexcept {
        const Entry entry = table_[in.peek(max_bits_)];
        in.skip(entry.bits);
        return entry.symbol;
    }

private:
    /// A symbol and the bits of its code.
    struct Entry {
        u8 symbol{0};
        u8 bits{0};
    };
    u32 max_bits_;
    std::vector<Entry> table_;
};

/// Reads the code lengths of the 16 symbols of the map: 4 bits each. A 1 starts a run or a length of 1.
HuffmanDecoder read_map_tree(MsbBitReader& in) {
    std::array<u8, 16> lengths{};
    for (usize i = 0; i < lengths.size() && !in.overrun();) {
        u32 length = in.bits(4);
        u32 count = 1;
        if (length == 1) {
            length = in.bits(4);
            count = length == 1 ? 1 : in.bits(4) + 3;
        }
        for (; count > 0 && i < lengths.size(); --count) {
            lengths[i++] = static_cast<u8>(length);
        }
    }
    return {lengths, 8};
}

/// Expands a hunk of the "huff" codec: a small tree of 24 symbols has the lengths of the codes of the 256 bytes.
Result<void> expand_huffman(std::span<const u8> stored, std::span<u8> out) {
    MsbBitReader in(stored);
    std::array<u8, 24> small{};
    small[0] = static_cast<u8>(in.bits(3));
    const usize first = in.bits(3) + 1;
    for (usize i = first; i < small.size(); ++i) {
        const u32 length = in.bits(3);
        if (length == 7) {
            break;
        }
        small[i] = static_cast<u8>(length);
    }
    const HuffmanDecoder small_tree(small, 6);
    std::array<u8, 256> lengths{};
    u8 last = 0;
    for (usize i = 0; i < lengths.size() && !in.overrun();) {
        if (const u32 value = small_tree.decode(in); value != 0) {
            last = static_cast<u8>(value - 1);
            lengths[i++] = last;
            continue;
        }
        u32 count = in.bits(3) + 2;
        count += count == 9 ? in.bits(8) : 0;
        for (; count > 0 && i < lengths.size(); --count) {
            lengths[i++] = last;
        }
    }
    const HuffmanDecoder tree(lengths, 16);
    for (u8& byte : out) {
        byte = static_cast<u8>(tree.decode(in));
    }
    return in.overrun() ? Result<void>(damaged("a hunk that is too short")) : Result<void>();
}

/// Expands FLAC data to bytes. Gives the bytes that the frames use.
/// @param stored The frames.
/// @param big_endian The order of the bytes of a sample in out.
/// @param out The samples.
Result<usize> expand_flac(std::span<const u8> stored, bool big_endian, std::span<u8> out) {
    std::vector<s16> samples(out.size() / 2);
    auto used = decode_flac_frames(stored, samples);
    if (used.ok()) {
        for (usize i = 0; i < samples.size(); ++i) {
            const auto value = static_cast<u16>(samples[i]);
            if (big_endian) {
                put_be16(&out[i * 2], value);
            } else {
                put_le16(&out[i * 2], value);
            }
        }
    }
    return used;
}

/// Expands the stored bytes of a hunk, or of the sectors of a CD hunk.
Result<void> expand(Method method, std::span<const u8> stored, std::span<u8> out) {
    /// Checks that a codec filled the hunk.
    const auto full = [&out](const Result<usize>& written) -> Result<void> {
        if (!written.ok()) {
            return written.error();
        }
        return written.value() == out.size() ? Result<void>() : Result<void>(damaged("a hunk that is too short"));
    };
    switch (method) {
        case Method::deflate: return full(inflate_block(stored, out, DeflateWrap::raw));
        case Method::zstd: return full(zstd_decompress(stored, out));
        case Method::huffman: return expand_huffman(stored, out);
        case Method::lzma: {
            RawLzma options;
            options.dictionary = std::max<u32>(options.dictionary, static_cast<u32>(out.size()));
            return full(raw_lzma_decompress(stored, out, options));
        }
        case Method::flac: {
            // The first byte tells the order of the bytes: "L" or "B".
            if (stored.empty() || (stored[0] != 'L' && stored[0] != 'B')) {
                return damaged("a FLAC hunk without a byte order");
            }
            const auto used = expand_flac(stored.subspan(1), stored[0] == 'B', out);
            return used.ok() ? Result<void>() : Result<void>(used.error());
        }
        case Method::none: break;
    }
    return fail(ErrorCode::unsupported, "The CHD file uses a codec that DeckCast does not know");
}

/// The facts of a CHD file that its map and its data need.
struct Header {
    std::array<Codec, 4> codecs{};  ///< The codecs. No codec in the first place: the file is not compressed.
    u64 bytes{0};                   ///< The bytes of the image.
    u64 map_at{0};                  ///< The place of the map.
    u64 metadata_at{0};             ///< The place of the first metadata entry, or 0.
    u32 hunk_bytes{0};              ///< The bytes of a hunk.
    u32 unit_bytes{0};              ///< The bytes of a sector or a frame.

    /// Gives the number of hunks.
    [[nodiscard]] u64 hunks() const noexcept { return (bytes + hunk_bytes - 1) / hunk_bytes; }
};

/// Reads the header.
Result<Header> read_header(RandomFile& file) {
    std::array<u8, kHeaderBytes> h{};
    if (file.size() < h.size()) {
        return damaged("no complete header");
    }
    if (auto r = file.read(0, h); !r.ok()) {
        return r.error();
    }
    if (std::memcmp(h.data(), kMagic.data(), kMagic.size()) != 0) {
        return damaged("no signature");
    }
    if (const u32 version = be32(&h[12]); version != 5) {
        return fail(ErrorCode::unsupported,
                    "The CHD file has version " + std::to_string(version) + ". Convert it with \"chdman copy\"");
    }
    if (std::any_of(h.begin() + 104, h.begin() + 124, [](u8 b) { return b != 0; })) {
        return fail(ErrorCode::unsupported, "The CHD file needs the data of its parent file");
    }
    Header out;
    for (usize i = 0; i < out.codecs.size(); ++i) {
        const u32 name = be32(&h[16 + i * 4]);
        const auto* known =
            std::find_if(kCodecs.begin(), kCodecs.end(), [name](const Codec& c) { return c.name == name; });
        out.codecs[i] = known != kCodecs.end() ? *known : Codec{name, Method::none, false};
    }
    out.bytes = be64(&h[32]);
    out.map_at = be64(&h[40]);
    out.metadata_at = be64(&h[48]);
    out.hunk_bytes = be32(&h[56]);
    out.unit_bytes = be32(&h[60]);
    if (out.hunk_bytes == 0 || out.hunk_bytes > kMaxHunk || out.unit_bytes == 0 ||
        out.hunk_bytes % out.unit_bytes != 0 || out.bytes > u64{1} << 50U) {
        return damaged("wrong sizes in its header");
    }
    if (out.codecs[0].name == tag("avhu")) {
        return fail(ErrorCode::unsupported, "The CHD file has the video of a LaserDisc");
    }
    return out;
}

/// Reads the map of a file without compression: the number of the hunk in the file, 4 bytes each.
Result<std::vector<Hunk>> read_plain_map(RandomFile& file, const Header& header) {
    const u64 count = header.hunks();
    if (header.map_at > file.size() || count > (file.size() - header.map_at) / 4) {
        return damaged("a map after its end");
    }
    std::vector<u8> raw(static_cast<usize>(count) * 4);
    if (auto r = file.read(header.map_at, raw); !r.ok()) {
        return r.error();
    }
    std::vector<Hunk> out(static_cast<usize>(count));
    for (usize i = 0; i < out.size(); ++i) {
        if (const u32 place = be32(&raw[i * 4]); place != 0) {
            out[i] = {u64{place} * header.hunk_bytes, header.hunk_bytes, 0, HunkKind::plain};
        }
    }
    return out;
}

/// The kinds of the compressed map: the first 7 are those of HunkKind. The others are short forms.
enum MapCode : u32 {
    kRunSmall = 7,     ///< The kind of the last hunk, 3 or more times.
    kRunLarge = 8,     ///< The kind of the last hunk, 19 or more times.
    kSelfSame = 9,     ///< The hunk of the last self hunk.
    kSelfNext = 10,    ///< The hunk after that of the last self hunk.
    kFirstParent = 11  ///< The first of the short forms of a parent hunk.
};

/// Reads the kinds of the hunks from the map: Huffman codes with runs.
Result<std::vector<u8>> read_map_kinds(MsbBitReader& in, u64 count) {
    const HuffmanDecoder tree = read_map_tree(in);
    std::vector<u8> out;
    u8 last = 0;
    while (out.size() < count) {
        const u32 code = tree.decode(in);
        u64 run = 1;
        if (code == kRunSmall) {
            run = u64{tree.decode(in)} + 3;
        } else if (code == kRunLarge) {
            const u32 high = tree.decode(in);
            run = u64{high} * 16 + tree.decode(in) + 19;
        } else {
            last = static_cast<u8>(code);
        }
        // Each code has at least one bit, so a damaged map cannot make a list that is much larger than the file.
        if (in.overrun()) {
            return damaged("a map that is too short");
        }
        out.insert(out.end(), static_cast<usize>(std::min<u64>(run, count - out.size())), last);
    }
    return out;
}

/// Reads the map of a compressed file: the kinds, then the sizes and the CRCs.
Result<std::vector<Hunk>> read_packed_map(RandomFile& file, const Header& header) {
    std::array<u8, 16> h{};
    if (header.map_at > file.size() || file.size() - header.map_at < h.size()) {
        return damaged("a map after its end");
    }
    if (auto r = file.read(header.map_at, h); !r.ok()) {
        return r.error();
    }
    const u32 bytes = be32(h.data());
    u64 offset = be64(&h[2]) & 0xFFFFFFFFFFFFU;
    const u32 length_bits = h[12];
    const u32 self_bits = h[13];
    if (bytes > file.size() - header.map_at - h.size() || length_bits > 32 || self_bits > 32 ||
        header.hunks() > ~u32{0}) {
        return damaged("a wrong map");
    }
    std::vector<u8> packed(bytes);
    if (auto r = file.read(header.map_at + h.size(), packed); !r.ok()) {
        return r.error();
    }
    MsbBitReader in(packed);
    const auto kinds = read_map_kinds(in, header.hunks());
    if (!kinds.ok()) {
        return kinds.error();
    }
    std::vector<Hunk> out(kinds.value().size());
    u64 last_self = 0;
    for (usize i = 0; i < out.size(); ++i) {
        Hunk& hunk = out[i];
        const u32 code = kinds.value()[i];
        if (code <= static_cast<u32>(HunkKind::plain)) {
            hunk.kind = static_cast<HunkKind>(code);
            hunk.stored = hunk.kind == HunkKind::plain ? header.hunk_bytes : in.bits(length_bits);
            hunk.crc = static_cast<u16>(in.bits(16));
            hunk.offset = offset;
            offset += hunk.stored;
        } else if (code == static_cast<u32>(HunkKind::self) || code == kSelfSame || code == kSelfNext) {
            last_self = code == static_cast<u32>(HunkKind::self) ? in.bits(self_bits) : last_self + (code - kSelfSame);
            hunk.kind = HunkKind::self;
            hunk.offset = last_self;
            if (last_self >= i) {
                return damaged("a hunk that refers to a later hunk");
            }
        } else {
            return fail(ErrorCode::unsupported, "The CHD file needs the data of its parent file");
        }
    }
    if (in.overrun()) {
        return damaged("a map that is too short");
    }
    return out;
}

/// The bytes of the image of a CHD file.
class ChdSource final : public PackedByteSource {
public:
    /// Reads from an open file with its header and its map.
    ChdSource(std::unique_ptr<RandomFile> file, const Header& header, std::vector<Hunk> map)
        : PackedByteSource(header.bytes, {PackedFormat::chd, header.bytes, header.hunk_bytes, {}}),
          file_(std::move(file)),
          header_(header),
          map_(std::move(map)) {}

    /// Gives the texts of the metadata entries with a tag, in order.
    [[nodiscard]] std::vector<std::string> metadata(u32 name) {
        constexpr int kMaxEntries = 1000;
        std::vector<std::string> out;
        u64 at = header_.metadata_at;
        for (int i = 0; i < kMaxEntries && at != 0; ++i) {
            std::array<u8, 16> h{};
            if (!file_->read(at, h).ok()) {
                break;
            }
            const usize bytes = be24(&h[5]);
            if (be32(h.data()) == name && bytes <= kMaxMetadata) {
                std::string text(bytes, '\0');
                if (!file_->read(at + h.size(), {reinterpret_cast<u8*>(text.data()), text.size()}).ok()) {
                    break;
                }
                out.push_back(text.substr(0, text.find('\0')));
            }
            at = be64(&h[8]);
        }
        return out;
    }

    /// Gives the bytes of a sector or a frame.
    [[nodiscard]] u32 unit_bytes() const noexcept { return header_.unit_bytes; }

protected:
    /// Copies from the hunks. The last hunk stays in memory.
    Result<void> read_at(u64 offset, std::span<u8> out) override {
        for (usize done = 0; done < out.size();) {
            const u64 at = offset + done;
            if (auto r = load(at / header_.hunk_bytes); !r.ok()) {
                return fail(r.error().code, r.error().message + " in " + name_of(file_->path()));
            }
            const auto skip = static_cast<usize>(at % header_.hunk_bytes);
            const usize n = std::min(out.size() - done, hunk_.size() - skip);
            std::memcpy(out.data() + done, hunk_.data() + skip, n);
            done += n;
        }
        return {};
    }

private:
    /// Expands a hunk to memory.
    Result<void> load(u64 number) {
        // A self hunk refers to an earlier hunk, so this ends.
        while (number < map_.size() && map_[static_cast<usize>(number)].kind == HunkKind::self) {
            number = map_[static_cast<usize>(number)].offset;
        }
        if (number == loaded_) {
            return {};
        }
        if (number >= map_.size()) {
            return damaged("a read after its last hunk");
        }
        loaded_ = kNone;
        const Hunk& hunk = map_[static_cast<usize>(number)];
        hunk_.assign(header_.hunk_bytes, 0);
        if (hunk.kind == HunkKind::zero) {
            loaded_ = number;
            return {};
        }
        if (hunk.stored > hunk_.size() || hunk.offset > file_->size() || hunk.stored > file_->size() - hunk.offset) {
            return damaged("a hunk outside the file");
        }
        const bool packed = hunk.kind != HunkKind::plain;
        stored_.resize(hunk.stored);
        if (auto r = file_->read(hunk.offset, packed ? std::span<u8>(stored_) : std::span<u8>(hunk_)); !r.ok()) {
            return r;
        }
        if (packed) {
            const Codec& codec = header_.codecs[static_cast<usize>(hunk.kind)];
            if (auto r = codec.cd ? expand_frames(codec.method) : expand(codec.method, stored_, hunk_); !r.ok()) {
                return r;
            }
        }
        const bool checked = header_.codecs[0].name != 0;
        if (checked && crc16_ccitt(hunk_, 0xFFFF) != hunk.crc) {
            return damaged("a damaged hunk");
        }
        loaded_ = number;
        return {};
    }

    /// Expands a hunk of CD frames: the sectors of all frames, then the sub-channel of all frames.
    Result<void> expand_frames(Method method) {
        const usize frames = hunk_.size() / kFrameBytes;
        if (frames == 0 || frames * kFrameBytes != hunk_.size()) {
            return damaged("CD hunks of a wrong size");
        }
        parts_.resize(hunk_.size());
        const auto sectors = std::span<u8>(parts_).first(frames * kRawSectorBytes);
        const auto subchannel = std::span<u8>(parts_).subspan(sectors.size());
        const std::span<const u8> stored(stored_);
        std::span<const u8> rest;
        // A bit for each frame whose sync and parity are not in the data, then the bytes of the sectors.
        std::span<const u8> no_parity;
        if (method == Method::flac) {
            const auto used = expand_flac(stored, true, sectors);
            if (!used.ok()) {
                return used.error();
            }
            rest = stored.subspan(std::min(used.value(), stored.size()));
        } else {
            const usize flags = (frames + 7) / 8;
            const usize length_bytes = hunk_.size() < 65536 ? 2 : 3;
            if (stored.size() < flags + length_bytes) {
                return damaged("a hunk that is too short");
            }
            no_parity = stored.first(flags);
            const usize length = length_bytes == 2 ? be16(&stored[flags]) : be24(&stored[flags]);
            const auto data = stored.subspan(flags + length_bytes);
            if (length > data.size()) {
                return damaged("a hunk that is too short");
            }
            if (auto r = expand(method, data.first(length), sectors); !r.ok()) {
                return r;
            }
            rest = data.subspan(length);
        }
        if (auto r = expand(method == Method::zstd ? Method::zstd : Method::deflate, rest, subchannel); !r.ok()) {
            return r;
        }
        for (usize f = 0; f < frames; ++f) {
            const auto frame = std::span<u8>(hunk_).subspan(f * kFrameBytes, kFrameBytes);
            std::memcpy(frame.data(), &sectors[f * kRawSectorBytes], kRawSectorBytes);
            std::memcpy(&frame[kRawSectorBytes], &subchannel[f * kSubchannelBytes], kSubchannelBytes);
            if (!no_parity.empty() && (no_parity[f / 8] >> (f % 8) & 1U) != 0) {
                std::copy(kSync.begin(), kSync.end(), frame.begin());
                put_cd_parity(std::span<u8, kRawSectorBytes>(frame.first(kRawSectorBytes)), frame[15] == 2);
            }
        }
        return {};
    }

    static constexpr u64 kNone = ~u64{0};
    std::unique_ptr<RandomFile> file_;
    Header header_;
    std::vector<Hunk> map_;
    std::vector<u8> hunk_;    ///< The bytes of hunk loaded_.
    std::vector<u8> stored_;  ///< The stored bytes of the hunk.
    std::vector<u8> parts_;   ///< The sectors and the sub-channel of a CD hunk.
    u64 loaded_{kNone};
};

/// Opens the source of each kind of CHD file.
Result<std::unique_ptr<ChdSource>> open_source(std::unique_ptr<RandomFile> file) {
    const auto header = read_header(*file);
    if (!header.ok()) {
        return header.error();
    }
    auto map = header.value().codecs[0].name == 0 ? read_plain_map(*file, header.value())
                                                  : read_packed_map(*file, header.value());
    if (!map.ok()) {
        return map.error();
    }
    return std::make_unique<ChdSource>(std::move(file), header.value(), std::move(map).value());
}

/// Gives the value of a field of the text of a track, for example "MODE1_RAW" for "TYPE".
std::string_view text_field(std::string_view text, std::string_view name) {
    for (usize at = 0; at < text.size();) {
        const usize end = std::min(text.find(' ', at), text.size());
        const auto word = text.substr(at, end - at);
        if (word.size() > name.size() && word.starts_with(name) && word[name.size()] == ':') {
            return word.substr(name.size() + 1);
        }
        at = end + 1;
    }
    return {};
}

/// Gives the number of a field of the text of a track, or 0. A number that no disc can have gives nothing.
std::optional<s32> number_field(std::string_view text, std::string_view name) {
    constexpr s32 kMaxFrames = 2000000;
    const auto value = text_field(text, name);
    s32 out = 0;
    std::from_chars(value.data(), value.data() + value.size(), out);
    return out >= 0 && out <= kMaxFrames ? std::optional(out) : std::nullopt;
}

/// The storage of a track type.
struct TrackType {
    std::string_view name;  ///< The name in the text of the track.
    TrackMode mode;         ///< The mode.
    u32 bytes;              ///< The stored bytes of a sector.
};

/// The track types. MODE2_FORM2 has no place for the sub-header, so the reader does not know its sectors.
constexpr std::array<TrackType, 7> kTrackTypes{{{"AUDIO", TrackMode::audio, kRawSectorBytes},
                                                {"MODE1", TrackMode::mode1, kUserSectorBytes},
                                                {"MODE1_RAW", TrackMode::mode1, kRawSectorBytes},
                                                {"MODE2", TrackMode::mode2, 2336},
                                                {"MODE2_FORM1", TrackMode::mode2, kUserSectorBytes},
                                                {"MODE2_FORM_MIX", TrackMode::mode2, 2336},
                                                {"MODE2_RAW", TrackMode::mode2, kRawSectorBytes}}};

/// The tracks of a CD and the places of their sectors in the CHD.
struct Tracks {
    DiscLayout layout;
    std::vector<ImageExtent> extents;
    s32 next{0};    ///< The first sector after the last track and its padding.
    u64 frames{0};  ///< The frames in the CHD, with the frames that fill a track to a multiple of 4.
};

/// Adds a track after the last one.
/// @param text The metadata text of the track.
/// @param gdrom The disc is a GD-ROM: the text can also have PAD, the frames at its end that fill the gap to the next
/// track.
/// @param out The tracks.
Result<void> add_track(std::string_view text, bool gdrom, Tracks& out) {
    const auto name = text_field(text, "TYPE");
    const auto* type =
        std::find_if(kTrackTypes.begin(), kTrackTypes.end(), [name](const TrackType& t) { return t.name == name; });
    if (type == kTrackTypes.end()) {
        return fail(ErrorCode::unsupported, "The CHD file has a track of type " + std::string(name.substr(0, 20)));
    }
    const auto frames = number_field(text, "FRAMES");
    const auto pregap = number_field(text, "PREGAP");
    const auto postgap = number_field(text, "POSTGAP");
    const auto pad = number_field(text, "PAD");
    if (!frames || !pregap || !postgap || !pad || *frames <= *pad) {
        return damaged("a wrong track");
    }
    // The type of a pregap that the file has starts with "V". Its frames are then the first frames of the track.
    const bool has_pregap = text_field(text, "PGTYPE").starts_with('V');
    auto& tracks = out.layout.tracks;
    ImageTrack t;
    t.number = static_cast<int>(tracks.size()) + 1;
    t.mode = type->mode;
    t.control = t.mode == TrackMode::audio ? 0 : kControlData;
    t.start = out.next + *pregap;
    const s32 first = has_pregap ? out.next : t.start;
    t.end = first + *frames - *pad + *postgap;
    out.next = t.end + *pad;
    if (t.end <= t.start) {
        return damaged("a wrong track");
    }
    ImageExtent e;
    e.first = first;
    e.count = static_cast<u32>(*frames - *pad);
    e.offset = out.frames * kFrameBytes;
    e.sector_bytes = type->bytes;
    e.stride = kFrameBytes;
    e.mode = t.mode;
    e.big_endian = t.mode == TrackMode::audio;
    out.extents.push_back(e);
    t.session = gdrom && t.start >= kHighDensityLba ? 2 : 1;
    // The padding belongs to the gap before the next track. The high density area starts without a gap.
    const bool first_of_session = tracks.empty() || tracks.back().session != t.session;
    t.pregap = first_of_session ? first : tracks.back().end;
    out.frames += (static_cast<u64>(*frames) + kTrackFrames - 1) / kTrackFrames * kTrackFrames;
    tracks.push_back(std::move(t));
    return {};
}

/// Reads the tracks from the metadata. A file without tracks gives an empty list.
Result<Tracks> read_tracks(ChdSource& source) {
    Tracks out;
    bool gdrom = false;
    // The newer texts also have the pregap.
    for (const std::string_view name : {"CHGD", "CHT2", "CHTR"}) {
        const auto texts = source.metadata(tag(name));
        gdrom = name == "CHGD";
        for (const auto& text : texts) {
            if (auto r = add_track(text, gdrom, out); !r.ok()) {
                return r.error();
            }
        }
        if (!texts.empty()) {
            break;
        }
    }
    for (const auto& t : out.layout.tracks) {
        auto& sessions = out.layout.sessions;
        if (sessions.empty() || sessions.back().number != t.session) {
            sessions.push_back({t.session, t.end, 0});
        }
        sessions.back().leadout = t.end;
        if (t.mode == TrackMode::mode2) {
            sessions.back().disc_type = 0x20;
        }
    }
    return out;
}

}  // namespace

/// The first 8 bytes.
bool is_chd(const std::filesystem::path& path) {
    auto file = RandomFile::open(path);
    std::array<u8, 8> magic{};
    return file.ok() && file.value()->size() >= kHeaderBytes && file.value()->read(0, magic).ok() &&
           std::memcmp(magic.data(), kMagic.data(), magic.size()) == 0;
}

/// The frames of a CD are not the bytes of a disc image, so a CD is not permitted here.
Result<std::unique_ptr<PackedByteSource>> open_chd(std::unique_ptr<RandomFile> file) {
    auto source = open_source(std::move(file));
    if (!source.ok()) {
        return source.error();
    }
    if (source.value()->unit_bytes() == kFrameBytes) {
        return fail(ErrorCode::unsupported, "The CHD file has the tracks of a CD, not the bytes of one volume");
    }
    return std::unique_ptr<PackedByteSource>(std::move(source).value());
}

/// The tracks of a CD read through one reader of the bytes of the CHD.
Result<std::unique_ptr<DiscImage>> open_chd_image(const std::filesystem::path& path) {
    auto file = RandomFile::open(path);
    if (!file.ok()) {
        return file.error();
    }
    auto opened = open_source(std::move(file).value());
    if (!opened.ok()) {
        return opened.error();
    }
    const std::shared_ptr<ChdSource> source(std::move(opened).value());
    if (source->unit_bytes() != kFrameBytes) {
        if (auto r = source->pick_block_size(); !r.ok()) {
            return r.error();
        }
        return disc_image_of_source(source, path);
    }
    auto tracks = read_tracks(*source);
    if (!tracks.ok()) {
        return tracks.error();
    }
    auto& t = tracks.value();
    if (!t.layout.valid()) {
        return fail(ErrorCode::parse, path_to_utf8(path) + " has a track layout that is not valid");
    }
    /// Reads bytes of the frames.
    ImageReader reader = [source](u64 offset, std::span<u8> out) { return source->read_image(offset, out); };
    return std::make_unique<DiscImage>(std::move(t.layout), std::vector{path}, std::vector{std::move(reader)},
                                       std::move(t.extents));
}

}  // namespace dc::fs::detail
