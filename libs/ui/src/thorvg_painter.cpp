// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "thorvg_painter.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <mutex>

#include "image_scale.hpp"

namespace dc::ui::detail {

namespace {

std::mutex g_engine_mutex;
int g_engine_users = 0;

/// Sets the fill color of a shape.
void set_fill(tvg::Shape* s, Color c) {
    s->fill(c.r, c.g, c.b, c.a);
}

}  // namespace

/// Starts ThorVG the first time.
ThorvgEngine::ThorvgEngine() {
    const std::lock_guard lock(g_engine_mutex);
    if (g_engine_users++ == 0) {
        // No worker threads: the UI thread renders, and the output does not depend on thread timing.
        tvg::Initializer::init(0);
    }
}

/// Stops ThorVG after the last object is freed.
ThorvgEngine::~ThorvgEngine() {
    const std::lock_guard lock(g_engine_mutex);
    if (--g_engine_users == 0) {
        tvg::Initializer::term();
    }
}

/// Starts a new frame. The scale goes from logical to physical pixels.
void ThorvgPainter::begin(float scale) {
    if (!stack_.empty()) {
        tvg::Paint::rel(stack_.front());  // The last frame was not finished: free its scene.
    }
    stack_.clear();
    scale_ = scale;
    if (text_cache_ != nullptr) {
        text_cache_->begin_frame();
    }
    image_cache_->begin_frame();
    tvg::Scene* root = tvg::Scene::gen();
    root->scale(scale);
    stack_.push_back(root);
    count_ = 0;
}

/// Gives the scene of the frame to the caller, who then owns it.
tvg::Scene* ThorvgPainter::finish() {
    tvg::Scene* root = stack_.empty() ? nullptr : stack_.front();
    stack_.clear();
    return root;
}

/// Adds a paint to the scene on top of the clip stack.
void ThorvgPainter::add(tvg::Paint* paint) {
    stack_.back()->add(paint);
    ++count_;
}

/// Sets the stroke of a shape.
void ThorvgPainter::apply_stroke(tvg::Shape* shape, const Stroke& stroke) {
    shape->strokeWidth(stroke.width);
    shape->strokeFill(stroke.color.r, stroke.color.g, stroke.color.b, stroke.color.a);
    shape->strokeCap(stroke.cap == LineCap::round ? tvg::StrokeCap::Round : tvg::StrokeCap::Butt);
    shape->strokeJoin(tvg::StrokeJoin::Round);
    if (stroke.dash > 0) {
        const float pattern[2] = {stroke.dash, stroke.dash};
        shape->strokeDash(pattern, 2);
    }
}

/// Adds the steps of a path to a ThorVG shape.
void ThorvgPainter::append(tvg::Shape* shape, const Path& path) {
    cmds_.clear();
    pts_.clear();
    for (PathVerb v : path.verbs()) {
        switch (v) {
            case PathVerb::move: cmds_.push_back(tvg::PathCommand::MoveTo); break;
            case PathVerb::line: cmds_.push_back(tvg::PathCommand::LineTo); break;
            case PathVerb::cubic: cmds_.push_back(tvg::PathCommand::CubicTo); break;
            case PathVerb::close: cmds_.push_back(tvg::PathCommand::Close); break;
        }
    }
    for (const Point& p : path.points()) {
        pts_.push_back({p.x, p.y});
    }
    shape->appendPath(cmds_.data(), static_cast<std::uint32_t>(cmds_.size()), pts_.data(),
                      static_cast<std::uint32_t>(pts_.size()));
}

/// Fills a rectangle.
void ThorvgPainter::fill_rect(const Rect& r, Color color, float radius) {
    if (r.empty() || color.a == 0) {
        return;
    }
    auto* s = tvg::Shape::gen();
    const float rad = std::clamp(radius, 0.0f, std::min(r.width, r.height) / 2);
    s->appendRect(r.x, r.y, r.width, r.height, rad, rad);
    set_fill(s, color);
    add(s);
}

/// Draws the border of a rectangle, inside the rectangle.
void ThorvgPainter::stroke_rect(const Rect& r, const Stroke& stroke, float radius) {
    const float half = stroke.width / 2;
    const Rect in = r.inset(half);
    if (in.width <= 0 || in.height <= 0 || stroke.color.a == 0) {
        return;
    }
    auto* s = tvg::Shape::gen();
    const float rad = std::clamp(radius - half, 0.0f, std::min(in.width, in.height) / 2);
    s->appendRect(in.x, in.y, in.width, in.height, rad, rad);
    apply_stroke(s, stroke);
    add(s);
}

/// Fills a circle.
void ThorvgPainter::fill_circle(Point center, float radius, Color color) {
    auto* s = tvg::Shape::gen();
    s->appendCircle(center.x, center.y, radius, radius);
    set_fill(s, color);
    add(s);
}

/// Draws the outline of a circle.
void ThorvgPainter::stroke_circle(Point center, float radius, const Stroke& stroke) {
    auto* s = tvg::Shape::gen();
    s->appendCircle(center.x, center.y, radius, radius);
    apply_stroke(s, stroke);
    add(s);
}

/// Draws an arc.
void ThorvgPainter::stroke_arc(Point center, float radius, float start_deg, float sweep_deg, const Stroke& stroke) {
    if (sweep_deg == 0) {
        return;
    }
    Path p;
    p.add_arc(center, radius, start_deg, sweep_deg);
    stroke_path(p, stroke);
}

/// Draws a straight line.
void ThorvgPainter::stroke_line(Point a, Point b, const Stroke& stroke) {
    auto* s = tvg::Shape::gen();
    s->moveTo(a.x, a.y);
    s->lineTo(b.x, b.y);
    apply_stroke(s, stroke);
    add(s);
}

/// Fills a path.
void ThorvgPainter::fill_path(const Path& path, Color color) {
    if (path.empty()) {
        return;
    }
    auto* s = tvg::Shape::gen();
    append(s, path);
    set_fill(s, color);
    add(s);
}

/// Draws the outline of a path.
void ThorvgPainter::stroke_path(const Path& path, const Stroke& stroke) {
    if (path.empty()) {
        return;
    }
    auto* s = tvg::Shape::gen();
    append(s, path);
    apply_stroke(s, stroke);
    add(s);
}

/// Draws shaped text: a cached bitmap when the text cache is on, otherwise the outlines of all glyphs as one shape.
void ThorvgPainter::draw_text(const TextRun& run, Point origin, Color color) {
    if (run.font == nullptr || run.glyphs.empty() || color.a == 0) {
        return;
    }
    if (text_cache_ == nullptr) {
        draw_text_outlines(run, origin, color);
        return;
    }
    // Round the origin to a quarter of a physical pixel. The bitmap holds the quarter offset, and the picture goes on
    // whole pixels, so ThorVG copies it without resampling.
    const float px = origin.x * scale_;
    const float py = origin.y * scale_;
    const float fx = std::floor(px);
    const float fy = std::floor(py);
    int sub_x = static_cast<int>(std::lround((px - fx) * 4.0f));
    int sub_y = static_cast<int>(std::lround((py - fy) * 4.0f));
    float base_x = fx;
    float base_y = fy;
    if (sub_x == 4) {
        sub_x = 0;
        base_x += 1;
    }
    if (sub_y == 4) {
        sub_y = 0;
        base_y += 1;
    }
    const TextCache::Bitmap* bitmap = text_cache_->get(run, color, scale_, sub_x, sub_y);
    if (bitmap == nullptr) {
        return;
    }
    auto* picture = tvg::Picture::gen();
    picture->load(bitmap->pixels.data(), static_cast<std::uint32_t>(bitmap->width),
                  static_cast<std::uint32_t>(bitmap->width), static_cast<std::uint32_t>(bitmap->height),
                  tvg::ColorSpace::ARGB8888, true);
    // The root scene scales by scale_, so these logical sizes come out as whole physical pixels.
    picture->size(static_cast<float>(bitmap->width) / scale_, static_cast<float>(bitmap->height) / scale_);
    picture->translate((base_x + static_cast<float>(bitmap->left)) / scale_,
                       (base_y + static_cast<float>(bitmap->top)) / scale_);
    add(picture);
}

/// Adds the outlines of a run as one shape.
void ThorvgPainter::draw_text_outlines(const TextRun& run, Point origin, Color color) {
    auto& font = const_cast<Font&>(*run.font);
    const float k = run.style.size / font.units_per_em();
    cmds_.clear();
    pts_.clear();
    for (const Glyph& g : run.glyphs) {
        const Path& outline = font.outline(g.id, run.style);
        for (PathVerb v : outline.verbs()) {
            switch (v) {
                case PathVerb::move: cmds_.push_back(tvg::PathCommand::MoveTo); break;
                case PathVerb::line: cmds_.push_back(tvg::PathCommand::LineTo); break;
                case PathVerb::cubic: cmds_.push_back(tvg::PathCommand::CubicTo); break;
                case PathVerb::close: cmds_.push_back(tvg::PathCommand::Close); break;
            }
        }
        const float gx = origin.x + g.x;
        const float gy = origin.y + g.y;
        for (const Point& p : outline.points()) {
            pts_.push_back({gx + p.x * k, gy - p.y * k});
        }
    }
    if (cmds_.empty()) {
        return;
    }
    auto* s = tvg::Shape::gen();
    s->appendPath(cmds_.data(), static_cast<std::uint32_t>(cmds_.size()), pts_.data(),
                  static_cast<std::uint32_t>(pts_.size()));
    set_fill(s, color);
    add(s);
}

/// Draws an image from the image cache. The corners of dest are rounded to whole physical pixels, so ThorVG copies the
/// cached pixels without resampling.
void ThorvgPainter::draw_image(const std::shared_ptr<const Image>& image, const Rect& dest, const ImageStyle& style) {
    if (!image || image->width <= 0 || image->height <= 0 ||
        image->pixels.size() != static_cast<std::size_t>(image->width) * static_cast<std::size_t>(image->height) ||
        dest.empty()) {
        return;
    }
    const float x0 = std::round(dest.x * scale_);
    const float y0 = std::round(dest.y * scale_);
    const float x1 = std::round(dest.right() * scale_);
    const float y1 = std::round(dest.bottom() * scale_);
    // 8192 physical pixels is more than any screen. The limit stops a wrong size from using gigabytes.
    constexpr float max_side = 8192;
    if (x1 - x0 < 1 || y1 - y0 < 1 || x1 - x0 > max_side || y1 - y0 > max_side) {
        return;
    }
    const int w = static_cast<int>(x1 - x0);
    const int h = static_cast<int>(y1 - y0);
    const ImageCache::Bitmap& bitmap = image_cache_->get(image, w, h, style, std::max(0.0f, style.radius) * scale_);
    auto* picture = tvg::Picture::gen();
    picture->load(bitmap.pixels.data(), static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(w),
                  static_cast<std::uint32_t>(h), tvg::ColorSpace::ARGB8888, true);
    // The pixels are at the final size, so the nearest pixel is the exact pixel.
    picture->filter(tvg::FilterMethod::Nearest);
    // The root scene scales by scale_, so these logical sizes come out as whole physical pixels.
    picture->size(static_cast<float>(w) / scale_, static_cast<float>(h) / scale_);
    picture->translate(x0 / scale_, y0 / scale_);
    add(picture);
}

/// Limits the drawing to a rectangle.
void ThorvgPainter::push_clip(const Rect& r) {
    auto* scene = tvg::Scene::gen();
    auto* clipper = tvg::Shape::gen();
    clipper->appendRect(r.x, r.y, std::max(0.0f, r.width), std::max(0.0f, r.height));
    scene->clip(clipper);
    stack_.back()->add(scene);
    stack_.push_back(scene);
}

/// Removes the last clip rectangle.
void ThorvgPainter::pop_clip() {
    if (stack_.size() > 1) {
        stack_.pop_back();
    }
}

// --- ImageCache --------------------------------------------------------------------------

/// Gives the cache of the calling thread. It is made at the first call.
ImageCache& ImageCache::for_this_thread() {
    thread_local ImageCache cache;
    return cache;
}

/// Gives the hash of a key with FNV-1a over its fields.
std::size_t ImageCache::KeyHash::operator()(const Key& k) const noexcept {
    std::uint64_t h = 14695981039346656037ull;
    /// Mixes one value into the hash.
    const auto mix = [&h](std::uint64_t v) {
        h ^= v;
        h *= 1099511628211ull;
    };
    mix(reinterpret_cast<std::uintptr_t>(k.image));
    mix(static_cast<std::uint64_t>(k.width));
    mix(static_cast<std::uint64_t>(k.height));
    mix(std::bit_cast<std::uint32_t>(k.x));
    mix(std::bit_cast<std::uint32_t>(k.y));
    mix(std::bit_cast<std::uint32_t>(k.area_width));
    mix(std::bit_cast<std::uint32_t>(k.area_height));
    mix(std::bit_cast<std::uint32_t>(k.radius));
    mix(static_cast<std::uint64_t>(k.sampling));
    return static_cast<std::size_t>(h);
}

/// Starts a frame, and removes bitmaps that are not needed.
void ImageCache::begin_frame() {
    ++frame_;
    /// Tells if a bitmap is old enough that no scene that is not rendered yet can use it.
    const auto old = [this](const Bitmap& b) { return b.last_frame + 2 < frame_; };
    std::erase_if(retired_, old);
    for (auto it = entries_.begin(); it != entries_.end();) {
        Bitmap& b = it->second.bitmap;
        if (old(b) && (it->second.source.expired() || bytes_ > max_bytes)) {
            bytes_ -= b.pixels.size() * sizeof(std::uint32_t);
            it = entries_.erase(it);
        } else {
            ++it;
        }
    }
}

/// Removes all bitmaps.
void ImageCache::clear() {
    entries_.clear();
    retired_.clear();
    bytes_ = 0;
}

/// Gives the bitmap of an image at a physical size, and scales the image the first time.
const ImageCache::Bitmap& ImageCache::get(const std::shared_ptr<const Image>& image, int width, int height,
                                          const ImageStyle& style, float radius) {
    const Key key{image.get(),         width,  height,        style.source.x, style.source.y, style.source.width,
                  style.source.height, radius, style.sampling};
    auto [it, added] = entries_.try_emplace(key);
    Entry& e = it->second;
    if (!added && e.source.lock() != image) {
        // The old image was freed, and a new one has the same address. A recent scene can still use the old pixels.
        bytes_ -= e.bitmap.pixels.size() * sizeof(std::uint32_t);
        retired_.push_back(std::move(e.bitmap));
        e.bitmap = Bitmap{};
        added = true;
    }
    if (added) {
        e.source = image;
        draw(*image, width, height, style, radius, e.bitmap);
        bytes_ += e.bitmap.pixels.size() * sizeof(std::uint32_t);
    }
    e.bitmap.last_frame = frame_;
    return e.bitmap;
}

/// Scales the image into a bitmap, and makes the pixels outside the round corners transparent.
void ImageCache::draw(const Image& image, int width, int height, const ImageStyle& style, float radius, Bitmap& out) {
    ++scales_;
    detail::scale_premultiplied(image, width, height, style.sampling, style.source, scratch_);
    out.width = width;
    out.height = height;
    out.pixels.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height));
    const float r = std::min(radius, static_cast<float>(std::min(width, height)) / 2);
    for (int y = 0; y < height; ++y) {
        // The distance of the pixel center from the center of the corner circle, on the y axis. 0 outside a corner.
        const float cy = static_cast<float>(y) + 0.5f;
        const float dy = std::max({0.0f, r - cy, cy - (static_cast<float>(height) - r)});
        for (int x = 0; x < width; ++x) {
            const std::size_t i =
                static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x);
            const float* p = scratch_.data() + i * 4;
            float cover = 1;
            if (dy > 0) {
                const float cx = static_cast<float>(x) + 0.5f;
                const float dx = std::max({0.0f, r - cx, cx - (static_cast<float>(width) - r)});
                if (dx > 0) {
                    cover = std::clamp(r - std::sqrt(dx * dx + dy * dy) + 0.5f, 0.0f, 1.0f);
                }
            }
            /// Rounds a premultiplied channel to 0 to 255.
            const auto channel = [cover](float v) {
                return static_cast<std::uint32_t>(std::clamp(v * cover + 0.5f, 0.0f, 255.0f));
            };
            out.pixels[i] = (channel(p[3]) << 24) | (channel(p[0]) << 16) | (channel(p[1]) << 8) | channel(p[2]);
        }
    }
}

