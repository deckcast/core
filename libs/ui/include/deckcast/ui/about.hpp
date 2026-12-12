// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The About box of the DeckCast programs, and the "Open source libraries" dialog.
///
/// The About box shows the logo, the name of the program, the version of the program, the version of core and the
/// credit line. Its "Open source libraries" button opens the second dialog: a list of the libraries on the left,
/// and the licence text of the selected library on the right. The first two items of the list are the program and
/// DeckCast core, with their full licence texts.
///
/// The data comes from dc::AboutInfo. The CMake function dc_add_about makes it at build time. See docs/about.md.

#include <cstddef>
#include <memory>
#include <optional>
#include <string>

#include <deckcast/base/about.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/ui/brand.hpp>
#include <deckcast/ui/layout.hpp>
#include <deckcast/ui/popup.hpp>

namespace dc::ui {

struct Image;
class Table;
class TextArea;

/// The logo of the About box. Without an image, it draws the brand mark of the program (see brand.hpp).
class AboutLogo : public Widget {
public:
    /// Makes a logo with a side length in logical pixels, an optional image that replaces the mark, and the mark to
    /// draw. Without a mark, the logo draws the mark of the theme product.
    explicit AboutLogo(f32 side = 96, std::shared_ptr<const Image> image = nullptr,
                       std::optional<Mark> mark = std::nullopt);

    /// Gives the image, or nullptr when the logo draws the mark.
    [[nodiscard]] const std::shared_ptr<const Image>& image() const noexcept { return image_; }
    /// Gives the mark, or no value when the logo uses the mark of the theme product.
    [[nodiscard]] std::optional<Mark> mark() const noexcept { return mark_; }
    /// Gives the square in which the logo draws its mark. The square can be taller than the bounds.
    [[nodiscard]] Rect mark_box() const noexcept;

    /// Gives Role::image.
    [[nodiscard]] Role role() const noexcept override { return Role::image; }

protected:
    /// Gives the side length in both dimensions.
    Size measure_content(Context& ctx, Size available) override;
    /// Paints the image, or the mark.
    void paint(Painter& painter, Context& ctx) const override;

private:
    f32 side_;
    std::shared_ptr<const Image> image_;
    std::optional<Mark> mark_;
};

/// The body of the About box, in a centered column: the product mark, the word mark, the description, the version
/// line, the core version line, the DeckCast symbol with the credit line, and the repository. Behind the column, the
/// emission shapes of the product mark make a faint background flourish.
class AboutView : public Stack {
public:
    /// Makes the view for the data, a year for the credit line, and an optional logo image.
    AboutView(const AboutInfo& info, int year, std::shared_ptr<const Image> logo = nullptr);

    /// Gives the logo.
    [[nodiscard]] const AboutLogo& logo() const noexcept { return *logo_; }

protected:
    /// Paints the background flourish: the emission shapes of the product mark, large and faint, from the record of
    /// the logo to the right edge of the dialog body.
    void paint(Painter& painter, Context& ctx) const override;

private:
    AboutLogo* logo_{nullptr};
};

/// The body of the "Open source libraries" dialog: the list of the libraries on the left, and the name, the
/// version, the licence, the web page and the licence text of the selected library on the right. Row 0 is the program
/// itself, row 1 is DeckCast core, and row i + 2 is info().components[i].
class LibrariesView : public Stack {
public:
    /// The row of the first third-party component. Rows 0 and 1 are the program and core.
    static constexpr usize kFirstComponentRow = 2;

    /// Makes the view and selects the program.
    explicit LibrariesView(AboutInfo info);

    /// Gives the data.
    [[nodiscard]] const AboutInfo& info() const noexcept { return info_; }

    /// Shows the licence text of a row, as a click on the row does. A row out of range does nothing.
    void show_row(usize row);
    /// Gives the row whose text shows.
    [[nodiscard]] usize shown_row() const noexcept { return shown_; }

    /// Gives the list of the libraries.
    [[nodiscard]] Table& list() const noexcept { return *list_; }
    /// Gives the read-only field with the licence text of the selected library.
    [[nodiscard]] const TextArea& text_area() const noexcept { return *text_; }

private:
    AboutInfo info_;
    Table* list_{nullptr};
    TextArea* text_{nullptr};
    usize shown_{0};
};

/// Shows the About box of a program as a modal dialog and gives a reference to it. The title is "About <product>".
/// "Open source libraries" on the left opens show_libraries. "Close" on the right closes the box. Add it to the
/// Help menu of each program as "About <product>". logo replaces the DeckCast mark when it is given.
Dialog& show_about(Context& ctx, AboutInfo info, std::shared_ptr<const Image> logo = nullptr);

/// Shows the "Open source libraries" dialog and gives a reference to it. "Copy all" on the left puts
/// format_notices(info) on the clipboard. "Close" on the right closes the dialog.
Dialog& show_libraries(Context& ctx, AboutInfo info);

}  // namespace dc::ui
