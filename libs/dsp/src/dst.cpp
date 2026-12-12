// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dsp/dst.hpp>

#include <algorithm>
#include <cstdlib>
#include <string>

namespace dc::dsp {

namespace {

/// The byte of DSD silence that fills a frame that cannot be decoded.
constexpr u8 kSilence = 0x69;

/// The fixed predictors of the filter coefficients, for methods 0, 1 and 2.
constexpr std::array<std::array<s32, 3>, 3> kFilterPredictors{{{-8, 0, 0}, {-16, 8, 0}, {-9, -5, 6}}};

/// The fixed predictors of the probability table entries, for methods 0, 1 and 2.
constexpr std::array<std::array<s32, 3>, 3> kTablePredictors{{{-8, 0, 0}, {-16, 8, 0}, {-24, 24, -8}}};

/// Gives the number of binary digits of x: the smallest y with 2^y > x.
u32 bit_length(u32 x) noexcept {
    u32 n = 0;
    while (x != 0) {
        ++n;
        x >>= 1U;
    }
    return n;
}

/// Gives floor(x / 8) for a signed x, also for negative values.
s32 floor_div8(s32 x) noexcept {
    return x >= 0 ? x / 8 : -((-x + 7) / 8);
}

/// Reads the header of a frame bit by bit, most significant bit first. A read past the end sets the
/// overrun flag and gives zeros.
class BitReader {
public:
    /// Reads from the frame.
    explicit BitReader(std::span<const u8> data) noexcept : data_(data), bits_(data.size() * 8) {}

    /// Reads one bit.
    u32 bit() noexcept {
        if (pos_ >= bits_) {
            overrun_ = true;
            ++pos_;
            return 0;
        }
        const u32 b = (data_[pos_ >> 3U] >> (7U - (pos_ & 7U))) & 1U;
        ++pos_;
        return b;
    }

    /// Reads an unsigned field of n bits (0 to 31).
    u32 bits(u32 n) noexcept {
        u32 v = 0;
        for (u32 i = 0; i < n; ++i) {
            v = (v << 1U) | bit();
        }
        return v;
    }

    /// Reads a signed two's complement field of n bits.
    s32 signed_bits(u32 n) noexcept {
        const u32 v = bits(n);
        const u32 sign = 1U << (n - 1U);
        return static_cast<s32>(v ^ sign) - static_cast<s32>(sign);
    }

    /// Reads a signed Rice code with parameter m.
    s32 rice(u32 m) noexcept {
        u32 q = 0;
        while (bit() == 0) {
            if (overrun_ || q > 4096) {
                overrun_ = true;
                return 0;
            }
            ++q;
        }
        const u32 u = (q << m) | bits(m);
        if (u == 0) {
            return 0;
        }
        return bit() == 1 ? -static_cast<s32>(u) : static_cast<s32>(u);
    }