// --- TextCache --------------------------------------------------------------------------

/// Gives the cache of the calling thread. It is made at the first call.
TextCache& TextCache::for_this_thread() {
    thread_local TextCache cache;
    return cache;
}

/// Starts the canvas that draws new bitmaps.
TextCache::TextCache() : canvas_(tvg::SwCanvas::gen()) {}

/// Frees the canvas.
TextCache::~TextCache() = default;

/// Gives the hash of a key with FNV-1a over its fields.
std::size_t TextCache::KeyHash::operator()(const Key& k) const noexcept {
    std::uint64_t h = 14695981039346656037ull;
    const auto mix = [&h](std::uint64_t v) {
        h ^= v;
        h *= 1099511628211ull;
    };
    mix(reinterpret_cast<std::uintptr_t>(k.font));
    mix(std::bit_cast<std::uint32_t>(k.size));
    mix(std::bit_cast<std::uint32_t>(k.weight));
    mix(std::bit_cast<std::uint32_t>(k.width));
    mix(std::bit_cast<std::uint32_t>(k.scale));
    mix(k.color);
    mix(static_cast<std::uint64_t>(k.sub));
    for (std::uint32_t v : k.glyphs) {
        mix(v);
    }
    return static_cast<std::size_t>(h);
}

/// Starts a frame, and removes old bitmaps when the cache is too large.
void TextCache::begin_frame() {
    ++frame_;
    // Glyph masks are small and few. A limit of 4 MB guards against a text with very many different glyphs.
    if (glyph_bytes_ > max_bytes / 4) {
        glyphs_.clear();
        glyph_bytes_ = 0;
    }
    if (bytes_ <= max_bytes) {
        return;
    }
    // Remove the bitmaps that the last two frames did not use. The bitmaps of those frames stay, even when the
    // cache is then still too large, because a scene that is not rendered yet can use them.
    for (auto it = entries_.begin(); it != entries_.end();) {
        if (it->second.last_frame + 2 < frame_) {
            bytes_ -= it->second.pixels.size() * sizeof(std::uint32_t);
            it = entries_.erase(it);
        } else {
            ++it;
        }
    }
}

