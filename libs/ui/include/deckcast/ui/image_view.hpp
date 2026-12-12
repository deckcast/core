// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The ImageView widget, which shows a picture such as an album cover.

#include <memory>
#include <string>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/icon.hpp>
#include <deckcast/ui/image.hpp>
#include <deckcast/ui/painter.hpp>
#include <deckcast/ui/widget.hpp>

namespace dc::ui {

/// How an ImageView puts an image into its box when the shapes are not the same.
enum class ImageFit {
    contain,  ///< Show all of the image and keep its shape. Bars of the control color fill the rest of the box.
    cover,    ///< Fill the box and keep the shape of the image. The parts of the image outside the box are cut.
};

/// Shows an image, scaled to its box, with round corners from the theme.
/// With no image, it shows a placeholder: an icon and a short text, for example "No cover".
/// Decode the image with decode_image, on any thread, and give it to set_image on the UI thread.
class ImageView : public Widget {
public:
    /// Makes a view with a fixed size. A height of 0 makes a square box. A width of 0 makes a square box that is as
    /// wide as the space that the layout gives.
    explicit ImageView(f32 width = 160, f32 height = 0);

    /// Sets the image. The view keeps a reference: do not change the pixels after this call.
    void set_image(std::shared_ptr<const Image> image);
    /// Sets the image from a decoded image.
    void set_image(Image image);
    /// Removes the image, so that the view shows the placeholder.
    void clear_image() noexcept { image_.reset(); }
    /// Gives the image, or nullptr.
    [[nodiscard]] const std::shared_ptr<const Image>& image() const noexcept { return image_; }

    /// Sets how the image fits the box. The default is contain.
    void set_fit(ImageFit fit) noexcept { fit_ = fit; }
    /// Gives how the image fits the box.
    [[nodiscard]] ImageFit fit() const noexcept { return fit_; }

    /// Sets the size of the box, as the constructor does.
    void set_box_size(f32 width, f32 height = 0) noexcept;

    /// Sets the icon and the text of the placeholder. The text is also the name for screen readers when there is
    /// no image and no accessible name.
    void set_placeholder(Icon icon, std::string text);
    /// Gives the text of the placeholder.
    [[nodiscard]] const std::string& placeholder_text() const noexcept { return placeholder_text_; }

    /// Gives the rectangle in the box where an image of a size goes, for a fit. For cover it is the box.
    [[nodiscard]] static Rect image_rect(Size image, const Rect& box, ImageFit fit) noexcept;
    /// Gives the part of an image that shows in the box, for a fit. For contain it is all of the image.
    [[nodiscard]] static ImageArea source_area(Size image, Size box, ImageFit fit) noexcept;

    /// Gives Role::image.
    [[nodiscard]] Role role() const noexcept override { return Role::image; }
    /// Gives the accessible name. With no name set, it gives the placeholder text when there is no image.
    [[nodiscard]] std::string accessible_name() const override;

protected:
    /// Gives the fixed size, or a square as wide as the space.
    Size measure_content(Context& ctx, Size available) override;
    /// Paints the image, or the placeholder.
    void paint(Painter& painter, Context& ctx) const override;

private:
    std::shared_ptr<const Image> image_;
    ImageFit fit_{ImageFit::contain};
    f32 width_;
    f32 height_;
    Icon placeholder_icon_{Icon::disc};
    std::string placeholder_text_{"No cover"};
};

}  // namespace dc::ui
