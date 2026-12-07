// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/formats/aiff.hpp>

#include <cmath>
#include <limits>
#include <string>

#include "byte_io.hpp"
#include "sample_codec.hpp"

namespace dc::formats {
namespace {

using detail::Endian;
using detail::is_fourcc;
using detail::read_be;

/// The AIFF-C version timestamp that the FVER chunk must hold.
constexpr std::uint32_t aifc_version = 0xA2805140;

/// The fields of a COMM chunk that the decoder uses.
struct Comm {
    std::uint16_t channels{0};
    std::uint32_t frames{0};
    std::uint16_t bits{0};
    double sample_rate{0.0};
    SampleFormat format{SampleFormat::int16};
    Endian endian{Endian::big};
};

/// Gives the integer sample format whose container holds the given bit count.
Result<SampleFormat> int_format_for_bits(std::uint16_t bits) {
    if (bits >= 1 && bits <= 8) {
        return SampleFormat::int8;
    }
    if (bits <= 16) {
        return SampleFormat::int16;
    }
    if (bits <= 24) {
        return SampleFormat::int24;
    }
    if (bits <= 32) {
        return SampleFormat::int32;
    }
    return fail(ErrorCode::unsupported, "The AIFF bit depth " + std::to_string(bits) + " is not supported.");
}

/// Parses a COMM chunk. is_aifc tells if the file is AIFF-C, which adds a compression type.
Result<Comm> parse_comm(std::span<const std::byte> chunk, bool is_aifc) {
    if (chunk.size() < (is_aifc ? 22U : 18U)) {
        return fail(ErrorCode::parse, "The AIFF COMM chunk is too short.");
    }
    Comm c;
    c.channels = static_cast<std::uint16_t>(read_be<2>(chunk.data()));
    c.frames = static_cast<std::uint32_t>(read_be<4>(chunk.data() + 2));
    c.bits = static_cast<std::uint16_t>(read_be<2>(chunk.data() + 6));
    c.sample_rate = extended_to_double(chunk.subspan<8, 10>());

    const std::byte* type = is_aifc ? chunk.data() + 18 : nullptr;
    if (type == nullptr || is_fourcc(type, "NONE") || is_fourcc(type, "twos")) {
        auto format = int_format_for_bits(c.bits);
        if (!format) {
            return format.error();
        }
        c.format = format.value();
    } else if (is_fourcc(type, "sowt")) {
        auto format = int_format_for_bits(c.bits);
        if (!format) {
            return format.error();
        }
        c.format = format.value();
        c.endian = Endian::little;
    } else if (is_fourcc(type, "fl32") || is_fourcc(type, "FL32")) {
        c.format = SampleFormat::float32;
    } else if (is_fourcc(type, "fl64") || is_fourcc(type, "FL64")) {
        c.format = SampleFormat::float64;
    } else {
        return fail(ErrorCode::unsupported, "The AIFF-C compression type is not supported.");
    }
    return c;
}

}  // namespace

/// Converts an 80-bit IEEE extended value to double.
double extended_to_double(std::span<const std::byte, 10> bytes) noexcept {
    const auto sign_exp = static_cast<std::uint32_t>(read_be<2>(bytes.data()));
    const std::uint64_t mantissa = read_be<8>(bytes.data() + 2);
    const int exponent = static_cast<int>(sign_exp & 0x7FFFU);
    if (exponent == 0 && mantissa == 0) {
        return 0.0;
    }
    if (exponent == 0x7FFF) {
        return std::numeric_limits<double>::quiet_NaN();
    }
    const double value = std::ldexp(static_cast<double>(mantissa), exponent - 16383 - 63);
    return (sign_exp & 0x8000U) != 0 ? -value : value;
}

/// Converts a value to the 80-bit IEEE extended format.
std::array<std::byte, 10> double_to_extended(double value) noexcept {
    std::array<std::byte, 10> out{};
    if (value == 0.0 || !std::isfinite(value)) {
        return out;
    }
    std::uint32_t sign = 0;
    if (value < 0.0) {
        sign = 0x8000;
        value = -value;
    }
    int e = 0;
    const double m = std::frexp(value, &e);  // value = m * 2^e, with m in [0.5, 1).
    const auto mantissa = static_cast<std::uint64_t>(std::ldexp(m, 64));
    const std::uint32_t sign_exp = sign | static_cast<std::uint32_t>(e - 1 + 16383);
    std::vector<std::byte> tmp;
    detail::write_be<2>(tmp, sign_exp);
    detail::write_be<8>(tmp, mantissa);
    for (std::size_t i = 0; i < out.size(); ++i) {
        out[i] = tmp[i];
    }
    return out;
}

/// Decodes an AIFF or AIFF-C file that is in memory.
Result<PcmAudio> decode_aiff(std::span<const std::byte> bytes) {
    if (bytes.size() < 12 || !is_fourcc(bytes.data(), "FORM")) {
        return fail(ErrorCode::parse, "The data is not an IFF FORM file.");
    }
    const bool is_aifc = is_fourcc(bytes.data() + 8, "AIFC");
    if (!is_aifc && !is_fourcc(bytes.data() + 8, "AIFF")) {
        return fail(ErrorCode::parse, "The FORM file is not AIFF or AIFF-C.");
    }

    std::span<const std::byte> comm_chunk;
    std::span<const std::byte> ssnd_chunk;
    bool have_comm = false;
    bool have_ssnd = false;
    std::size_t pos = 12;
    while (pos + 8 <= bytes.size()) {
        const std::byte* header = bytes.data() + pos;
        const auto declared = static_cast<std::size_t>(read_be<4>(header + 4));
        const std::size_t available = bytes.size() - pos - 8;
        const std::size_t size = declared > available ? available : declared;
        const std::span<const std::byte> body = bytes.subspan(pos + 8, size);
        if (is_fourcc(header, "COMM")) {
            comm_chunk = body;
            have_comm = true;
        } else if (is_fourcc(header, "SSND")) {
            ssnd_chunk = body;
            have_ssnd = true;
        }
        pos += 8 + size + (size & 1U);
    }
    if (!have_comm) {
        return fail(ErrorCode::parse, "The AIFF file has no COMM chunk.");
    }
    auto comm = parse_comm(comm_chunk, is_aifc);
    if (!comm) {
        return comm.error();
    }
    const Comm& c = comm.value();
    if (c.channels == 0 || !(c.sample_rate >= 1.0) || c.sample_rate > 4.0e9) {
        return fail(ErrorCode::parse, "The AIFF file has no channels or a sample rate that is not valid.");
    }

    PcmAudio audio;
    audio.sample_rate = static_cast<std::uint32_t>(std::lround(c.sample_rate));
    audio.channels = c.channels;
    audio.source_format = c.format;
    if (c.frames == 0) {
        return audio;
    }
    if (!have_ssnd || ssnd_chunk.size() < 8) {
        return fail(ErrorCode::parse, "The AIFF file has frames but no SSND chunk.");
    }
    const auto offset = static_cast<std::size_t>(read_be<4>(ssnd_chunk.data()));
    if (offset > ssnd_chunk.size() - 8) {
        return fail(ErrorCode::parse, "The AIFF SSND offset is past the end of the chunk.");
    }
    const std::span<const std::byte> data = ssnd_chunk.subspan(8 + offset);
    const std::size_t frame_size = bytes_per_sample(c.format) * c.channels;
    std::size_t frames = data.size() / frame_size;
    if (frames > c.frames) {
        frames = c.frames;
    }
    detail::decode_samples(data.first(frames * frame_size), c.format, c.endian, audio.samples);
    return audio;
}

/// Encodes audio as an AIFF or AIFF-C file in memory.
Result<std::vector<std::byte>> encode_aiff(const PcmAudio& audio, SampleFormat format) {
    if (format == SampleFormat::uint8 || format == SampleFormat::float64) {
        return fail(ErrorCode::invalid_argument, "The AIFF writer does not write this sample format.");
    }
    if (audio.channels == 0 || audio.sample_rate == 0) {
        return fail(ErrorCode::invalid_argument, "The audio has no channels or no sample rate.");
    }
    const bool is_float = format == SampleFormat::float32;
    const std::size_t sample_size = bytes_per_sample(format);
    const std::size_t frames = audio.frames();
    const std::size_t data_size = frames * audio.channels * sample_size;
    // The compression name is a Pascal string, padded to an even length.
    constexpr std::string_view float_name = "32-bit floating point";
    const std::size_t name_size = (1 + float_name.size() + 1) & ~std::size_t{1};
    const std::size_t comm_size = is_float ? 22 + name_size : 18;
    const std::size_t fver_size = is_float ? 12 : 0;
    const std::size_t ssnd_size = 8 + data_size;
    const std::size_t form_size = 4 + fver_size + (8 + comm_size) + (8 + ssnd_size) + (ssnd_size & 1U);
    if (form_size > std::numeric_limits<std::uint32_t>::max() || frames > std::numeric_limits<std::uint32_t>::max()) {
        return fail(ErrorCode::invalid_argument, "The audio is too long for an AIFF file (4 GiB).");
    }

    std::vector<std::byte> out;
    out.reserve(form_size + 8);
    detail::write_fourcc(out, "FORM");
    detail::write_be<4>(out, form_size);
    detail::write_fourcc(out, is_float ? "AIFC" : "AIFF");
    if (is_float) {
        detail::write_fourcc(out, "FVER");
        detail::write_be<4>(out, 4);
        detail::write_be<4>(out, aifc_version);
    }
    detail::write_fourcc(out, "COMM");
    detail::write_be<4>(out, comm_size);
    detail::write_be<2>(out, audio.channels);
    detail::write_be<4>(out, frames);
    detail::write_be<2>(out, sample_size * 8);
    for (const std::byte b : double_to_extended(static_cast<double>(audio.sample_rate))) {
        out.push_back(b);
    }
    if (is_float) {
        detail::write_fourcc(out, "fl32");
        out.push_back(static_cast<std::byte>(float_name.size()));
        for (const char ch : float_name) {
            out.push_back(static_cast<std::byte>(ch));
        }
        if ((1 + float_name.size()) % 2 != 0) {
            out.push_back(std::byte{0});
        }
    }
    detail::write_fourcc(out, "SSND");
    detail::write_be<4>(out, ssnd_size);
    detail::write_be<4>(out, 0);  // Offset.
    detail::write_be<4>(out, 0);  // Block size.
    detail::encode_samples(std::span<const float>(audio.samples).first(frames * audio.channels), format, Endian::big,
                           out);
    if ((ssnd_size & 1U) != 0) {
        out.push_back(std::byte{0});
    }
    return out;
}

/// Reads and decodes an AIFF or AIFF-C file.
Result<PcmAudio> read_aiff(const std::filesystem::path& file) {
    auto bytes = detail::read_file(file);
    if (!bytes) {
        return bytes.error();
    }
    return decode_aiff(bytes.value());
}

/// Encodes and writes an AIFF or AIFF-C file.
Result<void> write_aiff(const std::filesystem::path& file, const PcmAudio& audio, SampleFormat format) {
    auto bytes = encode_aiff(audio, format);
    if (!bytes) {
        return bytes.error();
    }
    return detail::write_file(file, bytes.value());
}

}  // namespace dc::formats