/// Gives the bitmap of a run, and draws it the first time.
const TextCache::Bitmap* TextCache::get(const TextRun& run, Color color, float scale, int sub_x, int sub_y) {
    probe_.font = run.font;
    probe_.size = run.style.size;
    probe_.weight = run.style.weight;
    probe_.width = run.style.width;
    probe_.scale = scale;
    probe_.color = (std::uint32_t{color.r} << 24) | (std::uint32_t{color.g} << 16) | (std::uint32_t{color.b} << 8) |
                   std::uint32_t{color.a};
    probe_.sub = sub_x * 4 + sub_y;
    probe_.glyphs.clear();
    for (const Glyph& g : run.glyphs) {
        probe_.glyphs.push_back(g.id);
        probe_.glyphs.push_back(std::bit_cast<std::uint32_t>(g.x));
        probe_.glyphs.push_back(std::bit_cast<std::uint32_t>(g.y));
    }
    auto it = entries_.find(probe_);
    if (it == entries_.end()) {
        Bitmap b = draw(run, color, scale, sub_x, sub_y);
        bytes_ += b.pixels.size() * sizeof(std::uint32_t);
        it = entries_.emplace(probe_, std::move(b)).first;
    }
    it->second.last_frame = frame_;
    return it->second.pixels.empty() ? nullptr : &it->second;
}

