// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/formats/dsd.hpp>

#include <deckcast/base/text.hpp>

#include <algorithm>
#include <array>
#include <fstream>
#include <string_view>
#include <system_error>

#include "byte_io.hpp"

namespace dc::formats {

namespace {

using detail::is_fourcc;
using detail::read_be;
using detail::read_le;
using detail::write_be;
using detail::write_fourcc;
using detail::write_le;

/// The size of one DSF channel block.
constexpr u64 kDsfBlock = 4096;
/// The largest number of channels that the DSD functions accept.
constexpr usize kMaxChannels = 6;
/// The highest DSD rate that the functions accept: DSD1024 in the 48 kHz family.
constexpr u32 kMaxRate = 49'152'000;

/// Gives a parse error with a message.
Error parse_error(std::string message) {
    return Error{ErrorCode::parse, std::move(message)};
}

/// Tells if a rate is a DSD rate: a multiple of 64 × 44.1 kHz or of 64 × 48 kHz, up to DSD1024.
bool valid_rate(u64 rate) noexcept {
    return rate >= kDsd64Rate && rate <= kMaxRate && (rate % kDsd64Rate == 0 || rate % 3'072'000 == 0);
}

/// Gives the number of bytes of a channel for a number of samples.
u64 bytes_for(u64 samples) noexcept {
    return (samples + 7) / 8;
}

/// Checks the rate, the channels and the size of each channel of audio that a writer gets.
Result<void> check_audio(const DsdAudio& audio) {
    if (audio.channels.empty() || audio.channels.size() > kMaxChannels) {
        return Error{ErrorCode::invalid_argument, "DSD audio must have 1 to 6 channels."};
    }
    if (!valid_rate(audio.sample_rate)) {
        return Error{ErrorCode::invalid_argument, "The rate is not a DSD rate."};
    }
    for (const auto& c : audio.channels) {
        if (c.size() != bytes_for(audio.samples)) {
            return Error{ErrorCode::invalid_argument, "Each channel must have (samples + 7) / 8 bytes."};
        }
    }
    return {};
}

/// Gives the standard DSDIFF channel IDs for a channel count.
std::vector<std::string> standard_ids(usize channels) {
    switch (channels) {
        case 1: return {"C   "};
        case 2: return {"SLFT", "SRGT"};
        case 3: return {"MLFT", "MRGT", "C   "};
        case 4: return {"MLFT", "MRGT", "LS  ", "RS  "};
        case 5: return {"MLFT", "MRGT", "C   ", "LS  ", "RS  "};
        case 6: return {"MLFT", "MRGT", "C   ", "LFE ", "LS  ", "RS  "};
        default: return {};
    }
}

/// One chunk of a DSDIFF file: its ID, and the place and size of its data.
struct Chunk {
    std::string_view id;
    u64 offset{0};
    u64 size{0};
};

/// Reads the chunks between two offsets. Each chunk has a 4-byte ID, a big-endian 8-byte size and data that is
/// padded to an even size.
Result<std::vector<Chunk>> dsdiff_chunks(std::span<const std::byte> bytes, u64 begin, u64 end) {
    std::vector<Chunk> chunks;
    u64 at = begin;
    while (at + 12 <= end) {
        const std::byte* p = bytes.data() + at;
        const u64 size = read_be<8>(p + 4);
        if (size > end - at - 12) {
            // The bytes can be only the start of a file (a probe of the header). Then an audio chunk can go past
            // them: keep it, as the last chunk. Other chunks must be whole.
            const std::string_view id(reinterpret_cast<const char*>(p), 4);
            if (end == bytes.size() && (id == "DSD " || id == "DST " || id == "DSTF")) {
                chunks.push_back({id, at + 12, size});
                break;
            }
            return parse_error("A DSDIFF chunk is larger than its form.");
        }
        chunks.push_back({std::string_view(reinterpret_cast<const char*>(p), 4), at + 12, size});
        at += 12 + size + (size % 2);
    }
    return chunks;
}

/// Finds a chunk by its ID.
const Chunk* find_chunk(const std::vector<Chunk>& chunks, std::string_view id) {
    const auto it = std::find_if(chunks.begin(), chunks.end(), [&](const Chunk& c) { return c.id == id; });
    return it == chunks.end() ? nullptr : &*it;
}

/// Reads the DSF header: the "DSD ", "fmt " and "data" chunks.
Result<DsdInfo> probe_dsf(std::span<const std::byte> bytes) {
    if (bytes.size() < 92) {
        return parse_error("The DSF header is too short.");
    }
    const std::byte* p = bytes.data();
    const u64 dsd_size = read_le<8>(p + 4);
    if (dsd_size != 28 || !is_fourcc(p + 28, "fmt ")) {
        return parse_error("The DSF file has no fmt chunk after its DSD chunk.");
    }
    const u64 fmt_size = read_le<8>(p + 32);
    if (fmt_size < 52 || fmt_size > bytes.size() - 28 - 12) {
        return parse_error("The DSF fmt chunk has a bad size.");
    }
    const std::byte* f = p + 28;
    DsdInfo info;
    info.metadata_offset = read_le<8>(p + 20);
    if (read_le<4>(f + 16) != 0) {
        return Error{ErrorCode::unsupported, "The DSF file is not raw DSD."};
    }
    info.dsf_channel_type = static_cast<u32>(read_le<4>(f + 20));
    info.channels = static_cast<u32>(read_le<4>(f + 24));
    info.sample_rate = static_cast<u32>(read_le<4>(f + 28));
    const u64 bits = read_le<4>(f + 32);
    info.samples = read_le<8>(f + 36);
    const u64 block = read_le<4>(f + 44);
    if (info.channels == 0 || info.channels > kMaxChannels || !valid_rate(info.sample_rate) ||
        (bits != 1 && bits != 8) || block != kDsfBlock) {
        return Error{ErrorCode::unsupported, "The DSF format is not supported."};
    }
    const u64 data_at = 28 + fmt_size;
    if (data_at + 12 > bytes.size() || !is_fourcc(p + data_at, "data")) {
        return parse_error("The DSF file has no data chunk after its fmt chunk.");
    }
    const u64 data_size = read_le<8>(p + data_at + 4);
    if (data_size < 12) {
        return parse_error("The DSF data chunk has a bad size.");
    }
    info.data_offset = data_at + 12;
    info.data_bytes = data_size - 12;
    // Bits per sample 8 means that bit 7 is the first sample.
    info.dsf_msb_first = bits == 8;
    return info;
}

/// Reads the DSDIFF header: FRM8, PROP with FS, CHNL and CMPR, and the DSD or DST chunk.
Result<DsdInfo> probe_dsdiff(std::span<const std::byte> bytes) {
    if (bytes.size() < 16 || !is_fourcc(bytes.data() + 12, "DSD ")) {
        return parse_error("The file is not a DSDIFF DSD form.");
    }
    const u64 form_end = std::min<u64>(bytes.size(), 12 + read_be<8>(bytes.data() + 4));
    auto chunks = dsdiff_chunks(bytes, 16, form_end);
    if (!chunks.ok()) {
        return chunks.error();
    }
    const Chunk* prop = find_chunk(chunks.value(), "PROP");
    if (prop == nullptr || prop->size < 4 || !is_fourcc(bytes.data() + prop->offset, "SND ")) {
        return parse_error("The DSDIFF file has no sound property chunk.");
    }
    auto props = dsdiff_chunks(bytes, prop->offset + 4, prop->offset + prop->size);
    if (!props.ok()) {
        return props.error();
    }
    DsdInfo info;
    info.dsdiff = true;
    const Chunk* fs = find_chunk(props.value(), "FS  ");
    const Chunk* chnl = find_chunk(props.value(), "CHNL");
    const Chunk* cmpr = find_chunk(props.value(), "CMPR");
    if (fs == nullptr || fs->size < 4 || chnl == nullptr || chnl->size < 2 || cmpr == nullptr || cmpr->size < 4) {
        return parse_error("The DSDIFF file has no FS, CHNL or CMPR chunk.");
    }
    info.sample_rate = static_cast<u32>(read_be<4>(bytes.data() + fs->offset));
    info.channels = static_cast<u32>(read_be<2>(bytes.data() + chnl->offset));
    if (info.channels == 0 || info.channels > kMaxChannels || chnl->size < 2 + 4ULL * info.channels ||
        !valid_rate(info.sample_rate)) {
        return Error{ErrorCode::unsupported, "The DSDIFF format is not supported."};
    }
    for (u32 c = 0; c < info.channels; ++c) {
        info.channel_ids.emplace_back(reinterpret_cast<const char*>(bytes.data() + chnl->offset + 2 + 4 * c), 4);
    }
    const std::byte* type = bytes.data() + cmpr->offset;
    if (is_fourcc(type, "DSD ")) {
        const Chunk* data = find_chunk(chunks.value(), "DSD ");
        if (data == nullptr) {
            return parse_error("The DSDIFF file has no DSD chunk.");
        }
        info.data_offset = data->offset;
        info.data_bytes = data->size;
        info.samples = data->size / info.channels * 8;
    } else if (is_fourcc(type, "DST ")) {
        info.compression = DsdCompression::dst;
        const Chunk* data = find_chunk(chunks.value(), "DST ");
        if (data == nullptr) {
            return parse_error("The DSDIFF file has no DST chunk.");
        }
        info.data_offset = data->offset;
        info.data_bytes = data->size;
        auto inner = dsdiff_chunks(bytes, data->offset, std::min<u64>(data->offset + data->size, bytes.size()));
        if (!inner.ok()) {
            return inner.error();
        }
        if (const Chunk* frte = find_chunk(inner.value(), "FRTE"); frte != nullptr && frte->size >= 6) {
            info.dst_frames = static_cast<u32>(read_be<4>(bytes.data() + frte->offset));
            const u64 rate = read_be<2>(bytes.data() + frte->offset + 4);
            if (rate != 0) {
                info.samples = static_cast<u64>(info.dst_frames) * info.sample_rate / rate;
            }
        }
    } else {
        return Error{ErrorCode::unsupported, "The DSDIFF compression is not DSD or DST."};
    }
    return info;
}

/// Checks that the data of a probe is in the bytes.
Result<void> check_data(const DsdInfo& info, std::span<const std::byte> bytes) {
    if (info.data_offset > bytes.size() || info.data_bytes > bytes.size() - info.data_offset) {
        return parse_error("The DSD audio data is past the end of the file.");
    }
    return {};
}

}  // namespace

/// Gives the DSF channel type of the counts that DSF names.
u32 dsf_channel_type(usize channels) noexcept {
    switch (channels) {
        case 1:
        case 2:
        case 3:
        case 4: return static_cast<u32>(channels);
        case 5: return 6;
        case 6: return 7;
        default: return 0;
    }
}

namespace {

/// Adds a code unit of UTF-16 in little-endian order.
void put_utf16le(std::vector<std::byte>& out, u32 unit) {
    out.push_back(static_cast<std::byte>(unit & 0xFFU));
    out.push_back(static_cast<std::byte>((unit >> 8) & 0xFFU));
}

/// Adds one ID3v2.3 text frame: the ID, the size (not sync-safe in version 2.3), no flags, the encoding byte and
/// the text, with no terminator.
void put_text_frame(std::vector<std::byte>& out, const char* id, std::string_view utf8) {
    if (utf8.empty()) {
        return;
    }
    std::vector<u32> cps;
    for (usize i = 0; i < utf8.size();) {
        cps.push_back(text::next_code_point(utf8, i));
    }
    const bool latin1 = std::all_of(cps.begin(), cps.end(), [](u32 cp) { return cp < 0x100U; });
    std::vector<std::byte> body;
    if (latin1) {
        body.push_back(std::byte{0});
        for (const u32 cp : cps) {
            body.push_back(static_cast<std::byte>(cp));
        }
    } else {
        body.push_back(std::byte{1});
        put_utf16le(body, 0xFEFFU);
        for (const u32 cp : cps) {
            if (cp >= 0x10000U) {
                put_utf16le(body, 0xD800U + ((cp - 0x10000U) >> 10));
                put_utf16le(body, 0xDC00U + ((cp - 0x10000U) & 0x3FFU));
            } else {
                put_utf16le(body, cp);
            }
        }
    }
    write_fourcc(out, id);
    write_be<4>(out, body.size());
    write_be<2>(out, 0);
    out.insert(out.end(), body.begin(), body.end());
}

/// Gives "n" or "n/total" for TRCK and TPOS, or empty text when n is 0.
std::string number_text(u32 n, u32 total) {
    if (n == 0) {
        return {};
    }
    return total == 0 ? std::to_string(n) : std::to_string(n) + "/" + std::to_string(total);
}

}  // namespace

/// Adds the text frames of the fields that are set, then puts the header with the sync-safe size before them.
std::vector<std::byte> encode_id3v23(const DsfTag& tag) {
    if (tag.empty()) {
        return {};
    }
    std::vector<std::byte> frames;
    put_text_frame(frames, "TIT2", tag.title);
    put_text_frame(frames, "TPE1", tag.artist);
    put_text_frame(frames, "TALB", tag.album);
    put_text_frame(frames, "TPE2", tag.album_artist);
    put_text_frame(frames, "TCOM", tag.composer);
    put_text_frame(frames, "TSRC", tag.isrc);
    put_text_frame(frames, "TYER", tag.year);
    put_text_frame(frames, "TRCK", number_text(tag.track, tag.track_total));
    put_text_frame(frames, "TPOS", number_text(tag.disc, tag.disc_total));
    std::vector<std::byte> out{std::byte{'I'}, std::byte{'D'}, std::byte{'3'},
                               std::byte{3},   std::byte{0},   std::byte{0}};
    const usize n = frames.size();
    for (int shift = 21; shift >= 0; shift -= 7) {
        out.push_back(static_cast<std::byte>((n >> shift) & 0x7FU));
    }
    out.insert(out.end(), frames.begin(), frames.end());
    return out;
}

/// Tells the format from the first four bytes, then reads its header.
Result<DsdInfo> probe_dsd(std::span<const std::byte> bytes) {
    if (bytes.size() >= 4 && is_fourcc(bytes.data(), "DSD ")) {
        return probe_dsf(bytes);
    }
    if (bytes.size() >= 4 && is_fourcc(bytes.data(), "FRM8")) {
        return probe_dsdiff(bytes);
    }
    return parse_error("The file is not a DSF or a DSDIFF file.");
}

/// Copies each channel from the 4096-byte blocks, and puts the first sample in bit 7.
Result<DsdAudio> decode_dsf(std::span<const std::byte> bytes) {
    if (bytes.size() < 4 || !is_fourcc(bytes.data(), "DSD ")) {
        return parse_error("The file is not a DSF file.");
    }
    auto probed = probe_dsf(bytes);
    if (!probed.ok()) {
        return probed.error();
    }
    const DsdInfo& info = probed.value();
    if (auto ok = check_data(info, bytes); !ok.ok()) {
        return ok.error();
    }
    const u64 per_channel = bytes_for(info.samples);
    const u64 groups = (per_channel + kDsfBlock - 1) / kDsfBlock;
    if (groups * kDsfBlock * info.channels > info.data_bytes) {
        return parse_error("The DSF data chunk is shorter than its sample count.");
    }
    const bool lsb_first = !info.dsf_msb_first;
    DsdAudio audio;
    audio.sample_rate = info.sample_rate;
    audio.samples = info.samples;
    audio.channels.assign(info.channels, std::vector<u8>(static_cast<usize>(per_channel)));
    const auto* data = reinterpret_cast<const u8*>(bytes.data() + info.data_offset);
    for (u64 g = 0; g < groups; ++g) {
        for (u32 c = 0; c < info.channels; ++c) {
            const u8* block = data + (g * info.channels + c) * kDsfBlock;
            const u64 start = g * kDsfBlock;
            const u64 n = std::min(kDsfBlock, per_channel - start);
            u8* out = audio.channels[c].data() + start;
            if (lsb_first) {
                std::transform(block, block + n, out, reverse_bits);
            } else {
                std::copy(block, block + n, out);
            }
        }
    }
    return audio;
}

/// Writes the DSD, fmt and data chunks. Each channel goes in 4096-byte blocks with the first sample in bit 0; the
/// last block is padded with zeros, as the format asks.
Result<std::vector<std::byte>> encode_dsf(const DsdAudio& audio) {
    if (auto ok = check_audio(audio); !ok.ok()) {
        return ok.error();
    }
    const u64 per_channel = bytes_for(audio.samples);
    const u64 groups = (per_channel + kDsfBlock - 1) / kDsfBlock;
    const u64 data_bytes = groups * kDsfBlock * audio.channels.size();
    const u64 total = 92 + data_bytes;
    std::vector<std::byte> out;
    out.reserve(static_cast<usize>(total));
    write_fourcc(out, "DSD ");
    write_le<8>(out, 28);
    write_le<8>(out, total);
    write_le<8>(out, 0);
    write_fourcc(out, "fmt ");
    write_le<8>(out, 52);
    write_le<4>(out, 1);
    write_le<4>(out, 0);
    write_le<4>(out, dsf_channel_type(audio.channels.size()));
    write_le<4>(out, audio.channels.size());
    write_le<4>(out, audio.sample_rate);
    write_le<4>(out, 1);
    write_le<8>(out, audio.samples);
    write_le<4>(out, kDsfBlock);
    write_le<4>(out, 0);
    write_fourcc(out, "data");
    write_le<8>(out, 12 + data_bytes);
    out.resize(static_cast<usize>(total), std::byte{0});
    auto* data = reinterpret_cast<u8*>(out.data() + 92);
    for (u64 g = 0; g < groups; ++g) {
        for (usize c = 0; c < audio.channels.size(); ++c) {
            u8* block = data + (g * audio.channels.size() + c) * kDsfBlock;
            const u64 start = g * kDsfBlock;
            const u64 n = std::min(kDsfBlock, per_channel - start);
            const u8* in = audio.channels[c].data() + start;
            std::transform(in, in + n, block, reverse_bits);
        }
    }
    return out;
}

/// Splits the bytes of the DSD chunk, which are interleaved one byte for each channel.
Result<DsdAudio> decode_dsdiff(std::span<const std::byte> bytes) {
    if (bytes.size() < 4 || !is_fourcc(bytes.data(), "FRM8")) {
        return parse_error("The file is not a DSDIFF file.");
    }
    auto probed = probe_dsdiff(bytes);
    if (!probed.ok()) {
        return probed.error();
    }
    const DsdInfo& info = probed.value();
    if (info.compression == DsdCompression::dst) {
        return Error{ErrorCode::unsupported, "The DSDIFF file has DST compression. Use read_dst_frames."};
    }
    if (auto ok = check_data(info, bytes); !ok.ok()) {
        return ok.error();
    }
    const u64 per_channel = info.data_bytes / info.channels;
    DsdAudio audio;
    audio.sample_rate = info.sample_rate;
    audio.samples = per_channel * 8;
    audio.channel_ids = info.channel_ids;
    audio.channels.assign(info.channels, std::vector<u8>(static_cast<usize>(per_channel)));
    const auto* data = reinterpret_cast<const u8*>(bytes.data() + info.data_offset);
    for (u64 i = 0; i < per_channel; ++i) {
        for (u32 c = 0; c < info.channels; ++c) {
            audio.channels[c][static_cast<usize>(i)] = data[i * info.channels + c];
        }
    }
    return audio;
}

namespace {

/// Appends a DSDIFF chunk: the ID, the big-endian size, the body and a pad byte when the size is odd.
void put_chunk(std::vector<std::byte>& out, std::string_view id, std::span<const std::byte> body) {
    write_fourcc(out, id);
    write_be<8>(out, body.size());
    out.insert(out.end(), body.begin(), body.end());
    if (body.size() % 2 != 0) {
        out.push_back(std::byte{0});
    }
}

/// Appends the bytes of a text.
void put_text(std::vector<std::byte>& out, std::string_view text) {
    for (const char c : text) {
        out.push_back(static_cast<std::byte>(c));
    }
}

/// Appends a time as DSDIFF writes it: hours (2 bytes), minutes, seconds, and the samples in the second (4 bytes).
void put_time(std::vector<std::byte>& out, u64 position, u32 rate) {
    const u64 seconds = position / rate;
    write_be<2>(out, seconds / 3600);
    out.push_back(static_cast<std::byte>(seconds / 60 % 60));
    out.push_back(static_cast<std::byte>(seconds % 60));
    write_be<4>(out, position % rate);
}

/// Reads a time that put_time() writes. Gives the position in samples.
u64 get_time(const std::byte* p, u32 rate) noexcept {
    const u64 seconds = read_be<2>(p) * 3600 + std::to_integer<u64>(p[2]) * 60 + std::to_integer<u64>(p[3]);
    return seconds * rate + read_be<4>(p + 4);
}

/// Makes the body of a DIIN chunk: EMID, the markers, DIAR and DITI.
std::vector<std::byte> diin_body(const DsdiffMetadata& meta, u32 rate) {
    std::vector<std::byte> body;
    std::vector<std::byte> part;
    if (!meta.master_id.empty()) {
        part.clear();
        put_text(part, meta.master_id);
        put_chunk(body, "EMID", part);
    }
    for (const DsdMarker& m : meta.markers) {
        part.clear();
        put_time(part, m.position, rate);
        write_be<4>(part, 0);  // The offset. The position is exact, so it is 0.
        write_be<2>(part, static_cast<u16>(m.type));
        write_be<2>(part, m.channel);
        write_be<2>(part, m.flags);
        write_be<4>(part, m.text.size());
        put_text(part, m.text);
        put_chunk(body, "MARK", part);
    }
    if (!meta.artist.empty()) {
        part.clear();
        write_be<4>(part, meta.artist.size());
        put_text(part, meta.artist);
        put_chunk(body, "DIAR", part);
    }
    if (!meta.title.empty()) {
        part.clear();
        write_be<4>(part, meta.title.size());
        put_text(part, meta.title);
        put_chunk(body, "DITI", part);
    }
    return body;
}

/// Checks the markers against audio of a length, a channel count and a rate.
Result<void> check_metadata(const DsdiffMetadata& meta, u64 samples, usize channels, u32 rate) {
    for (const DsdMarker& m : meta.markers) {
        if (m.position > samples) {
            return Error{ErrorCode::invalid_argument, "A marker is after the end of the audio."};
        }
        if (m.channel > channels) {
            return Error{ErrorCode::invalid_argument, "A marker names a channel that the audio does not have."};
        }
        if (m.position / rate / 3600 > 0xFFFF) {
            return Error{ErrorCode::invalid_argument, "A marker is too late for a DSDIFF time."};
        }
    }
    return {};
}

/// Makes the start of a DSDIFF file: FRM8 with a size of 0, the form type, FVER and PROP (FS, CHNL, CMPR and ABSS
/// when there is a start time). CMPR is "DSD " or "DST ".
std::vector<std::byte> dsdiff_head(u32 rate, std::vector<std::string> ids, usize channels, bool dst,
                                   std::optional<u64> start_time) {
    if (ids.size() != channels) {
        ids = standard_ids(channels);
    }
    for (auto& id : ids) {
        id.resize(4, ' ');
    }
    std::vector<std::byte> prop;
    std::vector<std::byte> part;
    put_text(prop, "SND ");
    write_be<4>(part, rate);
    put_chunk(prop, "FS  ", part);
    part.clear();
    write_be<2>(part, channels);
    for (const auto& id : ids) {
        put_text(part, id);
    }
    put_chunk(prop, "CHNL", part);
    part.clear();
    const std::string_view name = dst ? "DST Encoded" : "not compressed";
    put_text(part, dst ? "DST " : "DSD ");
    part.push_back(static_cast<std::byte>(name.size()));
    put_text(part, name);
    put_chunk(prop, "CMPR", part);
    if (start_time) {
        part.clear();
        put_time(part, *start_time, rate);
        put_chunk(prop, "ABSS", part);
    }
    std::vector<std::byte> head;
    write_fourcc(head, "FRM8");
    write_be<8>(head, 0);
    put_text(head, "DSD ");
    part.clear();
    write_be<4>(part, 0x01050000);
    put_chunk(head, "FVER", part);
    put_chunk(head, "PROP", prop);
    return head;
}

}  // namespace

/// Writes FRM8 with FVER, PROP (FS, CHNL, CMPR and ABSS), the DSD chunk with the channels interleaved byte by byte,
/// and DIIN when there is metadata.
Result<std::vector<std::byte>> encode_dsdiff(const DsdAudio& audio, const DsdiffMetadata& metadata) {
    if (auto ok = check_audio(audio); !ok.ok()) {
        return ok.error();
    }
    if (auto ok = check_metadata(metadata, audio.samples, audio.channels.size(), audio.sample_rate); !ok.ok()) {
        return ok.error();
    }
    const usize n = audio.channels.size();
    const u64 per_channel = bytes_for(audio.samples);

    // The form header goes first, and its size is set at the end, so that the audio is copied only once.
    std::vector<std::byte> body = dsdiff_head(audio.sample_rate, audio.channel_ids, n, false, metadata.start_time);
    body.reserve(static_cast<usize>(per_channel * n + body.size() + 256));
    const u64 data_bytes = per_channel * n;
    write_fourcc(body, "DSD ");
    write_be<8>(body, data_bytes);
    const usize at = body.size();
    body.resize(at + static_cast<usize>(data_bytes + data_bytes % 2), std::byte{0});
    auto* data = reinterpret_cast<u8*>(body.data() + at);
    for (u64 i = 0; i < per_channel; ++i) {
        for (usize c = 0; c < n; ++c) {
            data[i * n + c] = audio.channels[c][static_cast<usize>(i)];
        }
    }
    if (!metadata.markers.empty() || !metadata.title.empty() || !metadata.artist.empty() ||
        !metadata.master_id.empty()) {
        put_chunk(body, "DIIN", diin_body(metadata, audio.sample_rate));
    }

    std::vector<std::byte> size;
    write_be<8>(size, body.size() - 12);
    std::copy(size.begin(), size.end(), body.begin() + 4);
    return body;
}

/// Reads ABSS from PROP and EMID, MARK, DIAR and DITI from DIIN.
Result<DsdiffMetadata> read_dsdiff_metadata(std::span<const std::byte> bytes) {
    auto probed = probe_dsd(bytes);
    if (!probed.ok()) {
        return probed.error();
    }
    if (!probed.value().dsdiff) {
        return Error{ErrorCode::invalid_argument, "The file is not a DSDIFF file."};
    }
    const u32 rate = probed.value().sample_rate;
    const u64 form_end = std::min<u64>(bytes.size(), 12 + read_be<8>(bytes.data() + 4));
    auto chunks = dsdiff_chunks(bytes, 16, form_end);
    if (!chunks.ok()) {
        return chunks.error();
    }
    DsdiffMetadata meta;
    const auto text_at = [&](u64 offset, u64 size) {
        return std::string(reinterpret_cast<const char*>(bytes.data() + offset), static_cast<usize>(size));
    };
    if (const Chunk* prop = find_chunk(chunks.value(), "PROP"); prop != nullptr) {
        auto props = dsdiff_chunks(bytes, prop->offset + 4, prop->offset + prop->size);
        if (!props.ok()) {
            return props.error();
        }
        if (const Chunk* abss = find_chunk(props.value(), "ABSS"); abss != nullptr && abss->size >= 8) {
            meta.start_time = get_time(bytes.data() + abss->offset, rate);
        }
    }
    const Chunk* diin = find_chunk(chunks.value(), "DIIN");
    if (diin == nullptr) {
        return meta;
    }
    auto items = dsdiff_chunks(bytes, diin->offset, diin->offset + diin->size);
    if (!items.ok()) {
        return items.error();
    }
    for (const Chunk& c : items.value()) {
        const std::byte* p = bytes.data() + c.offset;
        if (c.id == "EMID") {
            meta.master_id = text_at(c.offset, c.size);
        } else if (c.id == "MARK" && c.size >= 22) {
            DsdMarker m;
            const s64 offset = static_cast<s32>(static_cast<u32>(read_be<4>(p + 8)));
            const s64 position = static_cast<s64>(get_time(p, rate)) + offset;
            m.position = position < 0 ? 0 : static_cast<u64>(position);
            m.type = static_cast<DsdMarkType>(read_be<2>(p + 12));
            m.channel = static_cast<u16>(read_be<2>(p + 14));
            m.flags = static_cast<u16>(read_be<2>(p + 16));
            const u64 count = std::min<u64>(read_be<4>(p + 18), c.size - 22);
            m.text = text_at(c.offset + 22, count);
            meta.markers.push_back(std::move(m));
        } else if ((c.id == "DIAR" || c.id == "DITI") && c.size >= 4) {
            const u64 count = std::min<u64>(read_be<4>(p), c.size - 4);
            (c.id == "DIAR" ? meta.artist : meta.title) = text_at(c.offset + 4, count);
        }
    }
    std::stable_sort(meta.markers.begin(), meta.markers.end(),
                     [](const DsdMarker& a, const DsdMarker& b) { return a.position < b.position; });
    return meta;
}

/// Gives the data of each DSTF chunk in the DST chunk.
Result<std::vector<std::vector<std::byte>>> read_dst_frames(std::span<const std::byte> bytes) {
    auto probed = probe_dsd(bytes);
    if (!probed.ok()) {
        return probed.error();
    }
    const DsdInfo& info = probed.value();
    if (!info.dsdiff || info.compression != DsdCompression::dst) {
        return Error{ErrorCode::invalid_argument, "The file has no DST frames."};
    }
    if (auto ok = check_data(info, bytes); !ok.ok()) {
        return ok.error();
    }
    auto inner = dsdiff_chunks(bytes, info.data_offset, info.data_offset + info.data_bytes);
    if (!inner.ok()) {
        return inner.error();
    }
    std::vector<std::vector<std::byte>> frames;
    for (const Chunk& c : inner.value()) {
        if (c.id == "DSTF") {
            const auto* p = bytes.data() + c.offset;
            frames.emplace_back(p, p + c.size);
        }
    }
    return frames;
}

/// Reads the file and decodes it by its first four bytes.
Result<DsdAudio> read_dsd(const std::filesystem::path& file) {
    auto bytes = detail::read_file(file);
    if (!bytes.ok()) {
        return bytes.error();
    }
    const auto& b = bytes.value();
    if (b.size() >= 4 && is_fourcc(b.data(), "FRM8")) {
        return decode_dsdiff(b);
    }
    return decode_dsf(b);
}

/// Encodes the audio and writes it through a temporary file.
Result<void> write_dsf(const std::filesystem::path& file, const DsdAudio& audio) {
    auto bytes = encode_dsf(audio);
    if (!bytes.ok()) {
        return bytes.error();
    }
    return detail::write_file(file, bytes.value());
}

/// Encodes the audio and writes it through a temporary file.
Result<void> write_dsdiff(const std::filesystem::path& file, const DsdAudio& audio, const DsdiffMetadata& metadata) {
    auto bytes = encode_dsdiff(audio, metadata);
    if (!bytes.ok()) {
        return bytes.error();
    }
    return detail::write_file(file, bytes.value());
}

/// The open file of a DsdFileWriter and what the end of the file needs.
struct DsdFileWriter::State {
    std::filesystem::path file;            ///< The final name.
    std::filesystem::path part;            ///< The name while the file is written.
    std::ofstream out;                     ///< The part file.
    DsdFileFormat format;                  ///< The format.
    u64 bytes_per_channel{0};              ///< The DSD bytes of each channel so far.
    u32 dst_frames{0};                     ///< The DST frames so far.
    u64 data_at{0};                        ///< DSF: the start of the data. DSDIFF: the start of the DSD or DST chunk.
    std::vector<std::vector<u8>> pending;  ///< DSF: the bytes of each channel that do not fill a block yet.
    std::vector<u8> scratch;               ///< The bytes of one write.
    bool finished{false};                  ///< True after a good finish().

