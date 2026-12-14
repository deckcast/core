// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The LZX decoder of CHM files. It is written from the public specification [MS-PATCH] "LZX DELTA Compression and
/// Decompression" of Microsoft (the parts that LZX DELTA has in common with LZX), without the chunk size prefix and the
/// extra length field that only LZX DELTA has. No decoder source code was read.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <array>
#include <span>
#include <vector>

namespace dc::fs::detail {

/// The bytes of one LZX frame: the stream is aligned to 16 bits after each frame ([MS-PATCH] 2.2.1).
inline constexpr usize kLzxFrame = 32768;

/// A canonical Huffman code of LZX: a look-up table for short codes and the code ranges for long codes.
class LzxHuffman {
public:
    /// The value that decode() gives for bits that are not a code.
    static constexpr u32 kBad = 0xFFFFFFFF;

    /// Makes the code from the code lengths (0 to 16; 0 for no code). It fails when the lengths give more codes than
    /// the bits can hold. A code with fewer codes than the bits can hold is accepted; its free bits are not codes.
    [[nodiscard]] bool build(std::span<const u8> lengths, unsigned fast_bits);

    /// Gives the symbol of the code in the first bits of a 16-bit look-ahead value, and the bits of the code.
    [[nodiscard]] u32 decode(u32 peek16, unsigned& used) const noexcept {
        const u32 e = fast_[peek16 >> (16 - fast_bits_)];
        if (e != 0) {
            used = e & 31U;
            return e >> 5;
        }
        return decode_long(peek16, used);
    }

private:
    /// Finds a code that is longer than the look-up table.
    [[nodiscard]] u32 decode_long(u32 peek16, unsigned& used) const noexcept;

    unsigned fast_bits_{1};
    std::vector<u32> fast_ = std::vector<u32>(2);  // (symbol << 5) | length, or 0.
    std::array<u32, 17> count_{};                  // The codes of each length.
    std::array<u32, 17> first_code_{};             // The first code of each length.
    std::array<u32, 17> first_index_{};            // The index in sorted_ of the first symbol of each length.
    std::vector<u16> sorted_;                      // The symbols, by length and then by value.
};

/// An LZX decoder that decodes one frame at a time. A stream can have reset points (CHM files have one at each reset
/// interval): there the code lengths, the repeated offsets and the E8 header start again, and the decoder can start
/// there with an empty window.
class LzxDecoder {
public:
    /// Makes a decoder for a window of 2^window_bits bytes (15 to 21).
    explicit LzxDecoder(unsigned window_bits);

    /// Starts at a reset point. input is the compressed data from the reset point; position is the number of bytes
    /// that the stream gave before it. With keep_window, the window keeps the bytes of the previous frames (the decoder
    /// decoded up to the reset point); without it, a match to a byte before position fails and needs_earlier() is true.
    void reset(std::span<const u8> input, u64 position, bool keep_window);

    /// Decodes the next frame into out: kLzxFrame bytes, or fewer for the last frame of the stream.
    [[nodiscard]] Result<void> frame(std::span<u8> out);

    /// Gives the number of bytes that the stream gave before the next frame.
    [[nodiscard]] u64 position() const noexcept { return frame_pos_; }

    /// Tells if the last frame() failed because a match points before the start of the window data.
    [[nodiscard]] bool needs_earlier() const noexcept { return needs_earlier_; }

private:
    /// Puts 16-bit words into the bit buffer until it has 17 bits or more.
    void fill() noexcept {
        while (bits_ <= 16) {
            u32 word = 0;
            if (ip_ + 1 < in_.size()) {
                word = static_cast<u32>(in_[ip_]) | (static_cast<u32>(in_[ip_ + 1]) << 8);
            } else if (ip_ < in_.size()) {
                word = in_[ip_];
            }
            ip_ += 2;
            buf_ |= word << (16 - bits_);
            bits_ += 16;
        }
    }

    /// Gives the next 16 bits without using them.
    u32 peek16() noexcept {
        fill();
        return buf_ >> 16;
    }

    /// Uses n bits (0 to 16) of the bit buffer.
    void drop(unsigned n) noexcept {
        buf_ = n >= 32 ? 0 : buf_ << n;
        bits_ -= n;
    }

    /// Reads n bits (0 to 17).
    u32 read(unsigned n) noexcept {
        if (n == 0) {
            return 0;
        }
        if (n > 16) {
            const u32 high = read(n - 16);
            return (high << 16) | read(16);
        }
        fill();
        const u32 v = buf_ >> (32 - n);
        drop(n);
        return v;
    }

    /// Decodes one symbol of a code; gives LzxHuffman::kBad for bits that are not a code.
    u32 symbol(const LzxHuffman& code) noexcept {
        unsigned used = 0;
        const u32 s = code.decode(peek16(), used);
        if (s != LzxHuffman::kBad) {
            drop(used);
        }
        return s;
    }

    /// Tells the number of input bytes that the reads used.
    [[nodiscard]] u64 used_bytes() const noexcept { return (ip_ * 8 - bits_ + 7) / 8; }

    /// Reads the code lengths of the elements first to last of a tree with a pretree ([MS-PATCH] 2.5).
    Result<void> read_lengths(std::span<u8> lengths, usize first, usize last);
    /// Reads a block header and the trees of the block.
    Result<void> read_block();
    /// Decodes the literals and matches of a verbatim or aligned offset block up to the end of the frame.
    Result<void> decode_tokens(u64 frame_end);
    /// Copies the bytes of an uncompressed block up to the end of the frame.
    Result<void> copy_stored(u64 frame_end);
    /// Undoes the E8 translation in the bytes of a frame ([MS-PATCH] 2.2.2).
    void undo_e8(std::span<u8> out, u64 frame_offset) const noexcept;

    unsigned window_bits_;
    std::vector<u8> window_;
    u64 mask_{0};
    usize main_elements_{0};
    std::array<u32, 52> base_{};   // The base position of each position slot.
    std::array<u8, 52> footer_{};  // The footer bits of each position slot.
    std::span<const u8> in_;
    usize ip_{0};
    u32 buf_{0};
    unsigned bits_{0};
    u64 pos_{0};        // The bytes decoded into the window.
    u64 frame_pos_{0};  // The start of the next frame (pos_ can be past it after a long match).
    u64 valid_from_{0};
    u64 reset_at_{0};
    bool header_{false};  // The E8 header of the reset point is read.
    bool e8_{false};
    u32 e8_size_{0};
    int block_type_{0};
    u32 remaining_{0};
    bool odd_{false};  // The uncompressed block has an odd size.
    std::array<u32, 3> r_{1, 1, 1};
    std::vector<u8> main_lengths_;
    std::vector<u8> length_lengths_;
    LzxHuffman main_;
    LzxHuffman length_;
    LzxHuffman aligned_;
    LzxHuffman pretree_;
    bool needs_earlier_{false};
};

}  // namespace dc::fs::detail
