// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dsp/dst_encoder.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>

#include "dst_internal.hpp"

namespace dc::dsp {
namespace {

using dst_detail::kLookupEntries;
using dst_detail::kLookupGroups;

/// The most entries of a probability table.
constexpr u32 kTableEntries = 64;
/// The largest filter coefficient (9-bit two's complement: -256 to 255).
constexpr s32 kMaxCoefficient = 255;
/// The largest sum of the magnitudes of the coefficients, so that a prediction fits in 16 bits.
constexpr f64 kMaxPredictionSum = 32000.0;
/// The bit of a symbol entry that holds the coded symbol.
constexpr u8 kSymbolBit = 0x80;

/// Writes bits, most significant bit first.
class BitWriter {
public:
    /// Adds the n low bits of v (n up to 32).
    void bits(u32 n, u32 v) {
        for (u32 i = n; i > 0; --i) {
            bit((v >> (i - 1U)) & 1U);
        }
    }
    /// Adds one bit.
    void bit(u32 b) { bits_.push_back(static_cast<u8>(b & 1U)); }
    /// Adds bits from a list of 0 and 1.
    void append(const std::vector<u8>& more) { bits_.insert(bits_.end(), more.begin(), more.end()); }
    /// Gives the number of bits.
    [[nodiscard]] usize size() const noexcept { return bits_.size(); }
    /// Packs the bits into bytes, with zeros after the last bit.
    [[nodiscard]] std::vector<u8> bytes() const {
        std::vector<u8> out((bits_.size() + 7) / 8, 0);
        for (usize i = 0; i < bits_.size(); ++i) {
            if (bits_[i] != 0) {
                out[i >> 3U] |= static_cast<u8>(0x80U >> (i & 7U));
            }
        }
        return out;
    }

private:
    std::vector<u8> bits_;  ///< One byte for each bit.
};

/// The arithmetic coder that DstDecoder reads: a 12-bit range, with a carry into the bits already written.
class ArithmeticEncoder {
public:
    /// Starts with the first code bit, which is always 0.
    ArithmeticEncoder() { out_.push_back(0); }

    /// Codes a symbol with a probability p (1 to 128, in 256) of the symbol 0.
    void encode(u32 symbol, u32 p) {
        const u32 w0 = dst_detail::zero_width(range_, p);
        const u32 w1 = range_ - w0;
        if (symbol != 0) {
            range_ = w1;
        } else {
            low_ += w1;
            range_ = w0;
            if (low_ >= kWindow) {
                low_ -= kWindow;
                carry();
            }
        }
        while (range_ < dst_detail::kRenormalizeBelow) {
            range_ <<= 1U;
            out_.push_back(static_cast<u8>((low_ >> 11U) & 1U));
            low_ = (low_ << 1U) & (kWindow - 1U);
        }
    }

    /// Writes the bits of the low end of the range, without the zeros at the end, and gives all code bits.
    std::vector<u8> finish() {
        for (u32 i = 12; i > 0; --i) {
            out_.push_back(static_cast<u8>((low_ >> (i - 1U)) & 1U));
        }
        while (out_.size() > 1 && out_.back() == 0) {
            out_.pop_back();
        }
        return std::move(out_);
    }

private:
    /// The size of the window of the code: 12 bits.
    static constexpr u32 kWindow = 4096;

    /// Adds one to the bits already written.
    void carry() {
        usize i = out_.size();
        while (i > 1 && out_[i - 1] == 1) {
            out_[--i] = 0;
        }
        if (i > 1) {
            out_[i - 1] = 1;
        }
    }

