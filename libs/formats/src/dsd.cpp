// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/formats/dsd.hpp>

#include <algorithm>
#include <array>
#include <string_view>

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
        auto inner = dsdiff_chunks(bytes, data->offset, data->offset + data->size);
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
    return channels >= 1 && channels <= 6 ? static_cast<u32>(channels) : 0;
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

/// Checks the markers against the audio.
Result<void> check_metadata(const DsdiffMetadata& meta, const DsdAudio& audio) {
    for (const DsdMarker& m : meta.markers) {
        if (m.position > audio.samples) {
            return Error{ErrorCode::invalid_argument, "A marker is after the end of the audio."};
        }
        if (m.channel > audio.channels.size()) {
            return Error{ErrorCode::invalid_argument, "A marker names a channel that the audio does not have."};
        }
        if (m.position / audio.sample_rate / 3600 > 0xFFFF) {
            return Error{ErrorCode::invalid_argument, "A marker is too late for a DSDIFF time."};
        }
    }
    return {};
}

}  // namespace

/// Writes FRM8 with FVER, PROP (FS, CHNL, CMPR and ABSS), the DSD chunk with the channels interleaved byte by byte,
/// and DIIN when there is metadata.
Result<std::vector<std::byte>> encode_dsdiff(const DsdAudio& audio, const DsdiffMetadata& metadata) {
    if (auto ok = check_audio(audio); !ok.ok()) {
        return ok.error();
    }
    if (auto ok = check_metadata(metadata, audio); !ok.ok()) {
        return ok.error();
    }
    std::vector<std::string> ids = audio.channel_ids;
    if (ids.size() != audio.channels.size()) {
        ids = standard_ids(audio.channels.size());
    }
    for (auto& id : ids) {
        id.resize(4, ' ');
    }
    const usize n = audio.channels.size();
    const u64 per_channel = bytes_for(audio.samples);

    std::vector<std::byte> prop;
    std::vector<std::byte> part;
    put_text(prop, "SND ");
    write_be<4>(part, audio.sample_rate);
    put_chunk(prop, "FS  ", part);
    part.clear();
    write_be<2>(part, n);
    for (const auto& id : ids) {
        put_text(part, id);
    }
    put_chunk(prop, "CHNL", part);
    part.clear();
    static constexpr std::string_view kName = "not compressed";
    put_text(part, "DSD ");
    part.push_back(static_cast<std::byte>(kName.size()));
    put_text(part, kName);
    put_chunk(prop, "CMPR", part);
    if (metadata.start_time) {
        part.clear();
        put_time(part, *metadata.start_time, audio.sample_rate);
        put_chunk(prop, "ABSS", part);
    }

    // The form header goes first, and its size is set at the end, so that the audio is copied only once.
    std::vector<std::byte> body;
    body.reserve(static_cast<usize>(per_channel * n + prop.size() + 256));
    write_fourcc(body, "FRM8");
    write_be<8>(body, 0);
    put_text(body, "DSD ");
    part.clear();
    write_be<4>(part, 0x01050000);
    put_chunk(body, "FVER", part);
    put_chunk(body, "PROP", prop);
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

}  // namespace dc::formats
