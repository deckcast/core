// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/ui/image.hpp>

#include <deckcast/base/types.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>

#include "image_scale.hpp"

#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wsign-conversion"
#pragma GCC diagnostic ignored "-Wshadow"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wdouble-promotion"
#elif defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#include <stb_image.h>
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#define STBI_WRITE_NO_STDIO
#include <stb_image_write.h>
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#elif defined(_MSC_VER)
#pragma warning(pop)
#endif

namespace dc::ui {

namespace {

/// Appends the bytes that stb_image_write gives to a vector. stb callback.
void append_to_vector(void* context, void* data, int size) {
    auto* out = static_cast<std::vector<unsigned char>*>(context);
    const auto* bytes = static_cast<const unsigned char*>(data);
    out->insert(out->end(), bytes, bytes + size);
}

/// Frees the pixels that stb_image gives, when the owner goes out of scope.
struct StbPixels {
    unsigned char* data{nullptr};

    /// Frees the pixels.
    ~StbPixels() { stbi_image_free(data); }
};

/// Gives the bytes of the data as the unsigned chars that stb_image reads.
const unsigned char* stb_bytes(std::span<const std::byte> data) noexcept {
    return reinterpret_cast<const unsigned char*>(data.data());
}

/// Gives a name for an error message: the MIME type when the caller gave one, else "The data".
std::string data_name(std::string_view mime_type) {
    return mime_type.empty() ? std::string("The data") : "The " + std::string(mime_type) + " data";
}

/// Gives the source position and weight of each tap of one output pixel, for one axis.
/// The taps of all output pixels go into one list; first and count give the part of each pixel.
struct Taps {
    std::vector<int> first;   ///< The index of the first tap of each output pixel, in index and weight.
    std::vector<int> count;   ///< The number of taps of each output pixel.
    std::vector<int> index;   ///< The source pixel of each tap.
    std::vector<f32> weight;  ///< The weight of each tap. The weights of one output pixel add up to 1.
};

/// Calculates the taps that scale the source span [start, start + length) of an axis of size source_size to out pixels.
Taps make_taps(int source_size, f32 start, f32 length, int out, ImageSampling sampling) {
    Taps t;
    t.first.resize(static_cast<usize>(out));
    t.count.resize(static_cast<usize>(out));
    const f32 step = length / static_cast<f32>(out);
    const int last = source_size - 1;
    /// Adds one tap at a source index, clamped into the image.
    const auto push = [&](int k, f32 w) {
        t.index.push_back(std::clamp(k, 0, last));
        t.weight.push_back(w);
    };
    for (int i = 0; i < out; ++i) {
        const auto ui = static_cast<usize>(i);
        t.first[ui] = static_cast<int>(t.index.size());
        const f32 fi = static_cast<f32>(i);
        if (sampling == ImageSampling::nearest) {
            push(static_cast<int>(std::floor(start + (fi + 0.5f) * step)), 1.0f);
        } else if (step > 1.0f) {
            // Smaller: the average of the source area under the output pixel, with part weights at the edges.
            const f32 a = start + fi * step;
            const f32 b = a + step;
            f32 sum = 0;
            for (int k = static_cast<int>(std::floor(a)); static_cast<f32>(k) < b; ++k) {
                const f32 w = std::min(b, static_cast<f32>(k + 1)) - std::max(a, static_cast<f32>(k));
                if (w > 0) {
                    push(k, w);
                    sum += w;
                }
            }
            for (usize j = static_cast<usize>(t.first[ui]); j < t.weight.size(); ++j) {
                t.weight[j] /= sum;
            }
        } else {
            // Larger or the same size: a linear blend of the two nearest source pixels.
            const f32 u = start + (fi + 0.5f) * step - 0.5f;
            const f32 k = std::floor(u);
            const f32 f = u - k;
            push(static_cast<int>(k), 1.0f - f);
            if (f > 0) {
                push(static_cast<int>(k) + 1, f);
            }
        }
        t.count[ui] = static_cast<int>(t.index.size()) - t.first[ui];
    }
    return t;
}

/// Gives an image of half the size: each pixel is the mean of 2 × 2 pixels. An odd last column or row uses its own
/// pixels again. Only for opaque images, where the mean of straight colors is also the premultiplied mean.
Image halve(const Image& source) {
    Image out;
    out.width = (source.width + 1) / 2;
    out.height = (source.height + 1) / 2;
    out.pixels.resize(static_cast<usize>(out.width) * static_cast<usize>(out.height));
    const auto sw = static_cast<usize>(source.width);
    for (usize y = 0; y < static_cast<usize>(out.height); ++y) {
        const usize y0 = y * 2;
        const usize y1 = std::min(y0 + 1, static_cast<usize>(source.height) - 1);
        const auto* r0 = reinterpret_cast<const u8*>(source.pixels.data() + y0 * sw);
        const auto* r1 = reinterpret_cast<const u8*>(source.pixels.data() + y1 * sw);
        auto* dst = reinterpret_cast<u8*>(out.pixels.data() + y * static_cast<usize>(out.width));
        const usize pairs = sw / 2;
        for (usize p = 0; p < pairs; ++p) {
            const u8* a = r0 + p * 8;
            const u8* b = r1 + p * 8;
            for (usize c = 0; c < 4; ++c) {
                dst[p * 4 + c] = static_cast<u8>((static_cast<unsigned>(a[c]) + a[c + 4] + b[c] + b[c + 4] + 2u) / 4u);
            }
        }
        if (sw % 2 != 0) {
            const usize x = (sw - 1) * 4;
            for (usize c = 0; c < 4; ++c) {
                dst[pairs * 4 + c] = static_cast<u8>((static_cast<unsigned>(r0[x + c]) + r1[x + c] + 1u) / 2u);
            }
        }
    }
    return out;
}

/// Tells if all pixels of an image have full alpha.
bool opaque(const Image& image) noexcept {
    return std::all_of(image.pixels.begin(), image.pixels.end(), [](Color c) { return c.a == 255; });
}

}  // namespace

namespace detail {

namespace {

/// Scales an area of an image into premultiplied RGBA floats from 0 to 255, four for each pixel.
void scale_area(const Image& source, int width, int height, ImageSampling sampling, const ImageArea& area,
                std::vector<f32>& out) {
    out.assign(static_cast<usize>(width) * static_cast<usize>(height) * 4, 0.0f);
    const f32 ax = std::clamp(area.x, 0.0f, static_cast<f32>(source.width));
    const f32 ay = std::clamp(area.y, 0.0f, static_cast<f32>(source.height));
    const f32 aw = area.width > 0 ? std::min(area.width, static_cast<f32>(source.width) - ax)
                                  : static_cast<f32>(source.width) - ax;
    const f32 ah = area.height > 0 ? std::min(area.height, static_cast<f32>(source.height) - ay)
                                   : static_cast<f32>(source.height) - ay;
    if (aw <= 0 || ah <= 0) {
        return;
    }
    const Taps tx = make_taps(source.width, ax, aw, width, sampling);
    const Taps ty = make_taps(source.height, ay, ah, height, sampling);

    // The columns that the horizontal taps read. The vertical pass makes only those columns.
    int col_min = source.width;
    int col_max = -1;
    for (int k : tx.index) {
        col_min = std::min(col_min, k);
        col_max = std::max(col_max, k);
    }
    const auto cols = static_cast<usize>(col_max - col_min + 1);
    const auto out_w = static_cast<usize>(width);
    thread_local std::vector<f32> down;
    down.resize(cols * 4);

    for (usize y = 0; y < static_cast<usize>(height); ++y) {
        // Vertical pass: the premultiplied sum of the source rows under the output row, in one row of floats.
        std::fill(down.begin(), down.end(), 0.0f);
        f32* acc = down.data();
        const auto first = static_cast<usize>(ty.first[y]);
        const auto end = first + static_cast<usize>(ty.count[y]);
        for (usize j = first; j < end; ++j) {
            const f32 w = ty.weight[j];
            const f32 wk = w * (1.0f / 255.0f);
            const Color* src = source.pixels.data() +
                               static_cast<usize>(ty.index[j]) * static_cast<usize>(source.width) +
                               static_cast<usize>(col_min);
            for (usize x = 0; x < cols; ++x) {
                const Color c = src[x];
                const f32 a = static_cast<f32>(c.a);
                const f32 k = wk * a;
                acc[x * 4 + 0] += k * static_cast<f32>(c.r);
                acc[x * 4 + 1] += k * static_cast<f32>(c.g);
                acc[x * 4 + 2] += k * static_cast<f32>(c.b);
                acc[x * 4 + 3] += w * a;
            }
        }
        // Horizontal pass on the one row.
        f32* dst = out.data() + y * out_w * 4;
        for (usize i = 0; i < out_w; ++i) {
            f32 sum[4] = {0, 0, 0, 0};
            const auto tf = static_cast<usize>(tx.first[i]);
            const auto te = tf + static_cast<usize>(tx.count[i]);
            for (usize j = tf; j < te; ++j) {
                const f32* p = acc + static_cast<usize>(tx.index[j] - col_min) * 4;
                const f32 w = tx.weight[j];
                for (usize c = 0; c < 4; ++c) {
                    sum[c] += w * p[c];
                }
            }
            for (usize c = 0; c < 4; ++c) {
                dst[i * 4 + c] = sum[c];
            }
        }
    }
}

}  // namespace

/// Scales an area of an image into premultiplied RGBA floats. A smooth scale to less than half the size of an opaque
/// image first halves the image with fast integer means, which gives nearly the same result as the full area mean.
void scale_premultiplied(const Image& source, int width, int height, ImageSampling sampling, const ImageArea& area,
                         std::vector<f32>& out) {
    ImageArea a = area;
    if (a.width <= 0) {
        a.width = static_cast<f32>(source.width) - a.x;
    }
    if (a.height <= 0) {
        a.height = static_cast<f32>(source.height) - a.y;
    }
    /// Tells if the area is at least twice the output size on both axes.
    const auto large = [&a, width, height] {
        return a.width >= 2.0f * static_cast<f32>(width) && a.height >= 2.0f * static_cast<f32>(height);
    };
    if (sampling != ImageSampling::smooth || !large() || !opaque(source)) {
        scale_area(source, width, height, sampling, a, out);
        return;
    }
    Image small = halve(source);
    a = {a.x / 2, a.y / 2, a.width / 2, a.height / 2};
    while (large()) {
        small = halve(small);
        a = {a.x / 2, a.y / 2, a.width / 2, a.height / 2};
    }
    scale_area(small, width, height, sampling, a, out);
}

}  // namespace detail

/// Finds the format of image data from its first bytes.
ImageFormat sniff_image_format(std::span<const std::byte> data) noexcept {
    static constexpr std::array<unsigned char, 8> png_magic{0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    const unsigned char* b = stb_bytes(data);
    if (data.size() >= png_magic.size() && std::memcmp(b, png_magic.data(), png_magic.size()) == 0) {
        return ImageFormat::png;
    }
    if (data.size() >= 3 && b[0] == 0xFF && b[1] == 0xD8 && b[2] == 0xFF) {
        return ImageFormat::jpeg;
    }
    return ImageFormat::unknown;
}

/// Decodes JPEG or PNG data in memory into an RGBA image.
Result<Image> decode_image(std::span<const std::byte> data, std::string_view mime_type, const DecodeLimits& limits) {
    const ImageFormat format = sniff_image_format(data);
    if (format == ImageFormat::unknown) {
        return fail(ErrorCode::unsupported, data_name(mime_type) + " is not a JPEG or PNG image");
    }
    if (data.size() > static_cast<usize>(std::numeric_limits<int>::max())) {
        return fail(ErrorCode::invalid_argument, data_name(mime_type) + " is too large");
    }
    const auto size = static_cast<int>(data.size());
    const char* kind = format == ImageFormat::png ? "PNG" : "JPEG";
    int w = 0, h = 0, channels = 0;
    // Read only the header first, so that the size check comes before the decoder allocates memory.
    if (stbi_info_from_memory(stb_bytes(data), size, &w, &h, &channels) == 0) {
        return fail(ErrorCode::parse, std::string("The ") + kind + " data is damaged: " + stbi_failure_reason());
    }
    if (w <= 0 || h <= 0 || w > limits.max_side || h > limits.max_side ||
        static_cast<usize>(w) * static_cast<usize>(h) > limits.max_pixels) {
        return fail(ErrorCode::invalid_argument, std::string("The ") + kind + " image is too large: " +
                                                     std::to_string(w) + " x " + std::to_string(h) + " pixels");
    }
    StbPixels pixels{stbi_load_from_memory(stb_bytes(data), size, &w, &h, &channels, 4)};
    if (pixels.data == nullptr) {
        return fail(ErrorCode::parse, std::string("The ") + kind + " data is damaged: " + stbi_failure_reason());
    }
    static_assert(sizeof(Color) == 4, "Color must be four bytes, in RGBA order");
    Image img;
    img.width = w;
    img.height = h;
    img.pixels.resize(static_cast<usize>(w) * static_cast<usize>(h));
    std::memcpy(img.pixels.data(), pixels.data, img.pixels.size() * 4);
    return img;
}

/// Scales an area of an image to width * height pixels.
Image scale_image(const Image& source, int width, int height, ImageSampling sampling, const ImageArea& area) {
    Image out;
    if (width <= 0 || height <= 0 || source.width <= 0 || source.height <= 0 ||
        source.pixels.size() != static_cast<usize>(source.width) * static_cast<usize>(source.height)) {
        return out;
    }
    std::vector<f32> premultiplied;
    detail::scale_premultiplied(source, width, height, sampling, area, premultiplied);
    out.width = width;
    out.height = height;
    out.pixels.resize(static_cast<usize>(width) * static_cast<usize>(height));
    for (usize i = 0; i < out.pixels.size(); ++i) {
        const f32* p = premultiplied.data() + i * 4;
        const f32 a = p[3];
        /// Gives a straight channel from a premultiplied one, rounded and clamped to 0 to 255.
        const auto straight = [a](f32 v) {
            return static_cast<u8>(std::clamp(std::lround(a > 0 ? v * 255.0f / a : 0.0f), 0L, 255L));
        };
        out.pixels[i] = {straight(p[0]), straight(p[1]), straight(p[2]),
                         static_cast<u8>(std::clamp(std::lround(a), 0L, 255L))};
    }
    return out;
}

/// Encodes an image as PNG data in memory.
Result<std::vector<std::byte>> encode_png(const Image& image) {
    if (image.width <= 0 || image.height <= 0 ||
        image.pixels.size() != static_cast<usize>(image.width) * static_cast<usize>(image.height)) {
        return fail(ErrorCode::invalid_argument, "The image has no pixels or a wrong pixel count");
    }
    static_assert(sizeof(Color) == 4, "Color must be four bytes, in RGBA order");
    std::vector<unsigned char> png;
    if (stbi_write_png_to_func(append_to_vector, &png, image.width, image.height, 4, image.pixels.data(),
                               image.width * 4) == 0) {
        return fail(ErrorCode::internal, "The PNG encoder failed");
    }
    std::vector<std::byte> bytes(png.size());
    std::memcpy(bytes.data(), png.data(), png.size());
    return bytes;
}

/// Writes an image to a PNG file.
Result<void> write_png(const Image& image, const std::filesystem::path& file) {
    auto png = encode_png(image);
    if (!png.ok()) {
        return png.error();
    }
    std::ofstream out(file, std::ios::binary);
    out.write(reinterpret_cast<const char*>(png.value().data()), static_cast<std::streamsize>(png.value().size()));
    if (!out) {
        return fail(ErrorCode::io, "Cannot write " + file.string());
    }
    return {};
}

/// Reads a PNG file.
Result<Image> read_png(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::not_found, "Cannot open " + file.string());
    }
    const std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    int w = 0, h = 0, channels = 0;
    unsigned char* data = stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &w, &h, &channels, 4);
    if (data == nullptr) {
        return fail(ErrorCode::parse, file.string() + " is not a PNG file that can be read");
    }
    Image img;
    img.width = w;
    img.height = h;
    img.pixels.resize(static_cast<usize>(w) * static_cast<usize>(h));
    std::copy_n(data, img.pixels.size() * 4, reinterpret_cast<unsigned char*>(img.pixels.data()));
    stbi_image_free(data);
    return img;
}

