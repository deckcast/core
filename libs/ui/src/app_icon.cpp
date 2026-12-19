// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/ui/app_icon.hpp>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/painter.hpp>
#include <deckcast/ui/surface.hpp>
#include <deckcast/ui/theme.hpp>

#include <array>
#include <cctype>
#include <cstring>
#include <fstream>
#include <system_error>

namespace dc::ui {

namespace {

/// The side of the macOS icon grid, and the side of the tile in it.
constexpr f32 kMacGrid = 1024;
constexpr f32 kMacTile = 824;

/// Appends bytes to the end of a file image, in little-endian or big-endian order.
class ByteWriter {
public:
    /// Appends a byte.
    void u8v(u8 v) { out_.push_back(static_cast<std::byte>(v)); }
    /// Appends a 16-bit value, least significant byte first.
    void le16(u16 v) {
        u8v(static_cast<u8>(v));
        u8v(static_cast<u8>(v >> 8));
    }
    /// Appends a 32-bit value, least significant byte first.
    void le32(u32 v) {
        le16(static_cast<u16>(v));
        le16(static_cast<u16>(v >> 16));
    }
    /// Appends a 32-bit value, most significant byte first.
    void be32(u32 v) {
        for (int shift = 24; shift >= 0; shift -= 8) {
            u8v(static_cast<u8>(v >> shift));
        }
    }
    /// Appends four ASCII characters, such as an icns type.
    void tag(const char (&text)[5]) {
        for (int i = 0; i < 4; ++i) {
            u8v(static_cast<u8>(text[i]));
        }
    }
    /// Appends a block of bytes.
    void bytes(std::span<const std::byte> data) { out_.insert(out_.end(), data.begin(), data.end()); }
    /// Gives the number of bytes.
    [[nodiscard]] usize size() const noexcept { return out_.size(); }
    /// Writes a 32-bit little-endian value at an offset that is already in the data.
    void patch_le32(usize at, u32 v) {
        for (int i = 0; i < 4; ++i) {
            out_[at + static_cast<usize>(i)] = static_cast<std::byte>(v >> (8 * i));
        }
    }
    /// Gives the bytes and empties the writer.
    [[nodiscard]] std::vector<std::byte> take() noexcept { return std::move(out_); }

private:
    std::vector<std::byte> out_;
};

/// Writes an icon image as a 32-bit DIB for an .ico file: a BITMAPINFOHEADER, the BGRA rows from the bottom, and
/// the AND mask. The mask is all zero, because the alpha channel gives the shape.
void write_dib(ByteWriter& w, const Image& img) {
    const auto side = static_cast<u32>(img.width);
    const u32 mask_stride = ((side + 31) / 32) * 4;
    w.le32(40);        // biSize
    w.le32(side);      // biWidth
    w.le32(side * 2);  // biHeight: the colors and the mask
    w.le16(1);         // biPlanes
    w.le16(32);        // biBitCount
    w.le32(0);         // biCompression: BI_RGB
    w.le32(side * side * 4 + mask_stride * side);
    w.le32(0);
    w.le32(0);
    w.le32(0);
    w.le32(0);
    for (int y = img.height - 1; y >= 0; --y) {
        for (int x = 0; x < img.width; ++x) {
            const Color c = img.at(x, y);
            w.u8v(c.b);
            w.u8v(c.g);
            w.u8v(c.r);
            w.u8v(c.a);
        }
    }
    for (u32 i = 0; i < mask_stride * side; ++i) {
        w.u8v(0);
    }
}

/// One element of an .icns file: the type and the side of its PNG image.
struct IcnsType {
    char type[5];  ///< The four characters of the type.
    int side;      ///< The side of the image in pixels.
};

/// The icns types with PNG data, smallest first. Some types are the "@2x" versions of a smaller point size.
constexpr std::array<IcnsType, 11> kIcnsTypes{{
    {"icp4", 16},
    {"icp5", 32},
    {"icp6", 64},
    {"ic07", 128},
    {"ic08", 256},
    {"ic09", 512},
    {"ic10", 1024},
    {"ic11", 32},
    {"ic12", 64},
    {"ic13", 256},
    {"ic14", 512},
}};

}  // namespace

/// Gives "deckcast-" and the product name in lower case, or "deckcast" for the DeckCast symbol.
std::string app_icon_name(Mark mark) {
    if (mark == Mark::deckcast) {
        return "deckcast";
    }
    std::string name = "deckcast-";
    for (const char* c = to_string(mark); *c != '\0'; ++c) {
        name.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(*c))));
    }
    return name;
}

/// Draws the app icon on a clear surface. The macOS layout puts the tile in the middle of the macOS grid.
Image render_app_icon(Mark mark, int side, IconLayout layout) {
    const auto s = static_cast<f32>(side);
    SoftwareSurface surface({s, s});
    Painter& p = surface.begin();
    Rect box{0, 0, s, s};
    if (layout == IconLayout::macos) {
        const f32 tile = s * kMacTile / kMacGrid;
        box = {(s - tile) / 2, (s - tile) / 2, tile, tile};
    }
    draw_app_icon(p, mark, box, Mode::dark);
    surface.end();
    return surface.to_image();
}