/// Gives the hash of a glyph key with FNV-1a over its fields.
std::size_t TextCache::GlyphKeyHash::operator()(const GlyphKey& k) const noexcept {
    std::uint64_t h = 14695981039346656037ull;
    const auto mix = [&h](std::uint64_t v) {
        h ^= v;
        h *= 1099511628211ull;
    };
    mix(reinterpret_cast<std::uintptr_t>(k.font));
    mix(k.id);
    mix(std::bit_cast<std::uint32_t>(k.size));
    mix(std::bit_cast<std::uint32_t>(k.weight));
    mix(std::bit_cast<std::uint32_t>(k.width));
    mix(std::bit_cast<std::uint32_t>(k.scale));
    mix(static_cast<std::uint64_t>(k.sub));
    return static_cast<std::size_t>(h);
}

/// Gives the mask of a glyph. The first time, it fills the outline in white with ThorVG at the subpixel offset, and
/// keeps the alpha channel.
const TextCache::Mask& TextCache::glyph(const TextRun& run, std::uint32_t id, float scale, int sub_x, int sub_y) {
    const GlyphKey key{run.font, id, run.style.size, run.style.weight, run.style.width, scale, sub_x * 4 + sub_y};
    if (auto it = glyphs_.find(key); it != glyphs_.end()) {
        return it->second;
    }
    auto& font = const_cast<Font&>(*run.font);
    const float k = run.style.size / font.units_per_em() * scale;
    const float ox = static_cast<float>(sub_x) / 4.0f;
    const float oy = static_cast<float>(sub_y) / 4.0f;
    const Path& outline = font.outline(id, run.style);
    Mask m;
    if (outline.points().empty()) {
        return glyphs_.emplace(key, std::move(m)).first->second;
    }
    cmds_.clear();
    pts_.clear();
    for (PathVerb v : outline.verbs()) {
        switch (v) {
            case PathVerb::move: cmds_.push_back(tvg::PathCommand::MoveTo); break;
            case PathVerb::line: cmds_.push_back(tvg::PathCommand::LineTo); break;
            case PathVerb::cubic: cmds_.push_back(tvg::PathCommand::CubicTo); break;
            case PathVerb::close: cmds_.push_back(tvg::PathCommand::Close); break;
        }
    }
    float min_x = std::numeric_limits<float>::max();
    float min_y = std::numeric_limits<float>::max();
    float max_x = std::numeric_limits<float>::lowest();
    float max_y = std::numeric_limits<float>::lowest();
    for (const Point& p : outline.points()) {
        const float x = ox + p.x * k;
        const float y = oy - p.y * k;
        min_x = std::min(min_x, x);
        min_y = std::min(min_y, y);
        max_x = std::max(max_x, x);
        max_y = std::max(max_y, y);
        pts_.push_back({x, y});
    }
    // One pixel of margin on each side holds the anti-aliased edges.
    m.left = static_cast<int>(std::floor(min_x)) - 1;
    m.top = static_cast<int>(std::floor(min_y)) - 1;
    m.width = static_cast<int>(std::ceil(max_x)) + 1 - m.left;
    m.height = static_cast<int>(std::ceil(max_y)) + 1 - m.top;
    for (tvg::Point& p : pts_) {
        p.x -= static_cast<float>(m.left);
        p.y -= static_cast<float>(m.top);
    }
    const std::size_t count = static_cast<std::size_t>(m.width) * static_cast<std::size_t>(m.height);
    scratch_.assign(count, 0);
    auto* shape = tvg::Shape::gen();
    shape->appendPath(cmds_.data(), static_cast<std::uint32_t>(cmds_.size()), pts_.data(),
                      static_cast<std::uint32_t>(pts_.size()));
    shape->fill(255, 255, 255, 255);
    canvas_->target(scratch_.data(), static_cast<std::uint32_t>(m.width), static_cast<std::uint32_t>(m.width),
                    static_cast<std::uint32_t>(m.height), tvg::ColorSpace::ARGB8888);
    canvas_->add(shape);
    canvas_->update();
    canvas_->draw(true);
    canvas_->sync();
    canvas_->remove();
    m.coverage.resize(count);
    for (std::size_t i = 0; i < count; ++i) {
        m.coverage[i] = static_cast<std::uint8_t>(scratch_[i] >> 24);
    }
    glyph_bytes_ += count;
    return glyphs_.emplace(key, std::move(m)).first->second;
}