/// Compares two images.
ImageDiff compare_images(const Image& a, const Image& b, int tolerance) {
    ImageDiff d;
    if (a.width != b.width || a.height != b.height || a.pixels.size() != b.pixels.size()) {
        return d;
    }
    d.same_size = true;
    for (usize i = 0; i < a.pixels.size(); ++i) {
        const Color p = a.pixels[i];
        const Color q = b.pixels[i];
        const int delta =
            std::max({std::abs(p.r - q.r), std::abs(p.g - q.g), std::abs(p.b - q.b), std::abs(p.a - q.a)});
        d.max_channel_delta = std::max(d.max_channel_delta, delta);
        if (delta > tolerance) {
            ++d.over;
        }
    }
    d.over_fraction = a.pixels.empty() ? 0.0 : static_cast<f64>(d.over) / static_cast<f64>(a.pixels.size());
    return d;
}

/// Makes an image that shows the differences in red on a grey copy of a.
Image diff_image(const Image& a, const Image& b, int tolerance) {
    Image out = a;
    if (a.pixels.size() != b.pixels.size()) {
        return out;
    }
    for (usize i = 0; i < a.pixels.size(); ++i) {
        const Color p = a.pixels[i];
        const Color q = b.pixels[i];
        const int delta =
            std::max({std::abs(p.r - q.r), std::abs(p.g - q.g), std::abs(p.b - q.b), std::abs(p.a - q.a)});
        if (delta > tolerance) {
            out.pixels[i] = {255, 0, 0, 255};
        } else {
            const auto grey = static_cast<u8>((p.r + p.g + p.b) / 6);
            out.pixels[i] = {grey, grey, grey, 255};
        }
    }
    return out;
}

}  // namespace dc::ui
