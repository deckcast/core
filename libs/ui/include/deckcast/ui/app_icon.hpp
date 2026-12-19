// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The app icon files of the DeckCast programs: the Windows .ico file, the macOS .icns file and the PNG files of the
/// hicolor icon theme of Linux and the BSDs.
///
/// All the files come from draw_app_icon, so the icons agree with the brand marks. The tool dc_make_app_icons
/// writes the files into resources/app-icons of core. The CMake function dc_add_app_icon puts them into the program
/// files and the packages. See docs/app-icons.md.

#include <array>
#include <cstddef>
#include <filesystem>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/ui/brand.hpp>
#include <deckcast/ui/image.hpp>

namespace dc::ui {

/// The space around the icon tile.
enum class IconLayout {
    full,   ///< The tile fills the image. Windows and Linux use this layout.
    macos,  ///< The tile is 824 of 1024 pixels in the middle, as the macOS icon grid tells.
};

/// Gives the file name of the icon of a mark without an extension, for example "deckcast-air". The name is also the
/// name of the program, of its .desktop file and of its hicolor icon.
[[nodiscard]] std::string app_icon_name(Mark mark);

/// Draws the app icon of a mark into a new square image with a side in pixels. The tile uses the dark mode colors.
[[nodiscard]] Image render_app_icon(Mark mark, int side, IconLayout layout = IconLayout::full);

/// The app icon of one mark at many sizes. The set draws and encodes each size one time only, because the .ico, the
/// .icns and the hicolor files use the same sizes.
class IconSet {
public:
    /// Makes an empty set for a mark.
    explicit IconSet(Mark mark) noexcept : mark_(mark) {}

    /// Gives the mark.
    [[nodiscard]] Mark mark() const noexcept { return mark_; }

    /// Gives the image of a side and a layout. The reference stays valid while the set exists.
    [[nodiscard]] const Image& image(int side, IconLayout layout = IconLayout::full);

    /// Gives the PNG data of a side and a layout. The data stays valid while the set exists.
    [[nodiscard]] Result<std::span<const std::byte>> png(int side, IconLayout layout = IconLayout::full);

private:
    using Key = std::pair<int, IconLayout>;
    Mark mark_;
    std::map<Key, Image> images_;
    std::map<Key, std::vector<std::byte>> pngs_;
};

/// One kind of icon file. The subclasses tell the path and the bytes; the base class writes the file.
class IconFile {
public:
    /// Frees the file kind.
    virtual ~IconFile() = default;

    /// Gives the path of the file of a mark, relative to the folder of the mark.
    [[nodiscard]] virtual std::filesystem::path path(Mark mark) const = 0;

    /// Makes the bytes of the file.
    [[nodiscard]] virtual Result<std::vector<std::byte>> encode(IconSet& set) const = 0;

    /// Writes the file of the set into a folder. The function makes the subfolders that the path needs.
    [[nodiscard]] Result<void> write(IconSet& set, const std::filesystem::path& folder) const;
};

/// The Windows icon file: 32-bit images of 16 to 64 pixels, and a PNG image of 256 pixels. The resource compiler
/// puts it into the .exe file.
class IcoFile final : public IconFile {
public:
    /// The sizes in the file, in pixels. Explorer, the taskbar and the title bar use them at all display scales.
    static constexpr std::array<int, 8> kSides{16, 20, 24, 32, 40, 48, 64, 256};

    /// Gives "<name>.ico".
    [[nodiscard]] std::filesystem::path path(Mark mark) const override;
    /// Makes the ICONDIR header, the entries and the images.
    [[nodiscard]] Result<std::vector<std::byte>> encode(IconSet& set) const override;
};

/// The macOS icon file: PNG images of 16 to 1024 pixels in the macOS layout. The app bundle keeps it in
/// Contents/Resources.
class IcnsFile final : public IconFile {
public:
    /// Gives "<name>.icns".
    [[nodiscard]] std::filesystem::path path(Mark mark) const override;
    /// Makes the "icns" header and one element for each type.
    [[nodiscard]] Result<std::vector<std::byte>> encode(IconSet& set) const override;
};

/// One PNG file of the hicolor icon theme, at hicolor/<side>x<side>/apps/<name>.png.
class HicolorPng final : public IconFile {
public:
    /// The sizes that the hicolor theme has folders for.
    static constexpr std::array<int, 9> kSides{16, 22, 24, 32, 48, 64, 128, 256, 512};

    /// Makes the file kind for a side in pixels.
    explicit HicolorPng(int side) noexcept : side_(side) {}

    /// Gives the side in pixels.
    [[nodiscard]] int side() const noexcept { return side_; }

    /// Gives "hicolor/<side>x<side>/apps/<name>.png".
    [[nodiscard]] std::filesystem::path path(Mark mark) const override;
    /// Gives the PNG data of the side.
    [[nodiscard]] Result<std::vector<std::byte>> encode(IconSet& set) const override;

private:
    int side_;
};

/// Gives all the icon files of a program: the .ico file, the .icns file and the hicolor PNG files.
[[nodiscard]] std::vector<std::unique_ptr<IconFile>> app_icon_files();

/// Writes all the icon files of a mark into <folder>/<app_icon_name(mark)>.
[[nodiscard]] Result<void> write_app_icons(Mark mark, const std::filesystem::path& folder);

}  // namespace dc::ui