    /// Writes bytes at the end of the file.
    void put(std::span<const std::byte> bytes) {
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }

    /// Writes bytes at the end of the file.
    void put(std::span<const u8> bytes) {
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }

    /// Writes bytes at a position, then goes back to the end.
    void patch(u64 at, std::span<const std::byte> bytes) {
        const auto end = out.tellp();
        out.seekp(static_cast<std::streamoff>(at));
        put(bytes);
        out.seekp(end);
    }

    /// Writes one DSF block group: a block of 4096 bytes of each channel, in bit order of DSF. Short channels are
    /// padded with zeros.
    void put_dsf_group() {
        constexpr auto block = static_cast<usize>(kDsfBlock);
        scratch.assign(block * pending.size(), 0);
        for (usize c = 0; c < pending.size(); ++c) {
            const usize n = std::min(block, pending[c].size());
            std::transform(pending[c].begin(), pending[c].begin() + static_cast<std::ptrdiff_t>(n),
                           scratch.begin() + static_cast<std::ptrdiff_t>(c * block), reverse_bits);
            pending[c].erase(pending[c].begin(), pending[c].begin() + static_cast<std::ptrdiff_t>(n));
        }
        put(scratch);
    }

    /// Closes the part file and removes it.
    void abandon() noexcept {
        out.close();
        std::error_code ec;
        std::filesystem::remove(part, ec);
    }

