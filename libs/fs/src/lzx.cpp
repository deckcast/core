// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The LZX decoder, from [MS-PATCH] "LZX DELTA Compression and Decompression" of Microsoft. The section numbers in the
// comments are the numbers of that document. LZX DELTA adds a chunk size prefix (2.2.1) and an extra length field
// (2.6.6) to LZX; the LZX of CHM files has neither, so the longest match is 257 bytes.

#include "lzx.hpp"

#include <algorithm>
#include <cstring>

namespace dc::fs::detail {

namespace {

/// The block types (2.3.1.1).
constexpr int kVerbatim = 1;
/// An aligned offset block.
constexpr int kAligned = 2;
/// An uncompressed block.
constexpr int kUncompressed = 3;

/// The elements of a pretree, of the length tree and of the aligned offset tree (2.4).
constexpr usize kPretree = 20;
/// The elements of the length tree.
constexpr usize kLengthTree = 249;
/// The elements of the aligned offset tree.
constexpr usize kAlignedTree = 8;

/// Gives the position slots of a window size (2.1.6).
usize position_slots(unsigned window_bits) noexcept {
    switch (window_bits) {
        case 15: return 30;
        case 16: return 32;
        case 17: return 34;
        case 18: return 36;
        case 19: return 38;
        case 20: return 42;
        default: return 50;
    }
}

/// Gives a parse error for damaged LZX data.
Error bad_lzx(const char* what) {
    return Error{ErrorCode::parse, std::string("The LZX data is damaged: ") + what};
}

}  // namespace

/// Counts the codes of each length, checks that they fit, and fills the look-up table and the code ranges.
bool LzxHuffman::build(std::span<const u8> lengths, unsigned fast_bits) {
    count_.fill(0);
    for (const u8 l : lengths) {
        if (l > 16) {
            return false;
        }
        ++count_[l];
    }
    count_[0] = 0;
    s64 left = 1;
    for (usize l = 1; l <= 16; ++l) {
        left = left * 2 - static_cast<s64>(count_[l]);
        if (left < 0) {
            return false;
        }
    }
    u32 code = 0;
    u32 index = 0;
    for (usize l = 1; l <= 16; ++l) {
        code = (code + count_[l - 1]) << 1;
        first_code_[l] = code;
        first_index_[l] = index;
        index += count_[l];
    }
    sorted_.assign(index, 0);
    std::array<u32, 17> next = first_index_;
    for (usize s = 0; s < lengths.size(); ++s) {
        if (lengths[s] != 0) {
            sorted_[next[lengths[s]]++] = static_cast<u16>(s);
        }
    }
    fast_bits_ = fast_bits;
    fast_.assign(usize{1} << fast_bits, 0);
    for (unsigned l = 1; l <= fast_bits; ++l) {
        for (u32 k = 0; k < count_[l]; ++k) {
            const u32 c = first_code_[l] + k;
            const u32 sym = sorted_[first_index_[l] + k];
            const usize from = static_cast<usize>(c) << (fast_bits - l);
            const usize n = usize{1} << (fast_bits - l);
            std::fill_n(fast_.begin() + static_cast<std::ptrdiff_t>(from), n, (sym << 5) | l);
        }
    }
    return true;
}

/// Tries each length after the look-up table: the first bits are a code of that length when they are in its range.
u32 LzxHuffman::decode_long(u32 peek16, unsigned& used) const noexcept {
    for (unsigned l = fast_bits_ + 1; l <= 16; ++l) {
        const u32 c = peek16 >> (16 - l);
        const u32 k = c - first_code_[l];
        if (k < count_[l]) {
            used = l;
            return sorted_[first_index_[l] + k];
        }
    }
    return kBad;
}

/// Makes the window and the position slot tables (2.6.2).
LzxDecoder::LzxDecoder(unsigned window_bits) : window_bits_(std::clamp(window_bits, 15U, 21U)) {
    window_.resize(std::max(usize{1} << window_bits_, kLzxFrame * 2));
    mask_ = window_.size() - 1;
    main_elements_ = 256 + 8 * position_slots(window_bits_);
    main_lengths_.resize(main_elements_);
    length_lengths_.resize(kLengthTree);
    u32 base = 0;
    for (usize s = 0; s < base_.size(); ++s) {
        footer_[s] = static_cast<u8>(s < 4 ? 0 : std::min<usize>((s - 2) / 2, 17));
        base_[s] = base;
        base += u32{1} << footer_[s];
    }
}

/// Clears the code lengths, the repeated offsets and the block, and keeps the input of the reset point.
void LzxDecoder::reset(std::span<const u8> input, u64 position, bool keep_window) {
    in_ = input;
    ip_ = 0;
    buf_ = 0;
    bits_ = 0;
    if (!keep_window || pos_ != position) {
        valid_from_ = position;
    }
    pos_ = position;
    frame_pos_ = position;
    reset_at_ = position;
    header_ = false;
    e8_ = false;
    e8_size_ = 0;
    block_type_ = 0;
    remaining_ = 0;
    odd_ = false;
    r_ = {1, 1, 1};
    std::fill(main_lengths_.begin(), main_lengths_.end(), u8{0});
    std::fill(length_lengths_.begin(), length_lengths_.end(), u8{0});
    needs_earlier_ = false;
}

/// Reads a pretree (20 lengths of 4 bits) and then the lengths, as changes from the previous lengths and runs.
Result<void> LzxDecoder::read_lengths(std::span<u8> lengths, usize first, usize last) {
    std::array<u8, kPretree> pre{};
    for (u8& l : pre) {
        l = static_cast<u8>(read(4));
    }
    if (!pretree_.build(pre, 8)) {
        return bad_lzx("a pretree has too many codes");
    }
    usize x = first;
    while (x < last) {
        const u32 code = symbol(pretree_);
        if (code == LzxHuffman::kBad) {
            return bad_lzx("a tree has a code that is not in its pretree");
        }
        if (code == 17 || code == 18) {
            const usize zeros = code == 17 ? read(4) + 4 : read(5) + 20;
            if (zeros > last - x) {
                return bad_lzx("a run of zero lengths goes past the end of a tree");
            }
            std::fill_n(lengths.begin() + static_cast<std::ptrdiff_t>(x), zeros, u8{0});
            x += zeros;
        } else if (code == 19) {
            const usize same = read(1) + 4;
            const u32 next = symbol(pretree_);
            if (next > 16) {
                return bad_lzx("a run of lengths has a code that is not a length");
            }
            if (same > last - x) {
                return bad_lzx("a run of lengths goes past the end of a tree");
            }
            const u8 value = static_cast<u8>((lengths[x] + 17 - next) % 17);
            std::fill_n(lengths.begin() + static_cast<std::ptrdiff_t>(x), same, value);
            x += same;
        } else {
            lengths[x] = static_cast<u8>((lengths[x] + 17 - code) % 17);
            ++x;
        }
    }
    return {};
}

/// Reads the block type and size (2.3.1), and the trees (2.3.2.2, 2.3.2.3) or the repeated offsets (2.3.2.1).
Result<void> LzxDecoder::read_block() {
    block_type_ = static_cast<int>(read(3));
    const u32 high = read(8);
    const u32 middle = read(8);
    remaining_ = (high << 16) | (middle << 8) | read(8);
    if (remaining_ == 0) {
        return bad_lzx("a block has no bytes");
    }
    if (block_type_ == kUncompressed) {
        // 1 to 16 bits of padding align the bit stream on 16 bits; then the bytes start.
        if (bits_ % 16 == 0) {
            fill();
            drop(16);
        } else {
            drop(bits_ % 16);
        }
        ip_ -= bits_ / 8;
        buf_ = 0;
        bits_ = 0;
        if (ip_ + 12 > in_.size()) {
            return bad_lzx("an uncompressed block ends early");
        }
        for (usize k = 0; k < 3; ++k) {
            const u8* p = &in_[ip_ + 4 * k];
            r_[k] = static_cast<u32>(p[0]) | (static_cast<u32>(p[1]) << 8) | (static_cast<u32>(p[2]) << 16) |
                    (static_cast<u32>(p[3]) << 24);
        }
        ip_ += 12;
        odd_ = (remaining_ & 1U) != 0;
        return {};
    }
    if (block_type_ != kVerbatim && block_type_ != kAligned) {
        return bad_lzx("a block has an unknown type");
    }
    if (block_type_ == kAligned) {
        std::array<u8, kAlignedTree> lengths{};
        for (u8& l : lengths) {
            l = static_cast<u8>(read(3));
        }
        if (!aligned_.build(lengths, 7)) {
            return bad_lzx("the aligned offset tree has too many codes");
        }
    }
    if (auto ok = read_lengths(main_lengths_, 0, 256); !ok) {
        return ok;
    }
    if (auto ok = read_lengths(main_lengths_, 256, main_elements_); !ok) {
        return ok;
    }
    if (!main_.build(main_lengths_, 11)) {
        return bad_lzx("the main tree has too many codes");
    }
    if (auto ok = read_lengths(length_lengths_, 0, kLengthTree); !ok) {
        return ok;
    }
    if (!length_.build(length_lengths_, 9)) {
        return bad_lzx("the length tree has too many codes");
    }
    return {};
}

/// Decodes main tree elements: a literal, or a match with its length (2.6.4) and its offset (2.6.1 to 2.6.3), as in
/// the decoding of 2.7. With an aligned offset block, a footer of 3 bits or more ends in aligned offset bits (2.6.3).
/// The last match can go past the end of the frame: its last bytes are the first bytes of the next frame. The window
/// buffer has room for a frame and such a match also when the LZX window is 32 KB.
Result<void> LzxDecoder::decode_tokens(u64 frame_end) {
    const usize size = window_.size();
    u8* const window = window_.data();
    while (remaining_ > 0 && pos_ < frame_end) {
        const u32 element = symbol(main_);
        if (element == LzxHuffman::kBad) {
            return bad_lzx("a code is not in the main tree");
        }
        if (element < 256) {
            window[pos_ & mask_] = static_cast<u8>(element);
            ++pos_;
            --remaining_;
            continue;
        }
        const u32 header = (element - 256) & 7U;
        const u32 slot = (element - 256) >> 3;
        u32 length = header + 2;
        if (header == 7) {
            const u32 footer = symbol(length_);
            if (footer == LzxHuffman::kBad) {
                return bad_lzx("a code is not in the length tree");
            }
            length = footer + 9;
        }
        u32 offset = 0;
        if (slot == 0) {
            offset = r_[0];
        } else if (slot == 1) {
            offset = r_[1];
            std::swap(r_[0], r_[1]);
        } else if (slot == 2) {
            offset = r_[2];
            std::swap(r_[0], r_[2]);
        } else {
            const unsigned bits = footer_[slot];
            u32 footer = 0;
            if (block_type_ == kAligned && bits >= 3) {
                footer = read(bits - 3) << 3;
                const u32 aligned = symbol(aligned_);
                if (aligned == LzxHuffman::kBad) {
                    return bad_lzx("a code is not in the aligned offset tree");
                }
                footer += aligned;
            } else {
                footer = read(bits);
            }
            offset = base_[slot] + footer - 2;
            r_[2] = r_[1];
            r_[1] = r_[0];
            r_[0] = offset;
        }
        if (length > remaining_) {
            return bad_lzx("a match goes past the end of its block");
        }
        if (offset == 0 || offset > (u32{1} << window_bits_) - 3) {
            return bad_lzx("a match has an offset outside the window");
        }
        if (offset > pos_ - valid_from_) {
            needs_earlier_ = true;
            return bad_lzx("a match points before the start of the data");
        }
        const usize to = static_cast<usize>(pos_ & mask_);
        const usize from = static_cast<usize>((pos_ - offset) & mask_);
        if (to + length <= size && from + length <= size && offset >= length) {
            std::memcpy(window + to, window + from, length);
        } else {
            for (u32 k = 0; k < length; ++k) {
                window[(to + k) & mask_] = window[(from + k) & mask_];
            }
        }
        pos_ += length;
        remaining_ -= length;
    }
    return {};
}

/// Copies bytes of the block from the input into the window. At the end of the block, an odd size has a pad byte.
Result<void> LzxDecoder::copy_stored(u64 frame_end) {
    const u64 n = std::min<u64>(remaining_, frame_end - pos_);
    if (ip_ + n > in_.size()) {
        return bad_lzx("an uncompressed block ends early");
    }
    for (u64 k = 0; k < n; ++k) {
        window_[static_cast<usize>((pos_ + k) & mask_)] = in_[ip_ + static_cast<usize>(k)];
    }
    ip_ += static_cast<usize>(n);
    pos_ += n;
    remaining_ -= static_cast<u32>(n);
    if (remaining_ == 0 && odd_) {
        ++ip_;
        odd_ = false;
    }
    return {};
}

/// Finds each E8 byte in the first bytes of the frame (not in its last 10 bytes), and changes the 4 bytes after it
/// from an absolute target back to a relative displacement. The position is counted from the reset point.
void LzxDecoder::undo_e8(std::span<u8> out, u64 frame_offset) const noexcept {
    if (frame_offset >= 0x40000000 || out.size() <= 10) {
        return;
    }
    const s64 file_size = e8_size_;
    for (usize i = 0; i + 10 < out.size(); ++i) {
        if (out[i] != 0xE8) {
            continue;
        }
        const s64 current = static_cast<s64>(frame_offset + i);
        u8* p = &out[i + 1];
        const s64 value = static_cast<s32>(static_cast<u32>(p[0]) | (static_cast<u32>(p[1]) << 8) |
                                           (static_cast<u32>(p[2]) << 16) | (static_cast<u32>(p[3]) << 24));
        if (value >= -current && value < file_size) {
            const s64 displacement = value >= 0 ? value - current : value + file_size;
            const u32 d = static_cast<u32>(displacement);
            p[0] = static_cast<u8>(d);
            p[1] = static_cast<u8>(d >> 8);
            p[2] = static_cast<u8>(d >> 16);
            p[3] = static_cast<u8>(d >> 24);
        }
        i += 4;
    }
}

/// Reads the E8 header at a reset point (2.2.2), then reads blocks until the frame is full, copies the frame from the
/// window, undoes the E8 translation and aligns the bit stream on 16 bits for the next frame (2.2.1).
Result<void> LzxDecoder::frame(std::span<u8> out) {
    needs_earlier_ = false;
    if (out.empty() || out.size() > kLzxFrame) {
        return fail(ErrorCode::invalid_argument, "An LZX frame has 1 to 32768 bytes");
    }
    const u64 start = frame_pos_;
    const u64 frame_end = frame_pos_ + out.size();
    if (!header_) {
        header_ = true;
        e8_ = read(1) != 0;
        if (e8_) {
            const u32 high = read(16);
            e8_size_ = (high << 16) | read(16);
        }
    }
    while (pos_ < frame_end) {
        if (remaining_ == 0) {
            if (auto ok = read_block(); !ok) {
                return ok;
            }
        }
        auto ok = block_type_ == kUncompressed ? copy_stored(frame_end) : decode_tokens(frame_end);
        if (!ok) {
            return ok;
        }
        if (block_type_ != kUncompressed && used_bytes() > in_.size()) {
            return bad_lzx("the compressed data ends early");
        }
    }
    const usize at = static_cast<usize>(start & mask_);
    const usize first = std::min(out.size(), window_.size() - at);
    std::memcpy(out.data(), window_.data() + at, first);
    std::memcpy(out.data() + first, window_.data(), out.size() - first);
    frame_pos_ = frame_end;
    if (e8_) {
        undo_e8(out, start - reset_at_);
    }
    if (bits_ % 16 != 0) {
        drop(bits_ % 16);
    }
    if (used_bytes() > in_.size()) {
        return bad_lzx("the compressed data ends early");
    }
    return {};
}

}  // namespace dc::fs::detail
