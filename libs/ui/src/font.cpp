// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/ui/font.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <unordered_map>

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_MULTIPLE_MASTERS_H
#include FT_OUTLINE_H
#include <hb.h>

#include "embedded_font.hpp"

namespace dc::ui {

namespace {

/// The most shaped runs in each of the two generations of the run cache.
constexpr std::size_t kMaxRuns = 4096;

/// The most glyph outlines that the cache keeps. When it is full, the cache is emptied.
constexpr std::size_t kMaxOutlines = 8192;

/// Makes a four-letter OpenType tag.
constexpr std::uint32_t make_tag(char a, char b, char c, char d) noexcept {
    return (static_cast<std::uint32_t>(a) << 24) | (static_cast<std::uint32_t>(b) << 16) |
           (static_cast<std::uint32_t>(c) << 8) | static_cast<std::uint32_t>(d);
}

constexpr std::uint32_t kWeightTag = make_tag('w', 'g', 'h', 't');
constexpr std::uint32_t kWidthTag = make_tag('w', 'd', 't', 'h');

/// The state for FT_Outline_Decompose: the path to fill.
struct OutlineSink {
    Path* path;
    bool open{false};
};

/// Gives a FreeType point as a path point.
Point to_point(const FT_Vector* v) noexcept {
    return {static_cast<float>(v->x), static_cast<float>(v->y)};
}

/// Starts a new contour. FreeType callback.
int sink_move(const FT_Vector* to, void* user) {
    auto* s = static_cast<OutlineSink*>(user);
    if (s->open) {
        s->path->close();
    }
    s->path->move_to(to_point(to));
    s->open = true;
    return 0;
}

/// Adds a line. FreeType callback.
int sink_line(const FT_Vector* to, void* user) {
    static_cast<OutlineSink*>(user)->path->line_to(to_point(to));
    return 0;
}

/// Adds a quadratic curve. FreeType callback.
int sink_conic(const FT_Vector* control, const FT_Vector* to, void* user) {
    static_cast<OutlineSink*>(user)->path->quad_to(to_point(control), to_point(to));
    return 0;
}

/// Adds a cubic curve. FreeType callback.
int sink_cubic(const FT_Vector* c1, const FT_Vector* c2, const FT_Vector* to, void* user) {
    static_cast<OutlineSink*>(user)->path->cubic_to(to_point(c1), to_point(c2), to_point(to));
    return 0;
}

/// Appends the bytes of a value to a string, to make a cache key.
template <class T>
void append_bytes(std::string& key, const T& v) {
    char buf[sizeof(T)];
    std::memcpy(buf, &v, sizeof(T));
    key.append(buf, sizeof(T));
}

}  // namespace

/// The FreeType and HarfBuzz state of a font.
struct Font::Impl {
    /// One variable-font axis.
    struct VarAxis {
        std::uint32_t tag{0};
        float min{0};
        float def{0};
        float max{0};
    };

    /// One weight and width: the HarfBuzz font and the FreeType coordinates.
    struct Instance {
        hb_font_t* font{nullptr};
        std::vector<FT_Fixed> coords;
    };

    std::vector<std::byte> data;
    FT_Library library{nullptr};
    FT_Face face{nullptr};
    hb_blob_t* blob{nullptr};
    hb_face_t* hb_face{nullptr};
    float upem{1000};
    std::vector<VarAxis> axes;
    std::unordered_map<std::uint32_t, Instance> instances;
    std::uint32_t current_instance{0xFFFFFFFFu};
    std::unordered_map<std::uint64_t, Path> outlines;
    std::unordered_map<std::string, TextRun> runs;
    /// The generation before runs. A run that is used again moves back to runs. A reference to a run stays valid
    /// until kMaxRuns more runs were shaped, because moving a map keeps its elements in place.
    std::unordered_map<std::string, TextRun> old_runs;

    /// Frees the FreeType and HarfBuzz objects.
    ~Impl() {
        for (auto& [key, inst] : instances) {
            hb_font_destroy(inst.font);
        }
        hb_face_destroy(hb_face);
        hb_blob_destroy(blob);
        if (face != nullptr) {
            FT_Done_Face(face);
        }
        if (library != nullptr) {
            FT_Done_FreeType(library);
        }
    }

    /// Gives the value of an axis for a style, clamped to the range of the font.
    [[nodiscard]] float axis_value(const VarAxis& a, const TextStyle& style) const noexcept {
        float v = a.def;
        if (a.tag == kWeightTag) {
            v = style.weight;
        } else if (a.tag == kWidthTag) {
            v = style.width;
        }
        return std::clamp(std::round(v), a.min, a.max);
    }

