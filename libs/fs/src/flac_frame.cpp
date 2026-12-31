// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The section numbers are those of RFC 9639.

#include "flac_frame.hpp"

#include "bit_reader.hpp"

#include <array>
#include <optional>
#include <vector>

namespace dc::fs::detail {

namespace {

constexpr u32 kSampleBits = 16;
constexpr u32 kMaxOrder = 32;

/// How the two channels of a frame hold left and right (section 9.1.3).
enum class Stereo : u8 {
    independent,  ///< Left and right.
    left_side,    ///< Left, and left minus right.
    side_right,   ///< Left minus right, and right.
    mid_side,     ///< The mean of left and right, and left minus right.
};

/// The facts of a frame header.
struct FrameHeader {
    u32 samples{0};                      ///< The samples of each channel.
    Stereo stereo{Stereo::independent};  ///< The channels.
};

/// Gives the error for a damaged frame.
Error damaged(const char* what) {
    return {ErrorCode::parse, std::string("A FLAC frame has ") + what};
}

/// Reads the number of samples of a frame from its code (section 9.1.1). The larger codes have a field after the
/// header.
u32 block_samples(u32 code, MsbBitReader& in) noexcept {
    switch (code) {
        case 0: return 0;
        case 1: return 192;
        case 2:
        case 3:
        case 4:
        case 5: return 144U << code;
        case 6: return in.bits(8) + 1;
        case 7: return in.bits(16) + 1;
        default: return 1U << code;
    }
}

/// Reads a frame header (section 9.1).
Result<FrameHeader> read_header(MsbBitReader& in) {
    constexpr u32 kSync = 0x7FFC;  // 14 bits of sync and a zero bit.
    if (in.bits(15) != kSync) {
        return damaged("no sync");
    }
    in.skip(1);  // Fixed or variable block size.
    const u32 size_code = in.bits(4);
    const u32 rate_code = in.bits(4);
    const u32 channels = in.bits(4);
    const u32 bits_code = in.bits(3);
    in.skip(1);
    if (channels != 1 && (channels < 8 || channels > 10)) {
        return fail(ErrorCode::unsupported, "The FLAC data is not stereo");
    }
    // Code 0 refers to the stream header, which the container does not have: it is always 16 bits there.
    if (bits_code != 0 && bits_code != 4) {
        return fail(ErrorCode::unsupported, "The FLAC data does not have 16 bits");
    }
    // The number of the frame has the length code of UTF-8: the one bits at the start of the first byte.
    const u32 first = in.bits(8);
    for (u32 mask = 0x40; (first & 0x80U) != 0 && (first & mask) != 0; mask >>= 1U) {
        in.skip(8);
    }
    FrameHeader out;
    out.samples = block_samples(size_code, in);
    // The sample rate can have a field too. The CRC-8 ends the header.
    in.skip(rate_code == 12 ? 8 : rate_code == 13 || rate_code == 14 ? 16 : 0);
    in.skip(8);
    out.stereo = channels == 1 ? Stereo::independent : static_cast<Stereo>(channels - 7);
    if (out.samples == 0) {
        return damaged("no number of samples");
    }
    return out;
}

/// Reads the residual of a subframe (section 9.2.7) to the samples after the warm-up samples.
/// @param in The bits.
/// @param order The number of warm-up samples.
/// @param out The samples of the subframe.
Result<void> read_residual(MsbBitReader& in, u32 order, std::span<s32> out) {
    const u32 method = in.bits(2);
    if (method > 1) {
        return damaged("an unknown residual");
    }
    const u32 parameter_bits = method == 0 ? 4 : 5;
    const u32 escape = (1U << parameter_bits) - 1;
    const u32 partition_order = in.bits(4);
    const usize partition = out.size() >> partition_order;
    if (partition << partition_order != out.size() || partition < order) {
        return damaged("a wrong partition order");
    }
    usize at = order;
    for (usize end = partition; end <= out.size(); end += partition) {
        const u32 parameter = in.bits(parameter_bits);
        if (parameter == escape) {
            const u32 bits = in.bits(5);
            for (; at < end; ++at) {
                out[at] = bits == 0 ? 0 : in.signed_bits(bits);
            }
        } else {
            for (; at < end; ++at) {
                const u32 high = in.unary();
                const u32 folded = high << parameter | in.bits(parameter);
                out[at] = static_cast<s32>(folded >> 1U) ^ -static_cast<s32>(folded & 1U);
            }
        }
        if (in.overrun()) {
            return damaged("too few bytes");
        }
    }
    return {};
}

/// Adds the prediction to the residual (sections 9.2.5 and 9.2.6): the sum of the last samples times the coefficients.
/// @param coefficients The coefficients, the one of the last sample first.
/// @param shift The bits that the sum loses.
/// @param out The warm-up samples, then the residual.
void add_prediction(std::span<const s32> coefficients, u32 shift, std::span<s32> out) noexcept {
    const usize order = coefficients.size();
    for (usize i = order; i < out.size(); ++i) {
        s64 sum = 0;
        for (usize k = 0; k < order; ++k) {
            sum += s64{coefficients[k]} * out[i - 1 - k];
        }
        // Damaged data can give a sum that is too large. The wrap is defined for unsigned numbers.
        out[i] = static_cast<s32>(static_cast<u32>(out[i]) + static_cast<u32>(sum >> shift));
    }
}

/// Reads one channel of a frame (section 9.2).
/// @param in The bits.
/// @param bits The bits of a sample: a side channel has one more.
/// @param out The samples.
Result<void> read_subframe(MsbBitReader& in, u32 bits, std::span<s32> out) {
    // The coefficients of the fixed predictors of order 0 to 4.
    constexpr std::array<std::array<s32, 4>, 5> kFixed{
        {{0, 0, 0, 0}, {1, 0, 0, 0}, {2, -1, 0, 0}, {3, -3, 1, 0}, {4, -6, 4, -1}}};
    in.skip(1);
    const u32 type = in.bits(6);
    const u32 wasted = in.bits(1) != 0 ? in.unary() + 1 : 0;
    if (wasted >= bits) {
        return damaged("no used bits");
    }
    bits -= wasted;
    if (type == 0) {
        std::fill(out.begin(), out.end(), in.signed_bits(bits));
    } else if (type == 1) {
        for (s32& sample : out) {
            sample = in.signed_bits(bits);
        }
    } else {
        const bool linear = type >= 32;
        const u32 order = linear ? type - 31 : type - 8;
        if ((!linear && (type < 8 || type > 12)) || order > out.size()) {
            return damaged("an unknown subframe");
        }
        for (u32 i = 0; i < order; ++i) {
            out[i] = in.signed_bits(bits);
        }
        std::array<s32, kMaxOrder> coefficients{};
        u32 shift = 0;
        if (linear) {
            const u32 precision = in.bits(4) + 1;
            shift = in.bits(5);
            if (precision == 16 || shift > 15) {
                return damaged("a wrong predictor");
            }
            for (u32 i = 0; i < order; ++i) {
                coefficients[i] = in.signed_bits(precision);
            }
        } else {
            std::copy(kFixed[order].begin(), kFixed[order].end(), coefficients.begin());
        }
        if (auto r = read_residual(in, order, out); !r.ok()) {
            return r;
        }
        add_prediction(std::span<const s32>(coefficients).first(order), shift, out);
    }
    if (wasted != 0) {
        for (s32& sample : out) {
            sample = static_cast<s32>(static_cast<u32>(sample) << wasted);
        }
    }
    return {};
}

/// Changes the two channels of a frame to left and right.
void join_stereo(Stereo stereo, std::span<const s32> a, std::span<const s32> b, std::span<s16> out) noexcept {
    for (usize i = 0; i * 2 < out.size(); ++i) {
        s32 left = a[i];
        s32 right = b[i];
        switch (stereo) {
            case Stereo::independent: break;
            case Stereo::left_side: right = left - right; break;
            case Stereo::side_right: left += right; break;
            case Stereo::mid_side: {
                // The lowest bit of the side is the bit that the mean lost.
                const s32 mid = left * 2 + (right & 1);
                left = (mid + right) >> 1;
                right = (mid - right) >> 1;
                break;
            }
        }
        out[i * 2] = static_cast<s16>(left);
        out[i * 2 + 1] = static_cast<s16>(right);
    }
}

}  // namespace

/// One frame after the other. The container has its own check of the bytes, so the two CRCs of a frame are not used.
Result<usize> decode_flac_frames(std::span<const u8> in, std::span<s16> out) {
    MsbBitReader bits(in);
    std::array<std::vector<s32>, 2> channels;
    usize done = 0;
    while (done < out.size()) {
        const auto header = read_header(bits);
        if (!header.ok()) {
            return header.error();
        }
        const Stereo stereo = header.value().stereo;
        const usize samples = header.value().samples;
        if (samples > (out.size() - done) / 2) {
            return damaged("too many samples");
        }
        for (usize c = 0; c < 2; ++c) {
            channels[c].resize(samples);
            const bool side =
                c == 0 ? stereo == Stereo::side_right : stereo == Stereo::left_side || stereo == Stereo::mid_side;
            if (auto r = read_subframe(bits, kSampleBits + (side ? 1 : 0), channels[c]); !r.ok()) {
                return r.error();
            }
        }
        bits.align();
        bits.skip(16);
        if (bits.overrun()) {
            return damaged("too few bytes");
        }
        join_stereo(stereo, channels[0], channels[1], out.subspan(done, samples * 2));
        done += samples * 2;
    }
    return bits.byte_position();
}

}  // namespace dc::fs::detail
