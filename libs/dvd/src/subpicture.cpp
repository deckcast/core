// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dvd/subpicture.hpp>

#include "bytes.hpp"

#include <algorithm>
#include <cstring>

namespace dc::dvd {
namespace {

/// Collects 4-bit groups into bytes, high nibble first.
class NibbleWriter {
public:
    /// Adds one nibble.
    void nibble(u8 n) {
        if (half_) {
            out_.back() = static_cast<u8>(out_.back() | (n & 0x0f));
        } else {
            out_.push_back(static_cast<u8>(n << 4));
        }
        half_ = !half_;
    }
    /// Adds a value of a number of nibbles, high nibble first.
    void value(u32 v, int nibbles) {
        for (int i = nibbles - 1; i >= 0; --i) {
            nibble(static_cast<u8>(v >> (4 * i)));
        }
    }
    /// Ends the line on a byte boundary with a zero nibble when needed.
    void align() {
        if (half_) {
            nibble(0);
        }
    }
    /// Gives the bytes.
    std::vector<u8> take() { return std::move(out_); }

private:
    std::vector<u8> out_;
    bool half_{false};
};

/// Writes one run of 1 to 255 pixels in the shortest code: 4, 8, 12 or 16 bits.
void put_run(NibbleWriter& w, u32 n, u8 code) {
    const u32 c = code & 3U;
    if (n < 4) {
        w.value((n << 2) | c, 1);
    } else if (n < 16) {
        w.value((n << 2) | c, 2);
    } else if (n < 64) {
        w.value((n << 2) | c, 3);
    } else {
        w.value((n << 2) | c, 4);
    }
}

/// The size of a pack header.
constexpr usize kPackHeader = 14;

/// Writes an MPEG-2 pack header with the SCR (no extension) and the mux rate.
void put_pack_header(u8* p, s64 scr, u32 mux_rate) {
    const u64 v = static_cast<u64>(scr) & 0x1ffffffffULL;
    p[0] = 0x00;
    p[1] = 0x00;
    p[2] = 0x01;
    p[3] = 0xba;
    p[4] = static_cast<u8>(0x44 | ((v >> 27) & 0x38) | ((v >> 28) & 0x03));
    p[5] = static_cast<u8>(v >> 20);
    p[6] = static_cast<u8>(((v >> 12) & 0xf8) | 0x04 | ((v >> 13) & 0x03));
    p[7] = static_cast<u8>(v >> 5);
    p[8] = static_cast<u8>(((v << 3) & 0xf8) | 0x04);
    p[9] = 0x01;
    p[10] = static_cast<u8>(mux_rate >> 14);
    p[11] = static_cast<u8>(mux_rate >> 6);
    p[12] = static_cast<u8>(((mux_rate << 2) & 0xfc) | 0x03);
    p[13] = 0xf8;
}

}  // namespace

/// Fills the rectangle after it is cut to the image.
void SubpictureImage::fill(u32 left, u32 top, u32 right, u32 bottom, u8 code) noexcept {
    right = std::min(right, width);
    bottom = std::min(bottom, height);
    for (u32 y = top; y < bottom; ++y) {
        for (u32 x = left; x < right; ++x) {
            codes[static_cast<usize>(y) * width + x] = code;
        }
    }
}

/// Fills the four edges of the rectangle.
void SubpictureImage::frame(u32 left, u32 top, u32 right, u32 bottom, u32 thickness, u8 code) noexcept {
    if (right <= left || bottom <= top) {
        return;
    }
    const u32 t = std::min({thickness, (right - left) / 2, (bottom - top) / 2});
    fill(left, top, right, top + t, code);
    fill(left, bottom - t, right, bottom, code);
    fill(left, top, left + t, bottom, code);
    fill(right - t, top, right, bottom, code);
}

/// Finds the runs of equal codes. A run is cut into pieces of at most 255 pixels; the last run uses the code that
/// fills the rest of the line (16 bits with a count of 0).
std::vector<u8> encode_subpicture_line(const u8* codes, u32 width) {
    NibbleWriter w;
    u32 x = 0;
    while (x < width) {
        const u8 code = codes[x];
        u32 end = x + 1;
        while (end < width && codes[end] == code) {
            ++end;
        }
        if (end == width) {
            w.value(code & 3U, 4);  // Count 0: to the end of the line.
            break;
        }
        u32 n = end - x;
        while (n > 0) {
            const u32 part = std::min<u32>(n, 255);
            put_run(w, part, code);
            n -= part;
        }
        x = end;
    }
    w.align();
    return w.take();
}

/// Lays out the header, the top field (even rows), the bottom field (odd rows) and one control sequence.
std::vector<u8> encode_subpicture(const SubpictureImage& image, const SubpictureColors& colors, bool forced) {
    std::vector<u8> unit(4, 0);
    const u32 top_offset = static_cast<u32>(unit.size());
    for (u32 y = 0; y < image.height; y += 2) {
        const auto line = encode_subpicture_line(&image.codes[static_cast<usize>(y) * image.width], image.width);
        unit.insert(unit.end(), line.begin(), line.end());
    }
    const u32 bottom_offset = static_cast<u32>(unit.size());
    for (u32 y = 1; y < image.height; y += 2) {
        const auto line = encode_subpicture_line(&image.codes[static_cast<usize>(y) * image.width], image.width);
        unit.insert(unit.end(), line.begin(), line.end());
    }
    if (unit.size() % 2 != 0) {
        unit.push_back(0);
    }
    const u32 control = static_cast<u32>(unit.size());
    detail::append16(unit, 0);        // Start at once.
    detail::append16(unit, control);  // The last sequence points to itself.
    unit.push_back(forced ? 0x00 : 0x01);
    unit.push_back(0x03);
    unit.push_back(static_cast<u8>((colors.color[3] << 4) | (colors.color[2] & 0x0f)));
    unit.push_back(static_cast<u8>((colors.color[1] << 4) | (colors.color[0] & 0x0f)));
    unit.push_back(0x04);
    unit.push_back(static_cast<u8>((colors.contrast[3] << 4) | (colors.contrast[2] & 0x0f)));
    unit.push_back(static_cast<u8>((colors.contrast[1] << 4) | (colors.contrast[0] & 0x0f)));
    const u32 ex = image.width - 1;
    const u32 ey = image.height - 1;
    unit.push_back(0x05);
    unit.push_back(0x00);
    unit.push_back(static_cast<u8>(ex >> 8));
    unit.push_back(static_cast<u8>(ex));
    unit.push_back(0x00);
    unit.push_back(static_cast<u8>(ey >> 8));
    unit.push_back(static_cast<u8>(ey));
    unit.push_back(0x06);
    detail::append16(unit, top_offset);
    detail::append16(unit, bottom_offset);
    unit.push_back(0xff);
    if (unit.size() % 2 != 0) {
        unit.push_back(0xff);
    }
    detail::put16(unit.data(), static_cast<u32>(unit.size()));
    detail::put16(unit.data() + 2, control);
    return unit;
}

/// Splits the unit into PES packets of private stream 1, one in each pack. The last pack is filled with a padding
/// packet, or with stuffing bytes in the PES header when less than 6 bytes are left.
std::vector<std::array<u8, 2048>> subpicture_packs(const std::vector<u8>& unit, s64 pts, s64 scr, u32 mux_rate,
                                                   u8 stream) {
    std::vector<std::array<u8, 2048>> packs;
    usize done = 0;
    while (done < unit.size() || packs.empty()) {
        std::array<u8, 2048> pack{};
        put_pack_header(pack.data(), scr, mux_rate);
        const bool first = packs.empty();
        const usize header = 9 + (first ? 5 : 0);  // 00 00 01 BD, length, flags, header length, PTS.
        const usize room = pack.size() - kPackHeader - header - 1;
        const usize take = std::min(room, unit.size() - done);
        usize left = room - take;
        const usize stuffing = left < 6 ? left : 0;
        left -= stuffing;
        u8* p = pack.data() + kPackHeader;
        p[0] = 0x00;
        p[1] = 0x00;
        p[2] = 0x01;
        p[3] = 0xbd;
        detail::put16(p + 4, static_cast<u32>(header - 6 + stuffing + 1 + take));
        p[6] = 0x81;
        p[7] = first ? 0x80 : 0x00;
        p[8] = static_cast<u8>((first ? 5 : 0) + stuffing);
        usize at = 9;
        if (first) {
            detail::put_pts(p + at, pts);
            at += 5;
        }
        std::memset(p + at, 0xff, stuffing);
        at += stuffing;
        p[at++] = static_cast<u8>(0x20 + (stream & 0x1f));
        std::memcpy(p + at, unit.data() + done, take);
        at += take;
        done += take;
        if (left > 0) {
            p[at] = 0x00;
            p[at + 1] = 0x00;
            p[at + 2] = 0x01;
            p[at + 3] = 0xbe;
            detail::put16(p + at + 4, static_cast<u32>(left - 6));
            std::memset(p + at + 6, 0xff, left - 6);
        }
        packs.push_back(pack);
    }
    return packs;
}

}  // namespace dc::dvd