    /// Gives the cache key of the instance for a style.
    [[nodiscard]] std::uint32_t instance_key(const TextStyle& style) const noexcept {
        const auto w = static_cast<std::uint32_t>(std::clamp(std::round(style.weight), 1.0f, 1000.0f));
        const auto d = static_cast<std::uint32_t>(std::clamp(std::round(style.width), 1.0f, 1000.0f));
        return (w << 16) | d;
    }

    /// Gives the instance for a style, and makes it the first time.
    Instance& instance(const TextStyle& style) {
        const std::uint32_t key = instance_key(style);
        auto it = instances.find(key);
        if (it != instances.end()) {
            return it->second;
        }
        Instance inst;
        inst.font = hb_font_create(hb_face);
        hb_font_set_scale(inst.font, static_cast<int>(upem), static_cast<int>(upem));
        std::vector<hb_variation_t> vars;
        for (const VarAxis& a : axes) {
            const float v = axis_value(a, style);
            vars.push_back({a.tag, v});
            inst.coords.push_back(static_cast<FT_Fixed>(std::lround(v * 65536.0f)));
        }
        if (!vars.empty()) {
            hb_font_set_variations(inst.font, vars.data(), static_cast<unsigned>(vars.size()));
        }
        return instances.emplace(key, std::move(inst)).first->second;
    }

