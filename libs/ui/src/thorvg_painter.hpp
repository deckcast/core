// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The Painter that builds a ThorVG scene. The software surface uses it now; the GPU surfaces will use it too.

#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

#include <thorvg.h>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/painter.hpp>

namespace dc::ui::detail {

/// Keeps ThorVG started while at least one object of this type exists.
class ThorvgEngine {
public:
    /// Starts ThorVG the first time.
    ThorvgEngine();
    /// Stops ThorVG after the last object is freed.
    ~ThorvgEngine();
    ThorvgEngine(const ThorvgEngine&) = delete;
    ThorvgEngine& operator=(const ThorvgEngine&) = delete;
};

/// Keeps text runs as finished bitmaps for the CPU renderer, so that a frame copies pixels in place of filling the
/// glyph outlines again. One entry is one run in one color, at one scale and one of 4 × 4 subpixel positions.
/// A new run is put together from glyph masks, which the cache also keeps: ThorVG fills the outline of a glyph only
/// the first time that the glyph shows at a size, a scale and a subpixel position.
/// Each thread has one cache, which all software surfaces of the thread share, so a new surface after a window
/// resize starts with the bitmaps of the last one.
class TextCache {
public:
    /// Gives the cache of the calling thread.
    static TextCache& for_this_thread();

    /// The most bytes of bitmaps that the cache keeps between frames.
    static constexpr usize max_bytes = 16u << 20;

    /// A finished bitmap: premultiplied ARGB pixels, and the place of its top-left pixel from the rounded origin.
    struct Bitmap {
        std::vector<u32> pixels;
        int width{0};
        int height{0};
        int left{0};
        int top{0};
        u64 last_frame{0};
    };

    /// Starts the canvas that draws new bitmaps.
    TextCache();
    /// Frees the canvas.
    ~TextCache();
    TextCache(const TextCache&) = delete;
    TextCache& operator=(const TextCache&) = delete;

    /// Starts a frame. When the bitmaps take more than max_bytes, it removes the ones that the last two frames did
    /// not use. A scene must be rendered before two more frames start, because its pictures use the pixel memory.
    void begin_frame();

    /// Gives the bitmap of a run, and draws it the first time. sub_x and sub_y are the subpixel offset of the origin,
    /// from 0 to 3 quarters of a physical pixel. Gives nullptr for a run with no visible pixels.
    const Bitmap* get(const TextRun& run, Color color, f32 scale, int sub_x, int sub_y);

    /// Gives the number of bitmaps in the cache.
    [[nodiscard]] usize size() const noexcept { return entries_.size(); }

    /// Gives the number of glyph masks in the cache.
    [[nodiscard]] usize glyph_count() const noexcept { return glyphs_.size(); }

    /// Gives the number of bytes of all bitmaps in the cache.
    [[nodiscard]] usize bytes() const noexcept { return bytes_; }

private:
    /// The identity of a bitmap: the font, the style, the glyphs, the color, the scale and the subpixel offset.
    struct Key {
        const Font* font{nullptr};
        f32 size{0};
        f32 weight{0};
        f32 width{0};
        f32 scale{1};
        u32 color{0};
        int sub{0};
        std::vector<u32> glyphs;  ///< Glyph id and position of each glyph, three values each.

        /// Tells if two keys are equal.
        bool operator==(const Key& o) const = default;
    };

    /// Hashes a key with FNV-1a over its fields.
    struct KeyHash {
        /// Gives the hash of a key.
        usize operator()(const Key& k) const noexcept;
    };

    /// The coverage of one glyph: 8-bit values, and the place of the top-left pixel from the rounded glyph origin.
    struct Mask {
        std::vector<u8> coverage;
        int width{0};
        int height{0};
        int left{0};
        int top{0};
    };

    /// The identity of a glyph mask.
    struct GlyphKey {
        const Font* font{nullptr};
        u32 id{0};
        f32 size{0};
        f32 weight{0};
        f32 width{0};
        f32 scale{1};
        int sub{0};

        /// Tells if two keys are equal.
        bool operator==(const GlyphKey& o) const = default;
    };

    /// Hashes a glyph key with FNV-1a over its fields.
    struct GlyphKeyHash {
        /// Gives the hash of a glyph key.
        usize operator()(const GlyphKey& k) const noexcept;
    };

    /// Gives the mask of a glyph, and fills its outline with ThorVG the first time.
    const Mask& glyph(const TextRun& run, u32 id, f32 scale, int sub_x, int sub_y);

    /// Puts a run together from glyph masks, in one color.
    Bitmap draw(const TextRun& run, Color color, f32 scale, int sub_x, int sub_y);

    ThorvgEngine engine_;  ///< Keeps ThorVG started while the thread has a cache.
    std::unordered_map<Key, Bitmap, KeyHash> entries_;
    std::unordered_map<GlyphKey, Mask, GlyphKeyHash> glyphs_;
    std::vector<u8> coverage_;
    std::vector<u32> scratch_;
    std::unique_ptr<tvg::SwCanvas> canvas_;
    std::vector<tvg::PathCommand> cmds_;
    std::vector<tvg::Point> pts_;
    Key probe_;
    usize bytes_{0};
    usize glyph_bytes_{0};
    u64 frame_{0};
};

/// Keeps images scaled to the physical size at which they were drawn, as premultiplied ARGB pixels with the round
/// corners already applied. A frame then gives ThorVG pixels that it copies 1:1. The GL engine keeps one texture for
/// each pixel buffer while a scene uses it, so the GPU surface does not upload a cached image again on each frame.
/// Each thread has one cache, which all surfaces of the thread share.
class ImageCache {
public:
    /// Gives the cache of the calling thread.
    static ImageCache& for_this_thread();

