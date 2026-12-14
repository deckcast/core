// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The LZH static Huffman decoder, from the "Compression Algorithm Specification" of the UEFI specification (19.2, "Data
// Format"). The names in the comments are the names of that chapter. UEFI uses 14 position symbols and a 4-bit size
// field; LHA and ARJ use the same format with more position symbols and a 5-bit size field (LzhParams). The stream has
// no size fields and no terminator: the decoder stops at the size of the original data.

#include "lzh.hpp"

#include "lzx.hpp"

#include <array>
#include <string>
#include <vector>

namespace dc::fs::detail {

namespace {

/// The symbols of the Char&Len Set: 256 characters and 254 string lengths (3 to 256).
constexpr unsigned kCharLen = 510;
/// The symbols of the Extra Set.
constexpr unsigned kExtra = 19;

/// Gives a parse error for damaged LZH data.
Error bad_lzh(const char* what) {
    return Error{ErrorCode::parse, std::string("The LZH data is damaged: ") + what};
}

/// Reads bits from bytes, the highest bit of each byte first (19.2.1). After the end, it reads zeros and notes it.
class MsbBits {
public:
    /// Keeps the bytes.
    explicit MsbBits(std::span<const u8> in) : in_(in) {}

    /// Gives the next 16 bits without using them.
    u32 peek16() noexcept {
        while (count_ <= 24) {
            const u32 b = at_ < in_.size() ? in_[at_] : 0U;
            ++at_;
            buf_ |= b << (24 - count_);
            count_ += 8;
        }
        return buf_ >> 16;
    }

    /// Uses n bits (0 to 16).
    void drop(unsigned n) noexcept {
        buf_ <<= n;
        count_ -= n;
    }

    /// Reads n bits (0 to 16).
    u32 read(unsigned n) noexcept {
        if (n == 0) {
            return 0;
        }
        const u32 v = peek16() >> (16 - n);
        drop(n);
        return v;
    }

