// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "sample_codec.hpp"

#include "byte_io.hpp"

namespace dc::formats::detail {
namespace {

/// Reads an unsigned integer of N bytes in the given byte order.
template <std::size_t N>
std::uint64_t read_n(const std::byte* p, Endian endian) noexcept {
    return endian == Endian::little ? read_le<N>(p) : read_be<N>(p);
}

/// Appends an unsigned integer of N bytes in the given byte order.
template <std::size_t N>
void write_n(std::vector<std::byte>& out, std::uint64_t v, Endian endian) {
    if (endian == Endian::little) {
        write_le<N>(out, v);
    } else {
        write_be<N>(out, v);
    }
}

}  // namespace

/// Converts packed samples to float and appends them to out.
void decode_samples(std::span<const std::byte> bytes, SampleFormat format, Endian endian, std::vector<float>& out) {
    const std::size_t size = bytes_per_sample(format);
    const std::size_t count = bytes.size() / size;
    out.reserve(out.size() + count);
    const std::byte* p = bytes.data();
    for (std::size_t i = 0; i < count; ++i, p += size) {
        switch (format) {
            case SampleFormat::uint8: out.push_back(int_to_float(std::to_integer<int>(*p) - 128, 8)); break;
            case SampleFormat::int8: out.push_back(int_to_float(sign_extend(read_n<1>(p, endian), 8), 8)); break;
            case SampleFormat::int16: out.push_back(int_to_float(sign_extend(read_n<2>(p, endian), 16), 16)); break;
            case SampleFormat::int24: out.push_back(int_to_float(sign_extend(read_n<3>(p, endian), 24), 24)); break;
            case SampleFormat::int32: out.push_back(int_to_float(sign_extend(read_n<4>(p, endian), 32), 32)); break;
            case SampleFormat::float32:
                out.push_back(bits_float(static_cast<std::uint32_t>(read_n<4>(p, endian))));
                break;
            case SampleFormat::float64: out.push_back(static_cast<float>(bits_double(read_n<8>(p, endian)))); break;
        }
    }
}

/// Converts float samples to packed samples and appends them to out.
void encode_samples(std::span<const float> samples, SampleFormat format, Endian endian, std::vector<std::byte>& out) {
    out.reserve(out.size() + samples.size() * bytes_per_sample(format));
    for (const float s : samples) {
        switch (format) {
            case SampleFormat::uint8: out.push_back(static_cast<std::byte>(float_to_int(s, 8) + 128)); break;
            case SampleFormat::int8: write_n<1>(out, static_cast<std::uint32_t>(float_to_int(s, 8)), endian); break;
            case SampleFormat::int16: write_n<2>(out, static_cast<std::uint32_t>(float_to_int(s, 16)), endian); break;
            case SampleFormat::int24: write_n<3>(out, static_cast<std::uint32_t>(float_to_int(s, 24)), endian); break;
            case SampleFormat::int32: write_n<4>(out, static_cast<std::uint32_t>(float_to_int(s, 32)), endian); break;
            case SampleFormat::float32: write_n<4>(out, float_bits(s), endian); break;
            case SampleFormat::float64: write_n<8>(out, double_bits(static_cast<double>(s)), endian); break;
        }
    }
}

}  // namespace dc::formats::detail