    /// Gives the samples of each channel so far.
    [[nodiscard]] u64 samples() const noexcept {
        if (format.kind == DsdFileKind::dsdiff_dst) {
            return u64{dst_frames} * sacd_frame_samples(format.sample_rate);
        }
        return bytes_per_channel * 8;
    }
};

/// Checks the format, then writes the header with sizes of 0, which finish() sets.
Result<DsdFileWriter> DsdFileWriter::create(const std::filesystem::path& file, DsdFileFormat format) {
    if (format.channels == 0 || format.channels > kMaxChannels) {
        return Error{ErrorCode::invalid_argument, "DSD audio must have 1 to 6 channels."};
    }
    if (!valid_rate(format.sample_rate)) {
        return Error{ErrorCode::invalid_argument, "The rate is not a DSD rate."};
    }
    if (format.kind == DsdFileKind::dsdiff_dst && format.sample_rate % 75 != 0) {
        return Error{ErrorCode::invalid_argument, "A DST file needs a rate that is a multiple of 75."};
    }
    auto state = std::make_unique<State>();
    state->file = file;
    state->part = file;
    state->part += ".part";
    state->format = std::move(format);
    std::error_code ec;
    if (file.has_parent_path()) {
        std::filesystem::create_directories(file.parent_path(), ec);
    }
    state->out.open(state->part, std::ios::binary | std::ios::trunc);
    if (!state->out) {
        return Error{ErrorCode::io, "Cannot write the file " + file.string()};
    }
    const auto& f = state->format;
    std::vector<std::byte> head;
    if (f.kind == DsdFileKind::dsf) {
        write_fourcc(head, "DSD ");
        write_le<8>(head, 28);
        write_le<8>(head, 0);  // The file size, set in finish().
        write_le<8>(head, 0);
        write_fourcc(head, "fmt ");
        write_le<8>(head, 52);
        write_le<4>(head, 1);
        write_le<4>(head, 0);
        write_le<4>(head, dsf_channel_type(f.channels));
        write_le<4>(head, f.channels);
        write_le<4>(head, f.sample_rate);
        write_le<4>(head, 1);
        write_le<8>(head, 0);  // The samples, set in finish().
        write_le<4>(head, kDsfBlock);
        write_le<4>(head, 0);
        write_fourcc(head, "data");
        write_le<8>(head, 12);  // The data size, set in finish().
        state->data_at = head.size();
        state->pending.resize(f.channels);
    } else {
        const bool dst = f.kind == DsdFileKind::dsdiff_dst;
        head = dsdiff_head(f.sample_rate, f.channel_ids, f.channels, dst, f.start_time);
        state->data_at = head.size();
        write_fourcc(head, dst ? "DST " : "DSD ");
        write_be<8>(head, 0);  // The chunk size, set in finish().
        if (dst) {
            std::vector<std::byte> frte;
            write_be<4>(frte, 0);  // The frame count, set in finish().
            write_be<2>(frte, 75);
            put_chunk(head, "FRTE", frte);
        }
    }
    state->put(head);
    if (!state->out) {
        return Error{ErrorCode::io, "Cannot write the file " + file.string()};
    }
    return DsdFileWriter(std::move(state));
}

/// Takes the state.
DsdFileWriter::DsdFileWriter(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {}

/// Closes and removes the part file of a writer that did not finish.
DsdFileWriter::~DsdFileWriter() {
    if (state_ && !state_->finished) {
        state_->abandon();
    }
}

/// Moves the state.
DsdFileWriter::DsdFileWriter(DsdFileWriter&& other) noexcept = default;

/// Removes the part file of this writer, then moves the state.
DsdFileWriter& DsdFileWriter::operator=(DsdFileWriter&& other) noexcept {
    if (this != &other) {
        if (state_ && !state_->finished) {
            state_->abandon();
        }
        state_ = std::move(other.state_);
    }
    return *this;
}

/// DSF: collects the bytes of each channel and writes each full block group. DSDIFF: interleaves the channels
/// byte by byte.
Result<void> DsdFileWriter::write(std::span<const std::span<const u8>> channels) {
    auto& st = *state_;
    if (st.finished || st.format.kind == DsdFileKind::dsdiff_dst) {
        return Error{ErrorCode::invalid_argument, "The writer does not take plain DSD."};
    }
    if (channels.size() != st.format.channels) {
        return Error{ErrorCode::invalid_argument, "The channel count is not the channel count of the file."};
    }
    const usize n = channels.front().size();
    for (const auto& c : channels) {
        if (c.size() != n) {
            return Error{ErrorCode::invalid_argument, "Each channel must have the same number of bytes."};
        }
    }
    if (st.format.kind == DsdFileKind::dsf) {
        for (usize c = 0; c < channels.size(); ++c) {
            st.pending[c].insert(st.pending[c].end(), channels[c].begin(), channels[c].end());
        }
        while (st.pending.front().size() >= kDsfBlock) {
            st.put_dsf_group();
        }
    } else {
        st.scratch.resize(n * channels.size());
        for (usize i = 0; i < n; ++i) {
            for (usize c = 0; c < channels.size(); ++c) {
                st.scratch[i * channels.size() + c] = channels[c][i];
            }
        }
        st.put(st.scratch);
    }
    st.bytes_per_channel += n;
    if (!st.out) {
        return Error{ErrorCode::io, "Cannot write the file " + st.file.string()};
    }
    return {};
}

/// Writes the frame in a DSTF chunk.
Result<void> DsdFileWriter::write_dst_frame(std::span<const u8> frame) {
    auto& st = *state_;
    if (st.finished || st.format.kind != DsdFileKind::dsdiff_dst) {
        return Error{ErrorCode::invalid_argument, "The writer does not take DST frames."};
    }
    std::vector<std::byte> chunk;
    write_fourcc(chunk, "DSTF");
    write_be<8>(chunk, frame.size());
    st.put(chunk);
    st.put(frame);
    if (frame.size() % 2 != 0) {
        const std::array<u8, 1> pad{0};
        st.put(pad);
    }
    ++st.dst_frames;
    if (!st.out) {
        return Error{ErrorCode::io, "Cannot write the file " + st.file.string()};
    }
    return {};
}

/// Gives the samples so far.
u64 DsdFileWriter::samples() const noexcept {
    return state_ ? state_->samples() : 0;
}

/// Pads and sizes the data, adds DIIN to a DSDIFF file, sets the sizes in the header and renames the file.
Result<void> DsdFileWriter::finish(const DsdiffMetadata& metadata) {
    auto& st = *state_;
    if (st.finished) {
        return Error{ErrorCode::invalid_argument, "The writer is finished."};
    }
    const auto& f = st.format;
    const u64 samples = st.samples();
    std::vector<std::byte> v;
    if (f.kind == DsdFileKind::dsf) {
        if (!st.pending.front().empty()) {
            st.put_dsf_group();
        }
        const u64 data_end = static_cast<u64>(st.out.tellp());
        const auto tag = encode_id3v23(f.tag);
        st.put(tag);
        const u64 total = static_cast<u64>(st.out.tellp());
        write_le<8>(v, total);
        st.patch(12, v);
        if (!tag.empty()) {
            v.clear();
            write_le<8>(v, data_end);
            st.patch(20, v);
        }
        v.clear();
        write_le<8>(v, samples);
        st.patch(64, v);
        v.clear();
        write_le<8>(v, data_end - st.data_at + 12);
        st.patch(st.data_at - 8, v);
    } else {
        if (auto ok = check_metadata(metadata, samples, f.channels, f.sample_rate); !ok.ok()) {
            return ok;
        }
        u64 data_end = static_cast<u64>(st.out.tellp());
        const u64 data_size = data_end - st.data_at - 12;
        if (data_size % 2 != 0) {
            const std::array<u8, 1> pad{0};
            st.put(pad);
            ++data_end;
        }
        write_be<8>(v, data_size);
        st.patch(st.data_at + 4, v);
        if (f.kind == DsdFileKind::dsdiff_dst) {
            v.clear();
            write_be<4>(v, st.dst_frames);
            st.patch(st.data_at + 24, v);
        }
        if (!metadata.markers.empty() || !metadata.title.empty() || !metadata.artist.empty() ||
            !metadata.master_id.empty()) {
            v.clear();
            put_chunk(v, "DIIN", diin_body(metadata, f.sample_rate));
            st.put(v);
        }
        v.clear();
        write_be<8>(v, static_cast<u64>(st.out.tellp()) - 12);
        st.patch(4, v);
    }
    st.out.close();
    if (!st.out) {
        return Error{ErrorCode::io, "Cannot write the file " + st.file.string()};
    }
    std::error_code ec;
    std::filesystem::rename(st.part, st.file, ec);
    if (ec) {
        return Error{ErrorCode::io, "Cannot write the file " + st.file.string()};
    }
    st.finished = true;
    return {};
}

}  // namespace dc::formats