    /// Gives the position, in bits from the start of the frame.
    [[nodiscard]] usize position() const noexcept { return pos_; }
    /// Tells if a read went past the end.
    [[nodiscard]] bool overrun() const noexcept { return overrun_; }

private:
    std::span<const u8> data_;
    usize bits_;
    usize pos_{0};
    bool overrun_{false};
};

/// Gives the error of a frame that breaks a rule.
Error bad_frame(const char* what) {
    return fail(ErrorCode::parse, std::string("Bad DST frame: ") + what);
}

/// Reads one segmentation (section 5.2) into the segment ends of each channel. min_bytes is the
/// shortest segment, max_per_channel and max_shared the most explicit lengths of a list.
Result<void> read_segmentation(BitReader& in, u32 channels, u32 frame_bytes, u32 min_bytes, u32 max_per_channel,
                               u32 max_shared, std::span<std::vector<u32>> ends) {
    const bool shared = in.bit() == 1;
    const u32 lists = shared ? 1 : channels;
    const u32 limit = shared ? max_shared : max_per_channel;
    const u32 free_bytes = frame_bytes - min_bytes;
    u32 resolution = 0;
    for (u32 c = 0; c < lists; ++c) {
        auto& e = ends[c];
        e.clear();
        u32 rem = free_bytes;
        u32 start = 0;
        while (in.bit() == 0) {
            if (in.overrun()) {
                return bad_frame("the header ends early");
            }
            if (e.size() >= limit) {
                return bad_frame("too many segments");
            }
            if (resolution == 0) {
                resolution = in.bits(bit_length(free_bytes));
                if (resolution == 0 || resolution > free_bytes) {
                    return bad_frame("a segment resolution out of range");
                }
            }
            const u32 length = resolution * in.bits(bit_length(rem / resolution));
            if (length < min_bytes || length > rem) {
                return bad_frame("a segment length out of range");
            }
            rem -= length;
            start += length;
            e.push_back(start);
        }
        e.push_back(frame_bytes);
    }
    if (shared) {
        for (u32 c = 1; c < channels; ++c) {
            ends[c] = ends[0];
        }
    }
    return {};
}

/// Reads one table mapping (section 6.2) over the segments, and gives the number of tables.
Result<u32> read_mapping(BitReader& in, u32 channels, std::span<const std::vector<u32>> ends,
                         std::span<std::vector<u32>> tables) {
    u32 count = 1;
    auto next = [&](u32& value) -> bool {
        value = in.bits(bit_length(count));
        if (value > count) {
            return false;
        }
        if (value == count) {
            ++count;
        }
        return true;
    };
    const bool shared = in.bit() == 1;
    for (u32 c = 0; c < channels; ++c) {
        tables[c].assign(ends[c].size(), 0);
    }
    if (shared) {
        for (u32 c = 1; c < channels; ++c) {
            if (ends[c].size() != ends[0].size()) {
                return bad_frame("a shared mapping over channels with other segment counts");
            }
        }
        for (usize j = 1; j < ends[0].size(); ++j) {
            if (!next(tables[0][j])) {
                return bad_frame("a table number out of range");
            }
        }
        for (u32 c = 1; c < channels; ++c) {
            tables[c] = tables[0];
        }
    } else {
        for (u32 c = 0; c < channels; ++c) {
            for (usize j = (c == 0 ? 1 : 0); j < ends[c].size(); ++j) {
                if (!next(tables[c][j])) {
                    return bad_frame("a table number out of range");
                }
            }
        }
    }
    if (count > 2 * channels) {
        return bad_frame("too many tables");
    }
    return count;
}

/// Reverses the order of the seven low bits.
u32 reverse7(u32 v) noexcept {
    u32 r = 0;
    for (u32 i = 0; i < 7; ++i) {
        r |= ((v >> i) & 1U) << (6U - i);
    }
    return r;
}

}  // namespace

/// Keeps the sizes and makes room for the largest number of tables.
DstDecoder::DstDecoder(u32 channels, u32 frame_bytes)
    : channels_(channels),
      frame_bytes_(frame_bytes),
      valid_(channels >= 1 && channels <= kMaxChannels &&
             (frame_bytes == kDstFrameBytesDsd64 || frame_bytes == 2 * kDstFrameBytesDsd64 ||
              frame_bytes == 4 * kDstFrameBytesDsd64)) {
    if (!valid_) {
        channels_ = std::clamp<u32>(channels, 1, kMaxChannels);
    }
    const usize most = 2U * kMaxChannels;
    coefficients_.resize(most);
    orders_.resize(most);
    tables_.resize(most);
    table_lengths_.resize(most);
    lookup_.resize(most * 16 * 256);
}

/// Copies a plain frame, or decodes a coded frame. A bad frame gives DSD silence.
Result<void> DstDecoder::decode(std::span<const u8> frame, std::span<u8> out) {
    if (!valid_) {
        return fail(ErrorCode::invalid_argument, "A DST decoder needs 1 to 6 channels and a DSD64, 128 or 256 frame");
    }
    if (out.size() != output_bytes()) {
        return fail(ErrorCode::invalid_argument, "The output of a DST frame has the wrong size");
    }
    info_ = {};
    if (frame.size() < 2) {
        std::fill(out.begin(), out.end(), kSilence);
        return bad_frame("the frame is shorter than 2 bytes");
    }
    if ((frame[0] & 0x80U) == 0) {
        if ((frame[0] & 0x3FU) != 0) {
            std::fill(out.begin(), out.end(), kSilence);
            return bad_frame("the stuffing bits of a plain frame are not 0");
        }
        const usize n = std::min(out.size(), frame.size() - 1);
        std::copy_n(frame.begin() + 1, n, out.begin());
        std::fill(out.begin() + static_cast<std::ptrdiff_t>(n), out.end(), kSilence);
        return {};
    }
    info_.coded = true;
    std::fill(out.begin(), out.end(), u8{0});
    auto ok = decode_coded(frame, out);
    if (!ok.ok()) {
        std::fill(out.begin(), out.end(), kSilence);
    }
    return ok;
}

/// Reads the header (segmentation, mapping, half-probability flags, filters and tables), then runs
/// the prediction and the arithmetic decoder for each bit, time first, then channel.
Result<void> DstDecoder::decode_coded(std::span<const u8> frame, std::span<u8> out) {
    const u32 nch = channels_;
    BitReader in(frame);
    (void)in.bit();  // The coded flag.

    std::array<std::vector<u32>, kMaxChannels> filter_ends;
    std::array<std::vector<u32>, kMaxChannels> table_ends;
    std::array<std::vector<u32>, kMaxChannels> filter_map;
    std::array<std::vector<u32>, kMaxChannels> table_map;
    const auto fe = std::span(filter_ends).first(nch);
    const auto te = std::span(table_ends).first(nch);

    // Segmentation.
    const bool same_segmentation = in.bit() == 1;
    if (auto ok = read_segmentation(in, nch, frame_bytes_, 128, 3, 4, fe); !ok.ok()) {
        return ok;
    }
    if (same_segmentation) {
        for (u32 c = 0; c < nch; ++c) {
            table_ends[c] = filter_ends[c];
        }
    } else if (auto ok = read_segmentation(in, nch, frame_bytes_, 4, 7, 7, te); !ok.ok()) {
        return ok;
    }

    // Mapping.
    const bool same_mapping = in.bit() == 1;
    auto filters = read_mapping(in, nch, fe, std::span(filter_map).first(nch));
    if (!filters.ok()) {
        return filters.error();
    }
    u32 table_count = filters.value();
    if (same_mapping) {
        for (u32 c = 0; c < nch; ++c) {
            if (table_ends[c].size() != filter_ends[c].size()) {
                return bad_frame("a copied mapping over other segment counts");
            }
            table_map[c] = filter_map[c];
        }
    } else {
        auto tables = read_mapping(in, nch, te, std::span(table_map).first(nch));
        if (!tables.ok()) {
            return tables.error();
        }
        table_count = tables.value();
    }
    const u32 filter_count = filters.value();
    info_.filters = filter_count;
    info_.tables = table_count;

    // Half-probability flags.
    std::array<bool, kMaxChannels> half{};
    for (u32 c = 0; c < nch; ++c) {
        half[c] = in.bit() == 1;
    }

    // Filters.
    for (u32 f = 0; f < filter_count; ++f) {
        auto& a = coefficients_[f];
        a.fill(0);
        const u32 order = in.bits(7) + 1;
        orders_[f] = order;
        if (in.bit() == 0) {
            for (u32 i = 0; i < order; ++i) {
                a[i] = in.signed_bits(9);
            }
        } else {
            const u32 method = in.bits(2);
            if (method == 3) {
                return bad_frame("filter method 3");
            }
            const u32 k = method + 1;
            if (k >= order) {
                return bad_frame("a filter with fewer coefficients than its method");
            }
            for (u32 i = 0; i < k; ++i) {
                a[i] = in.signed_bits(9);
            }
            const u32 m = in.bits(3);
            for (u32 i = k; i < order; ++i) {
                s32 x = 0;
                for (u32 t = 0; t < k; ++t) {
                    x += kFilterPredictors[method][t] * a[i - 1 - t];
                }
                a[i] = in.rice(m) - floor_div8(x + 4);
                if (a[i] < -256 || a[i] > 255) {
                    return bad_frame("a filter coefficient out of range");
                }
            }
        }
        if (in.overrun()) {
            return bad_frame("the header ends early");
        }
    }

    // Probability tables.
    for (u32 p = 0; p < table_count; ++p) {
        auto& e = tables_[p];
        const u32 length = in.bits(6) + 1;
        table_lengths_[p] = length;
        if (length == 1) {
            e[0] = 128;
        } else if (in.bit() == 0) {
            for (u32 i = 0; i < length; ++i) {
                e[i] = static_cast<u8>(in.bits(7) + 1);
            }
        } else {
            const u32 method = in.bits(2);
            if (method == 3) {
                return bad_frame("table method 3");
            }
            const u32 k = method + 1;
            if (k >= length) {
                return bad_frame("a table with fewer entries than its method");
            }
            std::array<s32, 64> v{};
            for (u32 i = 0; i < k; ++i) {
                v[i] = static_cast<s32>(in.bits(7) + 1);
            }
            const u32 m = in.bits(3);
            for (u32 i = k; i < length; ++i) {
                s32 x = 0;
                for (u32 t = 0; t < k; ++t) {
                    x += kTablePredictors[method][t] * v[i - 1 - t];
                }
                v[i] = in.rice(m) - floor_div8(x + 4);
                if (v[i] < 1 || v[i] > 128) {
                    return bad_frame("a table entry out of range");
                }
            }
            for (u32 i = 0; i < length; ++i) {
                e[i] = static_cast<u8>(v[i]);
            }
        }
        if (in.overrun()) {
            return bad_frame("the header ends early");
        }
    }

    // The arithmetic code: the bits after the header. Bits after the frame read as 0.
    const usize header = in.position();
    info_.header_bits = static_cast<u32>(header);
    const usize total = frame.size() * 8;
    const usize fs = total - header;
    auto code_bit = [&](usize i) -> u32 {
        if (i >= fs) {
            return 0;
        }
        const usize at = header + i;
        return (frame[at >> 3U] >> (7U - (at & 7U))) & 1U;
    };
    if (fs > 0 && code_bit(0) == 1) {
        return bad_frame("the first code bit is 1");
    }

    // The lookup tables of each filter: 16 groups of 8 history bits.
    for (u32 f = 0; f < filter_count; ++f) {
        const auto& a = coefficients_[f];
        s16* t = lookup_.data() + static_cast<usize>(f) * 16 * 256;
        const u32 groups = (orders_[f] + 7) / 8;
        std::fill(t + static_cast<usize>(groups) * 256, t + 16 * 256, s16{0});
        for (u32 g = 0; g < groups; ++g) {
            for (u32 v = 0; v < 256; ++v) {
                s32 sum = 0;
                for (u32 l = 0; l < 8; ++l) {
                    sum += ((v >> l) & 1U) != 0 ? a[8 * g + l] : -a[8 * g + l];
                }
                t[g * 256 + v] = static_cast<s16>(sum);
            }
        }
    }

    u32 range = 4095;
    u32 value = 0;
    for (usize i = 1; i <= 12; ++i) {
        value = (value << 1U) | code_bit(i);
    }
    usize ptr = 13;
    auto decode_symbol = [&](u32 p) -> u32 {
        const u32 q = (range >> 8U) | ((range >> 7U) & 1U);
        const u32 w0 = q * p;
        const u32 w1 = range - w0;
        u32 e = 1;
        if (value >= w1) {
            e = 0;
            value -= w1;
            range = w0;
        } else {
            range = w1;
        }
        while (range < 2048) {
            range <<= 1U;
            value = (value << 1U) | code_bit(ptr++);
        }
        return e;
    };

    // The coded X bit.
    (void)decode_symbol(reverse7(static_cast<u32>(coefficients_[0][0]) & 0x7FU) + 1);

    // The bits.
    std::array<u64, kMaxChannels> low{};
    std::array<u64, kMaxChannels> high{};
    std::array<usize, kMaxChannels> fseg{};
    std::array<usize, kMaxChannels> tseg{};
    std::array<u32, kMaxChannels> half_bits{};
    for (u32 c = 0; c < nch; ++c) {
        low[c] = 0xAAAAAAAAAAAAAAAAULL;
        high[c] = 0xAAAAAAAAAAAAAAAAULL;
        half_bits[c] = half[c] ? orders_[filter_map[c][0]] : 0;
    }
    const u32 nb = frame_bytes_ * 8;
    for (u32 n = 0; n < nb; ++n) {
        const u32 byte = n >> 3U;
        for (u32 c = 0; c < nch; ++c) {
            if (byte >= filter_ends[c][fseg[c]]) {
                ++fseg[c];
            }
            if (byte >= table_ends[c][tseg[c]]) {
                ++tseg[c];
            }
            const s16* t = lookup_.data() + static_cast<usize>(filter_map[c][fseg[c]]) * 16 * 256;
            s32 sum = 0;
            for (u32 g = 0; g < 8; ++g) {
                sum += t[g * 256 + ((low[c] >> (8U * g)) & 0xFFU)];
                sum += t[(g + 8) * 256 + ((high[c] >> (8U * g)) & 0xFFU)];
            }
            if (sum == 32768) {
                sum = -32768;
            }
            const u32 sign = sum < 0 ? 1U : 0U;
            u32 p = 128;
            if (n >= half_bits[c]) {
                const u32 q = table_map[c][tseg[c]];
                const u32 j = std::min(static_cast<u32>(std::abs(sum)) / 8U, table_lengths_[q] - 1);
                p = tables_[q][j];
            }
            const u32 y = sign ^ decode_symbol(p);
            high[c] = (high[c] << 1U) | (low[c] >> 63U);
            low[c] = (low[c] << 1U) | y;
            if (y != 0) {
                out[static_cast<usize>(byte) * nch + c] |= static_cast<u8>(0x80U >> (n & 7U));
            }
        }
    }
    if (fs > 7 && ptr < fs - 7) {
        return bad_frame("more than 7 code bits were not used");
    }
    return {};
}

}  // namespace dc::dsp