/// Puts a run together: places the glyph mask of each glyph at its rounded position, joins the coverage, and colors
/// it. Each glyph gets its own quarter-pixel position, so the spacing stays as HarfBuzz gave it.
TextCache::Bitmap TextCache::draw(const TextRun& run, Color color, float scale, int sub_x, int sub_y) {
    struct Placed {
        const Mask* mask;
        int x;
        int y;
    };
    std::vector<Placed> placed;
    placed.reserve(run.glyphs.size());
    const float ox = static_cast<float>(sub_x) / 4.0f;
    const float oy = static_cast<float>(sub_y) / 4.0f;
    int min_x = std::numeric_limits<int>::max();
    int min_y = std::numeric_limits<int>::max();
    int max_x = std::numeric_limits<int>::lowest();
    int max_y = std::numeric_limits<int>::lowest();
    for (const Glyph& g : run.glyphs) {
        const float gx = ox + g.x * scale;
        const float gy = oy + g.y * scale;
        float ix = std::floor(gx);
        float iy = std::floor(gy);
        int sx = static_cast<int>(std::lround((gx - ix) * 4.0f));
        int sy = static_cast<int>(std::lround((gy - iy) * 4.0f));
        if (sx == 4) {
            sx = 0;
            ix += 1;
        }
        if (sy == 4) {
            sy = 0;
            iy += 1;
        }
        const Mask& m = glyph(run, g.id, scale, sx, sy);
        if (m.coverage.empty()) {
            continue;
        }
        const int x = static_cast<int>(ix) + m.left;
        const int y = static_cast<int>(iy) + m.top;
        placed.push_back({&m, x, y});
        min_x = std::min(min_x, x);
        min_y = std::min(min_y, y);
        max_x = std::max(max_x, x + m.width);
        max_y = std::max(max_y, y + m.height);
    }
    Bitmap b;
    if (placed.empty()) {
        return b;
    }
    b.left = min_x;
    b.top = min_y;
    b.width = max_x - min_x;
    b.height = max_y - min_y;
    const std::size_t count = static_cast<std::size_t>(b.width) * static_cast<std::size_t>(b.height);
    coverage_.assign(count, 0);
    for (const Placed& p : placed) {
        for (int row = 0; row < p.mask->height; ++row) {
            const std::uint8_t* src = p.mask->coverage.data() + static_cast<std::size_t>(row * p.mask->width);
            std::uint8_t* dst = coverage_.data() + static_cast<std::size_t>((p.y - b.top + row) * b.width) +
                                static_cast<std::size_t>(p.x - b.left);
            for (int col = 0; col < p.mask->width; ++col) {
                // Join overlapping glyphs as two layers of coverage: a + m - a × m.
                const unsigned a = dst[col];
                const unsigned m = src[col];
                dst[col] = static_cast<std::uint8_t>(a + m - (a * m + 127) / 255);
            }
        }
    }
    b.pixels.resize(count);
    for (std::size_t i = 0; i < count; ++i) {
        // Premultiplied ARGB: each channel times the coverage times the alpha of the color.
        const unsigned alpha = (coverage_[i] * unsigned{color.a} + 127) / 255;
        const unsigned r = (unsigned{color.r} * alpha + 127) / 255;
        const unsigned g = (unsigned{color.g} * alpha + 127) / 255;
        const unsigned bl = (unsigned{color.b} * alpha + 127) / 255;
        b.pixels[i] = (alpha << 24) | (r << 16) | (g << 8) | bl;
    }
    return b;
}

}  // namespace dc::ui::detail