    u32 low_{0};                          ///< The low end of the range, in the window.
    u32 range_{dst_detail::kStartRange};  ///< The size of the range.
    std::vector<u8> out_;                 ///< The code bits, one byte for each bit.
};

/// Gives bit n of channel c of an interleaved frame.
u32 frame_bit(std::span<const u8> frame, u32 channels, u32 c, u32 n) noexcept {
    return (frame[static_cast<usize>(n >> 3U) * channels + c] >> (7U - (n & 7U))) & 1U;
}

}  // namespace

/// Keeps the sizes and makes the buffers for the largest frame.
DstEncoder::DstEncoder(u32 channels, u32 frame_bytes, DstEncoderOptions options)
    : channels_(std::clamp<u32>(channels, 1, DstDecoder::kMaxChannels)),
      frame_bytes_(frame_bytes),
      options_(options),
      valid_(channels >= 1 && channels <= DstDecoder::kMaxChannels && options.order >= 1 &&
             options.order <= DstDecoder::kMaxOrder &&
             (frame_bytes == kDstFrameBytesDsd64 || frame_bytes == 2 * kDstFrameBytesDsd64 ||
              frame_bytes == 4 * kDstFrameBytesDsd64)),
      checker_(channels_, frame_bytes) {
    coefficients_.resize(channels_);
    tables_.resize(channels_);
    lookup_.resize(static_cast<usize>(channels_) * kLookupGroups * kLookupEntries);
    if (valid_) {
        symbols_.resize(static_cast<usize>(frame_bytes_) * 8 * channels_);
        check_.resize(input_bytes());
    }
}

/// Models the frame, writes the coded frame, and keeps the plain frame when it is smaller or the check fails.
Result<std::vector<u8>> DstEncoder::encode(std::span<const u8> frame) {
    if (!valid_) {
        return fail(ErrorCode::invalid_argument,
                    "A DST encoder needs 1 to 6 channels, an order of 1 to 128 and a DSD64, 128 or 256 frame");
    }
    if (frame.size() != input_bytes()) {
        return fail(ErrorCode::invalid_argument, "A DSD frame for the DST encoder has the wrong size");
    }
    info_ = {};
    for (u32 c = 0; c < channels_; ++c) {
        make_filter(frame, c);
    }
    model(frame);
    std::vector<u8> coded;
    write_frame(coded);
    if (coded.size() < frame.size() + 1) {
        bool same = true;
        if (options_.verify) {
            same = checker_.decode(coded, check_).ok() && std::equal(check_.begin(), check_.end(), frame.begin());
            info_.verify_failed = !same;
        }
        if (same) {
            info_.coded = true;
            info_.bytes = coded.size();
            return coded;
        }
    }
    std::vector<u8> plain;
    plain.reserve(frame.size() + 1);
    plain.push_back(0x00);
    plain.insert(plain.end(), frame.begin(), frame.end());
    info_.header_bits = 0;
    info_.bytes = plain.size();
    return plain;
}

/// Finds the linear predictor of the ±1 samples of the channel with the Levinson-Durbin method, then scales and
/// rounds it to 9-bit coefficients.
void DstEncoder::make_filter(std::span<const u8> frame, u32 c) {
    const u32 nb = frame_bytes_ * 8;
    const u32 order = options_.order;
    // The bits of the channel, packed 64 to a word with bit n in bit n % 64 of word n / 64.
    std::vector<u64> words((nb + 63) / 64 + 3, 0);
    for (u32 n = 0; n < nb; ++n) {
        words[n / 64] |= u64{frame_bit(frame, channels_, c, n)} << (n % 64U);
    }
    // R[k] = sum of s(n) s(n + k) = (nb - k) - 2 × (the bits that differ).
    std::vector<f64> r(order + 1, 0.0);
    for (u32 k = 0; k <= order; ++k) {
        const u32 shift_words = k / 64;
        const u32 shift_bits = k % 64;
        const u32 count = nb - k;
        u64 differ = 0;
        for (u32 w = 0; w * 64 < count; ++w) {
            u64 shifted = words[w + shift_words] >> shift_bits;
            if (shift_bits != 0) {
                shifted |= words[w + shift_words + 1] << (64U - shift_bits);
            }
            u64 x = words[w] ^ shifted;
            const u32 left = count - w * 64;
            if (left < 64) {
                x &= (u64{1} << left) - 1U;
            }
            differ += static_cast<u64>(std::popcount(x));
        }
        r[k] = static_cast<f64>(count) - 2.0 * static_cast<f64>(differ);
    }
    r[0] *= 1.0 + 1e-9;
    // Levinson-Durbin: a[j] predicts s(n) from s(n - 1 - j).
    std::vector<f64> a(order, 0.0);
    std::vector<f64> prev(order, 0.0);
    f64 err = r[0];
    for (u32 i = 0; i < order && err > 0.0; ++i) {
        f64 acc = r[i + 1];
        for (u32 j = 0; j < i; ++j) {
            acc -= a[j] * r[i - j];
        }
        const f64 k = acc / err;
        prev = a;
        a[i] = k;
        for (u32 j = 0; j < i; ++j) {
            a[j] = prev[j] - k * prev[i - 1 - j];
        }
        err *= 1.0 - k * k;
    }
    f64 largest = 0.0;
    f64 total = 0.0;
    for (const f64 v : a) {
        largest = std::max(largest, std::abs(v));
        total += std::abs(v);
    }
    f64 scale = largest > 0.0 ? static_cast<f64>(kMaxCoefficient) / largest : 0.0;
    if (scale * total > kMaxPredictionSum) {
        scale = kMaxPredictionSum / total;
    }
    auto& coef = coefficients_[c];
    coef.fill(0);
    for (u32 j = 0; j < order; ++j) {
        coef[j] = std::clamp(static_cast<s32>(std::lround(a[j] * scale)), -kMaxCoefficient - 1, kMaxCoefficient);
    }
    dst_detail::build_lookup(coef, order, lookup_.data() + static_cast<usize>(c) * kLookupGroups * kLookupEntries);
}

/// Runs the prediction as the decoder does, keeps the symbol of each bit, and makes a table from how often each
/// table entry sees the symbol 0.
void DstEncoder::model(std::span<const u8> frame) {
    const u32 nb = frame_bytes_ * 8;
    for (u32 c = 0; c < channels_; ++c) {
        const s16* t = lookup_.data() + static_cast<usize>(c) * kLookupGroups * kLookupEntries;
        std::array<u32, kTableEntries> zeros{};
        std::array<u32, kTableEntries> totals{};
        u64 low = dst_detail::kStartHistory;
        u64 high = dst_detail::kStartHistory;
        for (u32 n = 0; n < nb; ++n) {
            const s32 sum = dst_detail::predict(t, low, high);
            const u32 sign = sum < 0 ? 1U : 0U;
            const u32 y = frame_bit(frame, channels_, c, n);
            const u32 symbol = y ^ sign;
            const u32 j = std::min(static_cast<u32>(std::abs(sum)) / 8U, kTableEntries - 1);
            symbols_[static_cast<usize>(n) * channels_ + c] = static_cast<u8>(j | (symbol != 0 ? kSymbolBit : 0U));
            ++totals[j];
            zeros[j] += symbol == 0 ? 1U : 0U;
            high = (high << 1U) | (low >> 63U);
            low = (low << 1U) | y;
        }
        u32 length = 1;
        for (u32 j = 0; j < kTableEntries; ++j) {
            if (totals[j] != 0) {
                length = j + 1;
            }
        }
        auto& table = tables_[c];
        table.assign(length, 128);
        if (length > 1) {
            for (u32 j = 0; j < length; ++j) {
                if (totals[j] == 0) {
                    continue;
                }
                const f64 p = 256.0 * (static_cast<f64>(zeros[j]) + 0.4) / (static_cast<f64>(totals[j]) + 0.8);
                table[j] = static_cast<u8>(std::clamp<long>(std::lround(p), 1, 128));
            }
        }
    }
}

/// Writes the header (one segment and one filter and table for each channel, no half-probability bits, plain
/// coefficients and entries) and the arithmetic code of the symbols.
void DstEncoder::write_frame(std::vector<u8>& out) {
    BitWriter w;
    w.bit(1);  // Coded.
    w.bit(1);  // The tables use the segments of the filters.
    w.bit(1);  // One segmentation for all channels.
    w.bit(1);  // No segment ends: one segment for the frame.
    w.bit(1);  // The tables use the mapping of the filters.
    const bool shared = channels_ == 1;
    w.bit(shared ? 1U : 0U);
    if (!shared) {
        for (u32 c = 1; c < channels_; ++c) {
            w.bits(dst_detail::bit_length(c), c);  // A new filter for each channel.
        }
    }
    for (u32 c = 0; c < channels_; ++c) {
        w.bit(0);  // No half-probability bits.
    }
    for (u32 c = 0; c < channels_; ++c) {
        w.bits(7, options_.order - 1);
        w.bit(0);  // Plain coefficients.
        for (u32 i = 0; i < options_.order; ++i) {
            w.bits(9, static_cast<u32>(coefficients_[c][i]) & 0x1FFU);
        }
    }
    for (u32 c = 0; c < channels_; ++c) {
        const auto& table = tables_[c];
        w.bits(6, static_cast<u32>(table.size()) - 1);
        if (table.size() > 1) {
            w.bit(0);  // Plain entries.
            for (const u8 e : table) {
                w.bits(7, e - 1U);
            }
        }
    }
    info_.header_bits = static_cast<u32>(w.size());

    ArithmeticEncoder code;
    code.encode(1, dst_detail::reverse7(static_cast<u32>(coefficients_[0][0]) & 0x7FU) + 1);
    const usize count = symbols_.size();
    for (usize i = 0; i < count; ++i) {
        const u32 c = static_cast<u32>(i % channels_);
        const u8 s = symbols_[i];
        const auto& table = tables_[c];
        const u32 j = s & 0x3FU;
        const u32 p = table.size() == 1 ? 128U : table[std::min<usize>(j, table.size() - 1)];
        code.encode((s & kSymbolBit) != 0 ? 1U : 0U, p);
    }
    w.append(code.finish());
    out = w.bytes();
}

}  // namespace dc::dsp
