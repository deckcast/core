// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/formats/wav.hpp>

#include <array>
#include <cstring>
#include <limits>
#include <string>

#include "byte_io.hpp"
#include "sample_codec.hpp"

namespace dc::formats {
namespace {

using detail::is_fourcc;
using detail::read_le;

constexpr std::uint16_t format_pcm = 0x0001;
constexpr std::uint16_t format_float = 0x0003;
constexpr std::uint16_t format_extensible = 0xFFFE;

/// The last 14 bytes of the KSDATAFORMAT_SUBTYPE GUIDs. The first 2 bytes are the format tag.
constexpr std::array<std::uint8_t, 14> guid_tail{0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x80,
                                                 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71};

/// The fields of a fmt chunk that the decoder uses.
struct WavFormat {
    std::uint16_t tag{0};
    std::uint16_t channels{0};
    std::uint32_t sample_rate{0};
    std::uint16_t block_align{0};
    std::uint16_t bits{0};
};

/// Parses a fmt chunk.
Result<WavFormat> parse_fmt(std::span<const std::byte> chunk) {
    if (chunk.size() < 16) {
        return fail(ErrorCode::parse, "The WAV fmt chunk is too short.");
    }
    WavFormat f;
    f.tag = static_cast<std::uint16_t>(read_le<2>(chunk.data()));
    f.channels = static_cast<std::uint16_t>(read_le<2>(chunk.data() + 2));
    f.sample_rate = static_cast<std::uint32_t>(read_le<4>(chunk.data() + 4));
    f.block_align = static_cast<std::uint16_t>(read_le<2>(chunk.data() + 12));
    f.bits = static_cast<std::uint16_t>(read_le<2>(chunk.data() + 14));
    if (f.tag == format_extensible) {
        if (chunk.size() < 40) {
            return fail(ErrorCode::parse, "The WAV extensible fmt chunk is too short.");
        }
        const std::uint16_t valid_bits = static_cast<std::uint16_t>(read_le<2>(chunk.data() + 18));
        if (std::memcmp(chunk.data() + 26, guid_tail.data(), guid_tail.size()) != 0) {
            return fail(ErrorCode::unsupported, "The WAV sub-format is not PCM or float.");
        }
        f.tag = static_cast<std::uint16_t>(read_le<2>(chunk.data() + 24));
        // The container size decides the layout. The valid bits are only information.
        static_cast<void>(valid_bits);
    }
    return f;
}

/// Gives the sample format of a fmt chunk.
Result<SampleFormat> sample_format_of(const WavFormat& f) {
    if (f.tag == format_pcm) {
        switch (f.bits) {
            case 8: return SampleFormat::uint8;
            case 16: return SampleFormat::int16;
            case 24: return SampleFormat::int24;
            case 32: return SampleFormat::int32;
            default: break;
        }
    } else if (f.tag == format_float) {
        switch (f.bits) {
            case 32: return SampleFormat::float32;
            case 64: return SampleFormat::float64;
            default: break;
        }
    } else {
        return fail(ErrorCode::unsupported, "The WAV format tag " + std::to_string(f.tag) + " is not supported.");
    }
    return fail(ErrorCode::unsupported, "The WAV bit depth " + std::to_string(f.bits) + " is not supported.");
}

}  // namespace

/// Decodes a WAV file that is in memory.
Result<PcmAudio> decode_wav(std::span<const std::byte> bytes) {
    if (bytes.size() < 12) {
        return fail(ErrorCode::parse, "The data is too short for a WAV file.");
    }
    if (is_fourcc(bytes.data(), "RF64") || is_fourcc(bytes.data(), "BW64")) {
        return fail(ErrorCode::unsupported, "RF64 and BW64 WAV files are not supported.");
    }
    if (!is_fourcc(bytes.data(), "RIFF") || !is_fourcc(bytes.data() + 8, "WAVE")) {
        return fail(ErrorCode::parse, "The data is not a RIFF WAVE file.");
    }

    std::span<const std::byte> fmt_chunk;
    std::span<const std::byte> data_chunk;
    bool have_fmt = false;
    bool have_data = false;
    std::size_t pos = 12;
    while (pos + 8 <= bytes.size() && !have_data) {
        const std::byte* header = bytes.data() + pos;
        // A writer that streams can leave the size at 0 or 0xFFFFFFFF; use what is in the file.
        const auto declared = static_cast<std::size_t>(read_le<4>(header + 4));
        const std::size_t available = bytes.size() - pos - 8;
        const std::size_t size = declared > available ? available : declared;
        const std::span<const std::byte> body = bytes.subspan(pos + 8, size);
        if (is_fourcc(header, "fmt ")) {
            fmt_chunk = body;
            have_fmt = true;
        } else if (is_fourcc(header, "data")) {
            data_chunk = body;
            have_data = true;
        }
        pos += 8 + size + (size & 1U);  // Chunks are padded to an even size.
    }
    if (!have_fmt) {
        return fail(ErrorCode::parse, "The WAV file has no fmt chunk before the data.");
    }
    if (!have_data) {
        return fail(ErrorCode::parse, "The WAV file has no data chunk.");
    }

    auto fmt = parse_fmt(fmt_chunk);
    if (!fmt) {
        return fmt.error();
    }
    const WavFormat& f = fmt.value();
    auto format = sample_format_of(f);
    if (!format) {
        return format.error();
    }
    if (f.channels == 0 || f.sample_rate == 0) {
        return fail(ErrorCode::parse, "The WAV file has no channels or no sample rate.");
    }
    if (static_cast<std::size_t>(f.block_align) != f.channels * bytes_per_sample(format.value())) {
        return fail(ErrorCode::unsupported, "The WAV block alignment does not match the sample format.");
    }

    PcmAudio audio;
    audio.sample_rate = f.sample_rate;
    audio.channels = f.channels;
    audio.source_format = format.value();
    const std::size_t whole = data_chunk.size() - data_chunk.size() % f.block_align;
    detail::decode_samples(data_chunk.first(whole), audio.source_format, detail::Endian::little, audio.samples);
    return audio;
}

/// Encodes audio as a WAV file in memory.
Result<std::vector<std::byte>> encode_wav(const PcmAudio& audio, SampleFormat format) {
    if (format == SampleFormat::int8 || format == SampleFormat::float64) {
        return fail(ErrorCode::invalid_argument, "The WAV writer does not write this sample format.");
    }
    if (audio.channels == 0 || audio.sample_rate == 0) {
        return fail(ErrorCode::invalid_argument, "The audio has no channels or no sample rate.");
    }
    const std::size_t sample_size = bytes_per_sample(format);
    const std::size_t frames = audio.frames();
    const std::size_t data_size = frames * audio.channels * sample_size;
    const bool is_float = format == SampleFormat::float32;
    const bool extensible = audio.channels > 2 || sample_size > 2;
    const std::size_t fmt_size = extensible ? 40 : (is_float ? 18 : 16);
    const std::size_t fact_size = is_float ? 12 : 0;
    const std::size_t riff_size = 4 + (8 + fmt_size) + fact_size + (8 + data_size) + (data_size & 1U);
    if (riff_size > std::numeric_limits<std::uint32_t>::max()) {
        return fail(ErrorCode::invalid_argument, "The audio is too long for a WAV file (4 GiB).");
    }

    const auto bits = static_cast<std::uint16_t>(sample_size * 8);
    const auto block_align = static_cast<std::uint16_t>(audio.channels * sample_size);
    const std::uint16_t tag = is_float ? format_float : format_pcm;

    std::vector<std::byte> out;
    out.reserve(riff_size + 8);
    detail::write_fourcc(out, "RIFF");
    detail::write_le<4>(out, riff_size);
    detail::write_fourcc(out, "WAVE");
    detail::write_fourcc(out, "fmt ");
    detail::write_le<4>(out, fmt_size);
    detail::write_le<2>(out, extensible ? format_extensible : tag);
    detail::write_le<2>(out, audio.channels);
    detail::write_le<4>(out, audio.sample_rate);
    detail::write_le<4>(out, std::uint64_t{audio.sample_rate} * block_align);
    detail::write_le<2>(out, block_align);
    detail::write_le<2>(out, bits);
    if (extensible) {
        detail::write_le<2>(out, 22);    // Size of the extension.
        detail::write_le<2>(out, bits);  // Valid bits per sample.
        // Speaker positions: the standard layouts for 1 to 8 channels, else no positions.
        constexpr std::array<std::uint32_t, 9> masks{0x0, 0x4, 0x3, 0x7, 0x33, 0x37, 0x3F, 0x13F, 0x63F};
        detail::write_le<4>(out, audio.channels < masks.size() ? masks[audio.channels] : 0U);
        detail::write_le<2>(out, tag);
        for (const std::uint8_t b : guid_tail) {
            out.push_back(static_cast<std::byte>(b));
        }
    } else if (is_float) {
        detail::write_le<2>(out, 0);  // No extension.
    }
    if (is_float) {
        detail::write_fourcc(out, "fact");
        detail::write_le<4>(out, 4);
        detail::write_le<4>(out, frames);
    }
    detail::write_fourcc(out, "data");
    detail::write_le<4>(out, data_size);
    detail::encode_samples(std::span<const float>(audio.samples).first(frames * audio.channels), format,
                           detail::Endian::little, out);
    if ((data_size & 1U) != 0) {
        out.push_back(std::byte{0});
    }
    return out;
}

/// Reads and decodes a WAV file.
Result<PcmAudio> read_wav(const std::filesystem::path& file) {
    auto bytes = detail::read_file(file);
    if (!bytes) {
        return bytes.error();
    }
    return decode_wav(bytes.value());
}

/// Encodes and writes a WAV file.
Result<void> write_wav(const std::filesystem::path& file, const PcmAudio& audio, SampleFormat format) {
    auto bytes = encode_wav(audio, format);
    if (!bytes) {
        return bytes.error();
    }
    return detail::write_file(file, bytes.value());
}

}  // namespace dc::formats