/// Gives the cached image, or draws it.
const Image& IconSet::image(int side, IconLayout layout) {
    const Key key{side, layout};
    auto it = images_.find(key);
    if (it == images_.end()) {
        it = images_.emplace(key, render_app_icon(mark_, side, layout)).first;
    }
    return it->second;
}

/// Gives the cached PNG data, or encodes the image.
Result<std::span<const std::byte>> IconSet::png(int side, IconLayout layout) {
    const Key key{side, layout};
    auto it = pngs_.find(key);
    if (it == pngs_.end()) {
        auto data = encode_png(image(side, layout));
        if (!data.ok()) {
            return data.error();
        }
        it = pngs_.emplace(key, std::move(data).value()).first;
    }
    return std::span<const std::byte>(it->second);
}

/// Encodes the file and writes it below the folder.
Result<void> IconFile::write(IconSet& set, const std::filesystem::path& folder) const {
    auto data = encode(set);
    if (!data.ok()) {
        return data.error();
    }
    const std::filesystem::path file = folder / path(set.mark());
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    if (ec) {
        return fail(ErrorCode::io, "Cannot make the folder " + file.parent_path().string() + ": " + ec.message());
    }
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(data.value().data()), static_cast<std::streamsize>(data.value().size()));
    if (!out) {
        return fail(ErrorCode::io, "Cannot write " + file.string());
    }
    return {};
}

/// Gives "<name>.ico".
std::filesystem::path IcoFile::path(Mark mark) const {
    return app_icon_name(mark) + ".ico";
}

/// Writes the header and the directory first, then the images, and puts the offsets into the directory.
Result<std::vector<std::byte>> IcoFile::encode(IconSet& set) const {
    ByteWriter w;
    w.le16(0);  // reserved
    w.le16(1);  // type: icon
    w.le16(static_cast<u16>(kSides.size()));
    const usize directory = w.size();
    for (const int side : kSides) {
        w.u8v(side >= 256 ? 0 : static_cast<u8>(side));  // 0 means 256
        w.u8v(side >= 256 ? 0 : static_cast<u8>(side));
        w.u8v(0);    // colors in the palette
        w.u8v(0);    // reserved
        w.le16(1);   // planes
        w.le16(32);  // bits for each pixel
        w.le32(0);   // size, set below
        w.le32(0);   // offset, set below
    }
    for (usize i = 0; i < kSides.size(); ++i) {
        const int side = kSides[i];
        const usize start = w.size();
        if (side >= 256) {
            // Windows Vista and later read PNG data for the large size, which keeps the file small.
            auto png = set.png(side);
            if (!png.ok()) {
                return png.error();
            }
            w.bytes(png.value());
        } else {
            write_dib(w, set.image(side));
        }
        const usize entry = directory + i * 16;
        w.patch_le32(entry + 8, static_cast<u32>(w.size() - start));
        w.patch_le32(entry + 12, static_cast<u32>(start));
    }
    return w.take();
}

/// Gives "<name>.icns".
std::filesystem::path IcnsFile::path(Mark mark) const {
    return app_icon_name(mark) + ".icns";
}

/// Writes the "icns" header with the total length, then one element with PNG data for each type.
Result<std::vector<std::byte>> IcnsFile::encode(IconSet& set) const {
    ByteWriter body;
    for (const IcnsType& t : kIcnsTypes) {
        auto png = set.png(t.side, IconLayout::macos);
        if (!png.ok()) {
            return png.error();
        }
        body.tag(t.type);
        body.be32(static_cast<u32>(png.value().size() + 8));
        body.bytes(png.value());
    }
    const std::vector<std::byte> elements = body.take();
    ByteWriter w;
    w.tag("icns");
    w.be32(static_cast<u32>(elements.size() + 8));
    w.bytes(elements);
    return w.take();
}

/// Gives "hicolor/<side>x<side>/apps/<name>.png".
std::filesystem::path HicolorPng::path(Mark mark) const {
    const std::string size = std::to_string(side_) + "x" + std::to_string(side_);
    return std::filesystem::path("hicolor") / size / "apps" / (app_icon_name(mark) + ".png");
}

/// Copies the PNG data of the side.
Result<std::vector<std::byte>> HicolorPng::encode(IconSet& set) const {
    auto png = set.png(side_);
    if (!png.ok()) {
        return png.error();
    }
    return std::vector<std::byte>(png.value().begin(), png.value().end());
}

/// Gives the .ico file, the .icns file and one hicolor file for each hicolor size.
std::vector<std::unique_ptr<IconFile>> app_icon_files() {
    std::vector<std::unique_ptr<IconFile>> files;
    files.push_back(std::make_unique<IcoFile>());
    files.push_back(std::make_unique<IcnsFile>());
    for (const int side : HicolorPng::kSides) {
        files.push_back(std::make_unique<HicolorPng>(side));
    }
    return files;
}

/// Writes each file kind with one shared set, so each size is drawn and encoded one time.
Result<void> write_app_icons(Mark mark, const std::filesystem::path& folder) {
    IconSet set(mark);
    const std::filesystem::path out = folder / app_icon_name(mark);
    for (const auto& file : app_icon_files()) {
        if (auto r = file->write(set, out); !r.ok()) {
            return r;
        }
    }
    return {};
}

}  // namespace dc::ui