    /// The most bytes of bitmaps that the cache keeps between frames.
    static constexpr usize max_bytes = 64u << 20;

    /// A scaled image: premultiplied ARGB pixels, width * height.
    struct Bitmap {
        std::vector<u32> pixels;
        int width{0};
        int height{0};
        u64 last_frame{0};
    };

    /// Starts a frame. It removes the bitmaps of images that no longer exist, and, when the bitmaps take more than
    /// max_bytes, the ones that the last two frames did not use. A scene must be rendered before two more frames
    /// start, because its pictures use the pixel memory.
    void begin_frame();

    /// Gives the bitmap of an image at a physical size, and scales the image the first time. radius is in physical
    /// pixels. The image must have pixels, and width and height must be more than 0.
    const Bitmap& get(const std::shared_ptr<const Image>& image, int width, int height, const ImageStyle& style,
                      f32 radius);

    /// Gives the number of bitmaps in the cache.
    [[nodiscard]] usize size() const noexcept { return entries_.size(); }

    /// Gives the number of bytes of all bitmaps in the cache.
    [[nodiscard]] usize bytes() const noexcept { return bytes_; }

    /// Gives the number of times that the cache scaled an image, for tests and benchmarks.
    [[nodiscard]] usize scale_count() const noexcept { return scales_; }

    /// Removes all bitmaps. Only for tests and benchmarks: a scene that is not rendered yet must not use them.
    void clear();

private:
    /// The identity of a bitmap.
    struct Key {
        const Image* image{nullptr};
        int width{0};
        int height{0};
        f32 x{0};
        f32 y{0};
        f32 area_width{0};
        f32 area_height{0};
        f32 radius{0};
        ImageSampling sampling{ImageSampling::smooth};

        /// Tells if two keys are equal.
        bool operator==(const Key& o) const = default;
    };

    /// Hashes a key with FNV-1a over its fields.
    struct KeyHash {
        /// Gives the hash of a key.
        usize operator()(const Key& k) const noexcept;
    };

    /// A bitmap and the image that it came from. The weak pointer tells if the image still exists, so that a new
    /// image at the same address does not get the bitmap of an old one.
    struct Entry {
        std::weak_ptr<const Image> source;
        Bitmap bitmap;
    };

    /// Scales the image into a bitmap of width * height pixels, with round corners of radius physical pixels.
    void draw(const Image& image, int width, int height, const ImageStyle& style, f32 radius, Bitmap& out);

    std::unordered_map<Key, Entry, KeyHash> entries_;
    std::vector<Bitmap> retired_;  ///< Bitmaps of freed images that a recent scene can still use.
    std::vector<f32> scratch_;
    usize bytes_{0};
    usize scales_{0};
    u64 frame_{0};
};

/// A Painter that adds ThorVG shapes to a scene.
class ThorvgPainter final : public Painter {
public:
    /// Draws text from cached bitmaps from now on. The software surface uses it. The GPU surface draws the outlines,
    /// because a new texture each frame would cost more than the outlines.
    void enable_text_cache() { text_cache_ = &TextCache::for_this_thread(); }

    /// Gives the text cache, or nullptr when it is off.
    [[nodiscard]] const TextCache* text_cache() const noexcept { return text_cache_; }

    /// Starts a new frame. The scale goes from logical to physical pixels.
    void begin(f32 scale);
    /// Gives the scene of the frame to the caller, who then owns it.
    [[nodiscard]] tvg::Scene* finish();

    /// Fills a rectangle.
    void fill_rect(const Rect& r, Color color, f32 radius) override;
    /// Draws the border of a rectangle, inside the rectangle.
    void stroke_rect(const Rect& r, const Stroke& stroke, f32 radius) override;
    /// Fills a circle.
    void fill_circle(Point center, f32 radius, Color color) override;
    /// Draws the outline of a circle.
    void stroke_circle(Point center, f32 radius, const Stroke& stroke) override;
    /// Draws an arc.
    void stroke_arc(Point center, f32 radius, f32 start_deg, f32 sweep_deg, const Stroke& stroke) override;
    /// Draws a straight line.
    void stroke_line(Point a, Point b, const Stroke& stroke) override;
    /// Fills a path.
    void fill_path(const Path& path, Color color) override;
    /// Draws the outline of a path.
    void stroke_path(const Path& path, const Stroke& stroke) override;
    /// Draws shaped text.
    void draw_text(const TextRun& run, Point origin, Color color) override;
    /// Draws an image from the image cache, on whole physical pixels.
    void draw_image(const std::shared_ptr<const Image>& image, const Rect& dest, const ImageStyle& style) override;
    /// Limits the drawing to a rectangle.
    void push_clip(const Rect& r) override;
    /// Removes the last clip rectangle.
    void pop_clip() override;
    /// Gives the number of draw calls since the start of the frame.
    [[nodiscard]] usize draw_count() const noexcept override { return count_; }

private:
    /// Adds a paint to the scene on top of the clip stack.
    void add(tvg::Paint* paint);
    /// Sets the stroke of a shape.
    static void apply_stroke(tvg::Shape* shape, const Stroke& stroke);
    /// Adds the steps of a path to a ThorVG shape.
    void append(tvg::Shape* shape, const Path& path);

    /// Adds the outlines of a run as one shape.
    void draw_text_outlines(const TextRun& run, Point origin, Color color);

    std::vector<tvg::Scene*> stack_;
    TextCache* text_cache_{nullptr};
    ImageCache* image_cache_{&ImageCache::for_this_thread()};
    f32 scale_{1};
    std::vector<tvg::PathCommand> cmds_;
    std::vector<tvg::Point> pts_;
    usize count_{0};
};

}  // namespace dc::ui::detail
