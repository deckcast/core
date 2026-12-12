// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/formats/cdi_image.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <numeric>

namespace dc::formats {

namespace {

/// The decoded difference of each DYUV code, modulo 256.
constexpr std::array<u8, 16> kSteps{0, 1, 4, 9, 16, 27, 44, 79, 128, 177, 212, 229, 240, 247, 252, 255};

/// Limits a value to 0 to 255.
inline u8 clamp8(double v) noexcept {
    return static_cast<u8>(std::clamp(std::lround(v), 0L, 255L));
}

/// Converts a studio-range level (16 = black, 235 = white) to full range.
inline u8 to_full(double v) noexcept {
    return clamp8((v - 16.0) * 255.0 / 219.0);
}

/// Gives the DYUV code from prev that comes nearest to target, without leaving 0 to 255.
inline u8 dyuv_code(s32 prev, s32 target, s32& decoded) noexcept {
    s32 best_err = 1 << 30;
    u8 best = 0;
    for (u8 c = 0; c < 16; ++c) {
        s32 delta = kSteps[c] < 128 ? kSteps[c] : kSteps[c] - 256;
        if (kSteps[c] == 128 && prev + 128 > 255) {
            delta = -128;
        }
        const s32 v = prev + delta;
        if (v < 0 || v > 255) {
            continue;
        }
        const s32 e = std::abs(v - target);
        if (e < best_err) {
            best_err = e;
            best = c;
            decoded = v;
        }
    }
    return best;
}

/// Delta-codes one component line; gives the codes and the start value.
u8 dyuv_line(std::span<const s32> values, std::span<u8> codes) noexcept {
    const s32 start = values.empty() ? 0 : values[0];
    s32 prev = start;
    for (usize i = 0; i < values.size(); ++i) {
        s32 decoded = prev;
        codes[i] = dyuv_code(prev, values[i], decoded);
        prev = decoded;
    }
    return static_cast<u8>(start);
}

/// Gives an error for a picture that is not valid.
Error bad_image(const char* message) {
    return fail(ErrorCode::invalid_argument, message);
}

/// Writes one line of run-length codes. code(i) gives the byte of item i (a pixel or a pair).
void rl_line(std::vector<u8>& out, std::span<const u8> items) {
    const usize n = items.size();
    usize i = 0;
    while (i < n) {
        const u8 c = items[i];
        usize run = 1;
        while (i + run < n && items[i + run] == c) {
            ++run;
        }
        if (i + run == n) {
            out.push_back(static_cast<u8>(0x80 | c));
            out.push_back(0);
            return;
        }
        usize left = run;
        while (left > 0) {
            if (left == 1) {
                out.push_back(c);
                left = 0;
                continue;
            }
            usize m = std::min<usize>(left, 255);
            if (left - m == 1) {
                m = 254;
            }
            out.push_back(static_cast<u8>(0x80 | c));
            out.push_back(static_cast<u8>(m));
            left -= m;
        }
        i += run;
    }
}

/// Reads one line of run-length codes into items; gives the bytes used, or 0 on bad data.
usize rl_read_line(std::span<const u8> data, usize at, std::span<u8> items) noexcept {
    usize i = 0;
    const usize start = at;
    while (i < items.size()) {
        if (at >= data.size()) {
            return 0;
        }
        const u8 b = data[at++];
        if ((b & 0x80) == 0) {
            items[i++] = b;
            continue;
        }
        if (at >= data.size()) {
            return 0;
        }
        const u8 len = data[at++];
        const u8 c = static_cast<u8>(b & 0x7F);
        if (len == 0) {
            std::fill(items.begin() + static_cast<ssize>(i), items.end(), c);
            return at - start;
        }
        if (len == 1 || i + len > items.size()) {
            return 0;
        }
        std::fill_n(items.begin() + static_cast<ssize>(i), len, c);
        i += len;
    }
    return 0;  // A line must end with a zero-length run.
}

}  // namespace

/// Converts to studio-range YUV, filters U and V for the pixel pairs, and delta-codes each line.
Result<CdiDyuvImage> encode_dyuv(std::span<const u8> rgb, u32 width, u32 height) {
    if (width == 0 || (width % 2) != 0 || rgb.size() < static_cast<usize>(width) * height * 3) {
        return bad_image("A DYUV picture needs an even width and 3 bytes per pixel.");
    }
    CdiDyuvImage img;
    img.width = width;
    img.height = height;
    img.pixels.resize(static_cast<usize>(width) * height);
    img.starts.resize(height);
    std::vector<s32> y(width);
    std::vector<double> uf(width);
    std::vector<double> vf(width);
    std::vector<s32> u(width / 2);
    std::vector<s32> v(width / 2);
    std::vector<u8> yc(width);
    std::vector<u8> uc(width / 2);
    std::vector<u8> vc(width / 2);
    for (u32 line = 0; line < height; ++line) {
        const u8* row = rgb.data() + static_cast<usize>(line) * width * 3;
        for (u32 x = 0; x < width; ++x) {
            const double r = row[x * 3] / 255.0;
            const double g = row[x * 3 + 1] / 255.0;
            const double b = row[x * 3 + 2] / 255.0;
            y[x] = clamp8(65.5 * r + 128.5 * g + 25.0 * b + 16.0);
            uf[x] = -37.8 * r - 74.2 * g + 112.0 * b + 128.0;
            vf[x] = 112.0 * r - 93.8 * g - 18.2 * b + 128.0;
        }
        for (u32 p = 0; p < width / 2; ++p) {
            const u32 x = 2 * p;
            const u32 xl = x == 0 ? 0 : x - 1;
            const u32 xr = std::min(x + 1, width - 1);
            u[p] = clamp8((uf[xl] + 2 * uf[x] + uf[xr]) / 4.0);
            v[p] = clamp8((vf[xl] + 2 * vf[x] + vf[xr]) / 4.0);
        }
        auto& s = img.starts[line];
        s[0] = dyuv_line(y, yc);
        s[1] = dyuv_line(u, uc);
        s[2] = dyuv_line(v, vc);
        u8* out = img.pixels.data() + static_cast<usize>(line) * width;
        for (u32 p = 0; p < width / 2; ++p) {
            out[2 * p] = static_cast<u8>((uc[p] << 4) | yc[2 * p]);
            out[2 * p + 1] = static_cast<u8>((vc[p] << 4) | yc[2 * p + 1]);
        }
    }
    return img;
}

/// Adds the decoded differences to the start values, interpolates U and V, and converts to RGB.
std::vector<u8> decode_dyuv(const CdiDyuvImage& image) {
    const u32 w = image.width;
    const u32 h = std::min<u32>(image.height, static_cast<u32>(image.starts.size()));
    std::vector<u8> rgb(static_cast<usize>(w) * image.height * 3, 0);
    if (image.pixels.size() < static_cast<usize>(w) * h) {
        return rgb;
    }
    std::vector<u8> y(w);
    std::vector<u8> u(w / 2);
    std::vector<u8> v(w / 2);
    for (u32 line = 0; line < h; ++line) {
        const u8* in = image.pixels.data() + static_cast<usize>(line) * w;
        u8 yy = image.starts[line][0];
        u8 uu = image.starts[line][1];
        u8 vv = image.starts[line][2];
        for (u32 p = 0; p < w / 2; ++p) {
            uu = static_cast<u8>(uu + kSteps[in[2 * p] >> 4]);
            vv = static_cast<u8>(vv + kSteps[in[2 * p + 1] >> 4]);
            yy = static_cast<u8>(yy + kSteps[in[2 * p] & 15]);
            y[2 * p] = yy;
            yy = static_cast<u8>(yy + kSteps[in[2 * p + 1] & 15]);
            y[2 * p + 1] = yy;
            u[p] = uu;
            v[p] = vv;
        }
        u8* out = rgb.data() + static_cast<usize>(line) * w * 3;
        for (u32 x = 0; x < w; ++x) {
            const u32 p = x / 2;
            const u32 q = std::min(p + 1, w / 2 - 1);
            const double uc = (x % 2) == 0 ? u[p] : (u[p] + u[q]) / 2.0;
            const double vc = (x % 2) == 0 ? v[p] : (v[p] + v[q]) / 2.0;
            const double b = y[x] + 1.733 * (uc - 128.0);
            const double r = y[x] + 1.371 * (vc - 128.0);
            const double g = (y[x] - 0.299 * r - 0.114 * b) / 0.587;
            out[x * 3] = to_full(r);
            out[x * 3 + 1] = to_full(g);
            out[x * 3 + 2] = to_full(b);
        }
    }
    return rgb;
}

/// Splits the box with the widest colour range at its median until there are count boxes.
std::vector<Rgb8> make_palette(std::span<const u8> rgb, u32 count) {
    const usize pixels = rgb.size() / 3;
    if (pixels == 0 || count == 0) {
        return {};
    }
    const usize stride = std::max<usize>(1, pixels / 65'536);
    std::vector<std::array<u8, 3>> px;
    for (usize i = 0; i < pixels; i += stride) {
        px.push_back({rgb[i * 3], rgb[i * 3 + 1], rgb[i * 3 + 2]});
    }
    struct Box {
        usize first;
        usize last;
    };
    std::vector<Box> boxes{{0, px.size()}};
    auto range_of = [&](const Box& b, usize& axis) {
        std::array<u8, 3> lo{255, 255, 255};
        std::array<u8, 3> hi{0, 0, 0};
        for (usize i = b.first; i < b.last; ++i) {
            for (usize c = 0; c < 3; ++c) {
                lo[c] = std::min(lo[c], px[i][c]);
                hi[c] = std::max(hi[c], px[i][c]);
            }
        }
        int best = -1;
        axis = 0;
        for (usize c = 0; c < 3; ++c) {
            if (hi[c] - lo[c] > best) {
                best = static_cast<int>(hi[c] - lo[c]);
                axis = c;
            }
        }
        return best;
    };
    while (boxes.size() < count) {
        int best_range = 0;
        usize best_box = boxes.size();
        usize best_axis = 0;
        for (usize k = 0; k < boxes.size(); ++k) {
            if (boxes[k].last - boxes[k].first < 2) {
                continue;
            }
            usize axis = 0;
            const int r = range_of(boxes[k], axis);
            if (r > best_range) {
                best_range = r;
                best_box = k;
                best_axis = axis;
            }
        }
        if (best_box == boxes.size()) {
            break;
        }
        Box b = boxes[best_box];
        const usize mid = b.first + (b.last - b.first) / 2;
        std::nth_element(px.begin() + static_cast<ssize>(b.first), px.begin() + static_cast<ssize>(mid),
                         px.begin() + static_cast<ssize>(b.last),
                         [best_axis](const auto& l, const auto& r) { return l[best_axis] < r[best_axis]; });
        boxes[best_box] = {b.first, mid};
        boxes.push_back({mid, b.last});
    }
    std::vector<Rgb8> pal;
    for (const auto& b : boxes) {
        std::array<u64, 3> sum{};
        for (usize i = b.first; i < b.last; ++i) {
            for (usize c = 0; c < 3; ++c) {
                sum[c] += px[i][c];
            }
        }
        const u64 n = b.last - b.first;
        pal.push_back(Rgb8{static_cast<u8>((sum[0] + n / 2) / n), static_cast<u8>((sum[1] + n / 2) / n),
                           static_cast<u8>((sum[2] + n / 2) / n)});
    }
    return pal;
}

/// Finds the nearest colour by the sum of squared differences.
std::vector<u8> map_to_palette(std::span<const u8> rgb, std::span<const Rgb8> palette) {
    const usize pixels = rgb.size() / 3;
    std::vector<u8> out(pixels, 0);
    for (usize i = 0; i < pixels; ++i) {
        s32 best = 1 << 30;
        for (usize k = 0; k < palette.size() && k < 256; ++k) {
            const s32 dr = rgb[i * 3] - palette[k].r;
            const s32 dg = rgb[i * 3 + 1] - palette[k].g;
            const s32 db = rgb[i * 3 + 2] - palette[k].b;
            const s32 d = dr * dr + dg * dg + db * db;
            if (d < best) {
                best = d;
                out[i] = static_cast<u8>(k);
            }
        }
    }
    return out;
}

/// Gives the size of the colour table of each coding.
u32 cdi_clut_colours(CdiClutCoding coding) noexcept {
    switch (coding) {
        case CdiClutCoding::clut4: return 16;
        case CdiClutCoding::clut8: return 256;
        case CdiClutCoding::rl3: return 8;
        case CdiClutCoding::clut7:
        case CdiClutCoding::rl7: break;
    }
    return 128;
}

/// Packs the indexes; the run-length codings make runs and end each line with a zero-length run.
Result<std::vector<u8>> encode_clut(std::span<const u8> indexes, u32 width, u32 height, CdiClutCoding coding) {
    const usize n = static_cast<usize>(width) * height;
    if (width < 2 || indexes.size() < n) {
        return bad_image("The picture has fewer indexes than its size.");
    }
    const bool pairs = coding == CdiClutCoding::clut4 || coding == CdiClutCoding::rl3;
    if (pairs && (width % 2) != 0) {
        return bad_image("CLUT4 and RL3 pictures need an even width.");
    }
    if (pairs && coding == CdiClutCoding::rl3 && width < 4) {
        return bad_image("An RL3 line needs at least two pixel pairs.");
    }
    const u32 limit = cdi_clut_colours(coding);
    for (usize i = 0; i < n; ++i) {
        if (indexes[i] >= limit) {
            return bad_image("An index is too large for the coding.");
        }
    }
    std::vector<u8> out;
    switch (coding) {
        case CdiClutCoding::clut8:
        case CdiClutCoding::clut7: out.assign(indexes.begin(), indexes.begin() + static_cast<ssize>(n)); return out;
        case CdiClutCoding::clut4:
            out.reserve(n / 2);
            for (usize i = 0; i < n; i += 2) {
                out.push_back(static_cast<u8>((indexes[i] << 4) | indexes[i + 1]));
            }
            return out;
        case CdiClutCoding::rl7:
        case CdiClutCoding::rl3: break;
    }
    std::vector<u8> items;
    for (u32 line = 0; line < height; ++line) {
        const u8* row = indexes.data() + static_cast<usize>(line) * width;
        items.clear();
        if (coding == CdiClutCoding::rl7) {
            items.assign(row, row + width);
        } else {
            for (u32 p = 0; p < width / 2; ++p) {
                items.push_back(static_cast<u8>((row[2 * p] << 4) | row[2 * p + 1]));
            }
        }
        if (items[items.size() - 1] != items[items.size() - 2]) {
            items.back() = items[items.size() - 2];
        }
        rl_line(out, items);
    }
    return out;
}

/// Unpacks the indexes; the run-length codings check that each line ends with a zero-length run.
Result<std::vector<u8>> decode_clut(std::span<const u8> data, u32 width, u32 height, CdiClutCoding coding) {
    const usize n = static_cast<usize>(width) * height;
    std::vector<u8> out(n, 0);
    switch (coding) {
        case CdiClutCoding::clut8:
        case CdiClutCoding::clut7:
            if (data.size() < n) {
                return fail(ErrorCode::parse, "The CLUT picture is too short.");
            }
            std::copy_n(data.begin(), n, out.begin());
            return out;
        case CdiClutCoding::clut4:
            if (data.size() < n / 2) {
                return fail(ErrorCode::parse, "The CLUT4 picture is too short.");
            }
            for (usize i = 0; i + 1 < n; i += 2) {
                out[i] = static_cast<u8>(data[i / 2] >> 4);
                out[i + 1] = static_cast<u8>(data[i / 2] & 15);
            }
            return out;
        case CdiClutCoding::rl7:
        case CdiClutCoding::rl3: break;
    }
    const bool rl3 = coding == CdiClutCoding::rl3;
    std::vector<u8> items(rl3 ? width / 2 : width);
    usize at = 0;
    for (u32 line = 0; line < height; ++line) {
        const usize used = rl_read_line(data, at, items);
        if (used == 0) {
            return fail(ErrorCode::parse, "A run-length line is not valid.");
        }
        at += used;
        u8* row = out.data() + static_cast<usize>(line) * width;
        if (rl3) {
            for (u32 p = 0; p < width / 2; ++p) {
                row[2 * p] = static_cast<u8>((items[p] >> 4) & 7);
                row[2 * p + 1] = static_cast<u8>(items[p] & 7);
            }
        } else {
            std::copy(items.begin(), items.end(), row);
        }
    }
    return out;
}

/// Converts each component to a 5-bit studio level (2 = black) and splits each pixel into two bytes.
std::vector<u8> encode_rgb555(std::span<const u8> rgb, u32 width, u32 height) {
    const usize n = static_cast<usize>(width) * height;
    std::vector<u8> out(n * 2, 0);
    auto five = [](u8 c) { return static_cast<u32>(clamp8((16.0 + c * 219.0 / 255.0) / 8.0)); };
    for (usize i = 0; i < n && i * 3 + 2 < rgb.size(); ++i) {
        const u32 r = five(rgb[i * 3]);
        const u32 g = five(rgb[i * 3 + 1]);
        const u32 b = five(rgb[i * 3 + 2]);
        out[i] = static_cast<u8>((r << 2) | (g >> 3));
        out[n + i] = static_cast<u8>(((g & 7) << 5) | b);
    }
    return out;
}

/// Joins the two bytes of each pixel and converts the 5-bit studio levels to full range.
std::vector<u8> decode_rgb555(std::span<const u8> data, u32 width, u32 height) {
    const usize n = static_cast<usize>(width) * height;
    std::vector<u8> out(n * 3, 0);
    if (data.size() < n * 2) {
        return out;
    }
    for (usize i = 0; i < n; ++i) {
        const u32 hi = data[i];
        const u32 lo = data[n + i];
        const u32 r = (hi >> 2) & 31;
        const u32 g = ((hi & 3) << 3) | (lo >> 5);
        const u32 b = lo & 31;
        out[i * 3] = to_full(r * 8.0);
        out[i * 3 + 1] = to_full(g * 8.0);
        out[i * 3 + 2] = to_full(b * 8.0);
    }
    return out;
}

}  // namespace dc::formats