    /// Sets the FreeType face to the coordinates of a style.
    void use_instance(const TextStyle& style) {
        const std::uint32_t key = instance_key(style);
        if (key == current_instance) {
            return;
        }
        Instance& inst = instance(style);
        if (!inst.coords.empty()) {
            FT_Set_Var_Design_Coordinates(face, static_cast<FT_UInt>(inst.coords.size()), inst.coords.data());
        }
        current_instance = key;
    }
};

/// Makes a font from its state.
Font::Font(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

/// Frees the font.
Font::~Font() = default;

/// Loads a font from the bytes of a TrueType or OpenType file.
Result<std::shared_ptr<Font>> Font::load(std::span<const std::byte> data) {
    auto impl = std::make_unique<Impl>();
    impl->data.assign(data.begin(), data.end());
    if (FT_Init_FreeType(&impl->library) != 0) {
        return fail(ErrorCode::internal, "FreeType did not start");
    }
    const auto* bytes = reinterpret_cast<const FT_Byte*>(impl->data.data());
    if (FT_New_Memory_Face(impl->library, bytes, static_cast<FT_Long>(impl->data.size()), 0, &impl->face) != 0) {
        return fail(ErrorCode::parse, "The data is not a font that FreeType can read");
    }
    if (!FT_IS_SCALABLE(impl->face)) {
        return fail(ErrorCode::unsupported, "The font has no outlines");
    }
    impl->upem = static_cast<float>(impl->face->units_per_EM);

    FT_MM_Var* mm = nullptr;
    if (FT_HAS_MULTIPLE_MASTERS(impl->face) && FT_Get_MM_Var(impl->face, &mm) == 0) {
        for (FT_UInt i = 0; i < mm->num_axis; ++i) {
            const FT_Var_Axis& a = mm->axis[i];
            impl->axes.push_back({static_cast<std::uint32_t>(a.tag), static_cast<float>(a.minimum) / 65536.0f,
                                  static_cast<float>(a.def) / 65536.0f, static_cast<float>(a.maximum) / 65536.0f});
        }
        FT_Done_MM_Var(impl->library, mm);
    }

    impl->blob = hb_blob_create(reinterpret_cast<const char*>(impl->data.data()),
                                static_cast<unsigned>(impl->data.size()), HB_MEMORY_MODE_READONLY, nullptr, nullptr);
    impl->hb_face = hb_face_create(impl->blob, 0);
    return std::shared_ptr<Font>(new Font(std::move(impl)));
}

/// Gives the font that comes with dc_ui: Archivo.
std::shared_ptr<Font> Font::builtin() {
    static const std::shared_ptr<Font> font = [] {
        const auto bytes = std::as_bytes(std::span(detail::archivo_ttf, detail::archivo_ttf_size));
        auto r = load(bytes);
        return r.ok() ? std::move(r).value() : std::shared_ptr<Font>{};
    }();
    return font;
}

/// Shapes one line of UTF-8 text. The result is cached.
const TextRun& Font::shape(std::string_view utf8, const TextStyle& style) {
    std::string key(utf8);
    key.push_back('\0');
    append_bytes(key, style.size);
    append_bytes(key, style.weight);
    append_bytes(key, style.width);
    key.push_back(style.tabular ? '1' : '0');
    if (auto it = impl_->runs.find(key); it != impl_->runs.end()) {
        return it->second;
    }
    if (impl_->runs.size() >= kMaxRuns) {
        impl_->old_runs = std::move(impl_->runs);
        impl_->runs = {};
    }
    if (auto it = impl_->old_runs.find(key); it != impl_->old_runs.end()) {
        // Move the node, not the run, so that references to the run stay valid.
        auto node = impl_->old_runs.extract(it);
        return impl_->runs.insert(std::move(node)).position->second;
    }

    Impl::Instance& inst = impl_->instance(style);
    hb_buffer_t* buf = hb_buffer_create();
    hb_buffer_add_utf8(buf, utf8.data(), static_cast<int>(utf8.size()), 0, static_cast<int>(utf8.size()));
    hb_buffer_guess_segment_properties(buf);
    hb_feature_t tnum{};
    tnum.tag = HB_TAG('t', 'n', 'u', 'm');
    tnum.value = 1;
    tnum.start = HB_FEATURE_GLOBAL_START;
    tnum.end = HB_FEATURE_GLOBAL_END;
    hb_shape(inst.font, buf, style.tabular ? &tnum : nullptr, style.tabular ? 1u : 0u);

    unsigned count = 0;
    const hb_glyph_info_t* info = hb_buffer_get_glyph_infos(buf, &count);
    const hb_glyph_position_t* pos = hb_buffer_get_glyph_positions(buf, &count);
    const float scale = style.size / impl_->upem;

    TextRun run;
    run.font = this;
    run.style = style;
    run.glyphs.reserve(count);
    float pen = 0;
    for (unsigned i = 0; i < count; ++i) {
        run.glyphs.push_back({info[i].codepoint, (pen + static_cast<float>(pos[i].x_offset)) * scale,
                              -static_cast<float>(pos[i].y_offset) * scale, info[i].cluster,
                              static_cast<float>(pos[i].x_advance) * scale});
        pen += static_cast<float>(pos[i].x_advance);
    }
    hb_buffer_destroy(buf);
    run.width = pen * scale;
    run.ascent = ascent(style.size);
    run.descent = descent(style.size);
    return impl_->runs.emplace(std::move(key), std::move(run)).first->second;
}

/// Gives the outline of a glyph in font units. The y axis goes up. The result is cached.
const Path& Font::outline(std::uint32_t glyph, const TextStyle& style) {
    const std::uint64_t key = (static_cast<std::uint64_t>(impl_->instance_key(style)) << 32) | glyph;
    if (auto it = impl_->outlines.find(key); it != impl_->outlines.end()) {
        return it->second;
    }
    if (impl_->outlines.size() >= kMaxOutlines) {
        impl_->outlines.clear();
    }
    impl_->use_instance(style);
    Path path;
    if (FT_Load_Glyph(impl_->face, glyph, FT_LOAD_NO_SCALE | FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP) == 0 &&
        impl_->face->glyph->format == FT_GLYPH_FORMAT_OUTLINE) {
        FT_Outline_Funcs funcs{};
        funcs.move_to = sink_move;
        funcs.line_to = sink_line;
        funcs.conic_to = sink_conic;
        funcs.cubic_to = sink_cubic;
        OutlineSink sink{&path};
        FT_Outline_Decompose(&impl_->face->glyph->outline, &funcs, &sink);
        if (sink.open) {
            path.close();
        }
    }
    return impl_->outlines.emplace(key, std::move(path)).first->second;
}

/// Gives the number of font units in one em.
float Font::units_per_em() const noexcept {
    return impl_->upem;
}

/// Gives the distance from the baseline to the top of a line, in logical pixels.
float Font::ascent(float size) const noexcept {
    return static_cast<float>(impl_->face->ascender) * size / impl_->upem;
}

/// Gives the distance from the baseline to the bottom of a line, in logical pixels.
float Font::descent(float size) const noexcept {
    return -static_cast<float>(impl_->face->descender) * size / impl_->upem;
}

/// Gives the number of shaped runs and glyph outlines in the caches.
std::size_t Font::cache_size() const noexcept {
    return impl_->runs.size() + impl_->old_runs.size() + impl_->outlines.size();
}

/// Removes all shaped runs and glyph outlines from the caches.
void Font::clear_cache() noexcept {
    impl_->runs.clear();
    impl_->old_runs.clear();
    impl_->outlines.clear();
}

}  // namespace dc::ui
