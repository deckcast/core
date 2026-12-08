// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/ui/image.hpp>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iterator>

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
#define STBI_NO_STDIO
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

}  // namespace

/// Writes an image to a PNG file.
Result<void> write_png(const Image& image, const std::filesystem::path& file) {
    if (image.width <= 0 || image.height <= 0 ||
        image.pixels.size() != static_cast<std::size_t>(image.width) * static_cast<std::size_t>(image.height)) {
        return fail(ErrorCode::invalid_argument, "The image has no pixels or a wrong pixel count");
    }
    static_assert(sizeof(Color) == 4, "Color must be four bytes, in RGBA order");
    std::vector<unsigned char> png;
    if (stbi_write_png_to_func(append_to_vector, &png, image.width, image.height, 4, image.pixels.data(),
                               image.width * 4) == 0) {
        return fail(ErrorCode::internal, "The PNG encoder failed");
    }
    std::ofstream out(file, std::ios::binary);
    out.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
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
    img.pixels.resize(static_cast<std::size_t>(w) * static_cast<std::size_t>(h));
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
    for (std::size_t i = 0; i < a.pixels.size(); ++i) {
        const Color p = a.pixels[i];
        const Color q = b.pixels[i];
        const int delta =
            std::max({std::abs(p.r - q.r), std::abs(p.g - q.g), std::abs(p.b - q.b), std::abs(p.a - q.a)});
        d.max_channel_delta = std::max(d.max_channel_delta, delta);
        if (delta > tolerance) {
            ++d.over;
        }
    }
    d.over_fraction = a.pixels.empty() ? 0.0 : static_cast<double>(d.over) / static_cast<double>(a.pixels.size());
    return d;
}

/// Makes an image that shows the differences in red on a grey copy of a.
Image diff_image(const Image& a, const Image& b, int tolerance) {
    Image out = a;
    if (a.pixels.size() != b.pixels.size()) {
        return out;
    }
    for (std::size_t i = 0; i < a.pixels.size(); ++i) {
        const Color p = a.pixels[i];
        const Color q = b.pixels[i];
        const int delta =
            std::max({std::abs(p.r - q.r), std::abs(p.g - q.g), std::abs(p.b - q.b), std::abs(p.a - q.a)});
        if (delta > tolerance) {
            out.pixels[i] = {255, 0, 0, 255};
        } else {
            const auto grey = static_cast<std::uint8_t>((p.r + p.g + p.b) / 6);
            out.pixels[i] = {grey, grey, grey, 255};
        }
    }
    return out;
}

}  // namespace dc::ui