    /// Tells if the reads used bytes after the end of the input.
    [[nodiscard]] bool past_end() const noexcept { return (at_ * 8 - count_) > in_.size() * 8; }

private:
    std::span<const u8> in_;
    usize at_{0};
    u32 buf_{0};
    unsigned count_{0};
};

/// A Huffman code of a block: a canonical code, or one symbol with no bits (an array size of 0).
struct BlockCode {
    LzxHuffman code;  ///< The canonical code.
    u32 only{0};      ///< The only symbol, when single is true.
    bool single{false};
};

/// Decodes one symbol of a block code; gives LzxHuffman::kBad for bits that are not a code.
u32 decode(BlockCode& c, MsbBits& bits) {
    if (c.single) {
        return c.only;
    }
    unsigned used = 0;
    const u32 s = c.code.decode(bits.peek16(), used);
    if (s != LzxHuffman::kBad) {
        bits.drop(used);
    }
    return s;
}

/// Reads a code length of the Extra Set or the Position Set: 3 bits, and for 7 a "1" for each more and a "0".
u8 read_small_length(MsbBits& bits) {
    u32 l = bits.read(3);
    if (l == 7) {
        while (l < 17 && bits.read(1) == 1) {
            ++l;
        }
    }
    return static_cast<u8>(l);
}

/// Reads the Extra Set or the Position Set code length array: its size, then the lengths (19.2.3.1). The Extra Set
/// has a 2-bit count of zero lengths after its third length.
Result<void> read_small_code(MsbBits& bits, BlockCode& out, unsigned symbols, unsigned size_bits, bool extra) {
    const unsigned size = bits.read(size_bits);
    if (size == 0) {
        out.single = true;
        out.only = bits.read(size_bits);
        if (out.only >= symbols) {
            return bad_lzh("the only code of a set is not a symbol");
        }
        return {};
    }
    if (size > symbols) {
        return bad_lzh("a code length array is too long");
    }
    std::vector<u8> lengths(symbols, 0);
    unsigned i = 0;
    while (i < size) {
        lengths[i] = read_small_length(bits);
        if (lengths[i] > 16) {
            return bad_lzh("a code is longer than 16 bits");
        }
        ++i;
        if (extra && i == 3) {
            i += bits.read(2);
        }
    }
    out.single = false;
    if (!out.code.build(lengths, 8)) {
        return bad_lzh("a code length array has too many codes");
    }
    return {};
}

/// Reads the Char&Len Set code length array: its 9-bit size, then the lengths coded with the Extra Set (19.2.3.1).
Result<void> read_char_code(MsbBits& bits, BlockCode& extra, BlockCode& out) {
    const unsigned size = bits.read(9);
    if (size == 0) {
        out.single = true;
        out.only = bits.read(9);
        if (out.only >= kCharLen) {
            return bad_lzh("the only character code is not a symbol");
        }
        return {};
    }
    if (size > kCharLen) {
        return bad_lzh("the character code length array is too long");
    }
    std::vector<u8> lengths(kCharLen, 0);
    unsigned i = 0;
    while (i < size) {
        const u32 c = decode(extra, bits);
        if (c == LzxHuffman::kBad || c >= kExtra) {
            return bad_lzh("a character code length has no extra code");
        }
        if (c <= 2) {
            const unsigned zeros = c == 0 ? 1 : (c == 1 ? bits.read(4) + 3 : bits.read(9) + 20);
            if (zeros > size - i) {
                return bad_lzh("a run of zero lengths is too long");
            }
            i += zeros;
        } else {
            lengths[i++] = static_cast<u8>(c - 2);
        }
    }
    out.single = false;
    if (!out.code.build(lengths, 11)) {
        return bad_lzh("the character code length array has too many codes");
    }
    return {};
}

}  // namespace

/// Reads blocks until the output is full: the block header with the three code length arrays, then Block Size symbols
/// of the Char&Len Set, each string length followed by its String Position (19.2.3.2).
Result<void> lzh_decode(std::span<const u8> in, std::span<u8> out, const LzhParams& params) {
    MsbBits bits(in);
    BlockCode extra;
    BlockCode chars;
    BlockCode positions;
    usize pos = 0;
    while (pos < out.size()) {
        u32 left = bits.read(16);
        if (left == 0) {
            return bad_lzh("a block has no symbols");
        }
        if (auto ok = read_small_code(bits, extra, kExtra, 5, true); !ok) {
            return ok;
        }
        if (auto ok = read_char_code(bits, extra, chars); !ok) {
            return ok;
        }
        if (auto ok = read_small_code(bits, positions, params.position_symbols, params.position_bits, false); !ok) {
            return ok;
        }
        while (left > 0 && pos < out.size()) {
            --left;
            const u32 c = decode(chars, bits);
            if (c == LzxHuffman::kBad) {
                return bad_lzh("a code is not in the character code");
            }
            if (c < 256) {
                out[pos++] = static_cast<u8>(c);
                continue;
            }
            const usize length = c - 256 + 3;
            const u32 p = decode(positions, bits);
            if (p == LzxHuffman::kBad || p >= params.position_symbols) {
                return bad_lzh("a code is not in the position code");
            }
            const u32 value = p <= 1 ? p : ((u32{1} << (p - 1)) | bits.read(p - 1));
            const usize distance = static_cast<usize>(value) + 1;
            if (distance > pos || distance > params.window) {
                return bad_lzh("a string points before the start of the data");
            }
            if (length > out.size() - pos) {
                return bad_lzh("a string goes past the end of the data");
            }
            for (usize k = 0; k < length; ++k) {
                out[pos + k] = out[pos + k - distance];
            }
            pos += length;
        }
        if (bits.past_end()) {
            return bad_lzh("the data ends early");
        }
    }
    return {};
}

/// Reads tokens until the output is full. Each token starts with a unary count k (k "1" bits and a "0", or 7 "1" bits
/// with no "0"). k = 0 is a literal byte (8 bits). Else the string length is 2^k + 1 + the next k bits, and the
/// distance follows: a unary count j (up to 4, with no "0" after 4), and distance - 1 = 2^(9 + j) - 512 + the next
/// 9 + j bits. These rules come from the output of the arj program (a black box), not from a document.
Result<void> arj_fast_decode(std::span<const u8> in, std::span<u8> out) {
    MsbBits bits(in);
    usize pos = 0;
    while (pos < out.size()) {
        unsigned k = 0;
        while (k < 7 && bits.read(1) == 1) {
            ++k;
        }
        if (k == 0) {
            out[pos++] = static_cast<u8>(bits.read(8));
        } else {
            const usize length = (usize{1} << k) + 1 + bits.read(k);
            unsigned j = 0;
            while (j < 4 && bits.read(1) == 1) {
                ++j;
            }
            const usize distance = (usize{1} << (9 + j)) - 512 + bits.read(9 + j) + 1;
            if (distance > pos) {
                return bad_lzh("a string points before the start of the data");
            }
            if (length > out.size() - pos) {
                return bad_lzh("a string goes past the end of the data");
            }
            for (usize n = 0; n < length; ++n) {
                out[pos + n] = out[pos + n - distance];
            }
            pos += length;
        }
        if (bits.past_end()) {
            return bad_lzh("the data ends early");
        }
    }
    return {};
}

}  // namespace dc::fs::detail
