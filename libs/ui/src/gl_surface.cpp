// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "gl_surface.hpp"

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "platform/platform.hpp"
#include "thorvg_painter.hpp"

namespace dc::ui::detail {

#if defined(DC_THORVG_GL)

namespace {

// The GL constants that the surface uses, from the OpenGL 3.3 specification.
constexpr unsigned int gl_rgba = 0x1908;
constexpr unsigned int gl_unsigned_byte = 0x1401;
constexpr unsigned int gl_pack_alignment = 0x0D05;
constexpr unsigned int gl_read_framebuffer = 0x8CA8;
constexpr unsigned int gl_back = 0x0405;
constexpr unsigned int gl_renderer = 0x1F01;

using ReadPixelsFn = void (*)(int, int, int, int, unsigned int, unsigned int, void*);
using PixelStoreiFn = void (*)(unsigned int, int);
using BindFramebufferFn = void (*)(unsigned int, unsigned int);
using ReadBufferFn = void (*)(unsigned int);
using GetStringFn = const unsigned char* (*)(unsigned int);

/// Gives a GL function of the context as a pointer of type F, or nullptr.
template <class F>
F gl_function(GlContext& context, const char* name) {
    void* p = context.proc_address(name);
    F fn = nullptr;
    static_assert(sizeof(fn) == sizeof(p));
    std::memcpy(&fn, &p, sizeof(fn));
    return fn;
}

}  // namespace

/// The ThorVG GL canvas, the painter and the GL functions for read_pixels.
struct GlSurface::Impl {
    GlContext* context{nullptr};
    ThorvgEngine engine;
    std::unique_ptr<tvg::GlCanvas> canvas;
    ThorvgPainter painter;
    /// The scene of the last frame. It stays until the next frame is updated, so that the GL engine keeps the
    /// textures of the images that both frames show, and does not upload them again.
    tvg::Scene* last{nullptr};
    ReadPixelsFn read_pixels{nullptr};
    PixelStoreiFn pixel_storei{nullptr};
    BindFramebufferFn bind_framebuffer{nullptr};
    ReadBufferFn read_buffer{nullptr};
    std::string device;
    float scale{1};
    int width{0};
    int height{0};

    /// Points the canvas at the default frame buffer with the current size.
    bool target() {
        return canvas->target(nullptr, context->tvg_surface(), context->tvg_context(), 0,
                              static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height),
                              tvg::ColorSpace::ABGR8888S) == tvg::Result::Success;
    }
};

/// Makes the context current, makes a ThorVG GL canvas and points it at the window.
Result<std::unique_ptr<GlSurface>> GlSurface::create(GlContext& context, int width, int height, float scale) {
    if (!context.make_current()) {
        return fail(ErrorCode::unsupported, "Cannot make the OpenGL context current.");
    }
    auto impl = std::make_unique<Impl>();
    impl->context = &context;
    impl->scale = scale;
    impl->width = width;
    impl->height = height;
    impl->canvas.reset(tvg::GlCanvas::gen());
    if (!impl->canvas) {
        return fail(ErrorCode::unsupported, "ThorVG cannot start its OpenGL engine with this driver.");
    }
    if (!impl->target()) {
        return fail(ErrorCode::unsupported, "ThorVG cannot draw into the OpenGL window.");
    }
    impl->read_pixels = gl_function<ReadPixelsFn>(context, "glReadPixels");
    impl->pixel_storei = gl_function<PixelStoreiFn>(context, "glPixelStorei");
    impl->bind_framebuffer = gl_function<BindFramebufferFn>(context, "glBindFramebuffer");
    impl->read_buffer = gl_function<ReadBufferFn>(context, "glReadBuffer");
    if (auto get_string = gl_function<GetStringFn>(context, "glGetString")) {
        if (const unsigned char* name = get_string(gl_renderer)) {
            impl->device = reinterpret_cast<const char*>(name);
        }
    }
    return std::unique_ptr<GlSurface>(new GlSurface(std::move(impl)));
}

/// Frees the scene and the canvas while the context is current.
GlSurface::~GlSurface() {
    impl_->context->make_current();
    if (tvg::Scene* left = impl_->painter.finish()) {
        tvg::Paint::rel(left);
    }
    if (impl_->last != nullptr) {
        impl_->last->unref();
    }
    impl_->canvas.reset();
}

/// Points the canvas at the new size.
void GlSurface::resize(int width, int height, float scale) {
    impl_->scale = scale;
    if (width == impl_->width && height == impl_->height) {
        return;
    }
    impl_->width = width;
    impl_->height = height;
    impl_->context->make_current();
    impl_->target();
}

/// Starts a frame.
Painter& GlSurface::begin() {
    impl_->painter.begin(impl_->scale);
    return impl_->painter;
}

/// Renders the scene with the GL engine, and swaps the buffers when present is true.
void GlSurface::end(bool present) {
    tvg::Scene* scene = impl_->painter.finish();
    if (scene == nullptr) {
        return;
    }
    impl_->context->make_current();
    tvg::GlCanvas& c = *impl_->canvas;
    c.remove();
    c.add(scene);
    c.update();
    if (impl_->last != nullptr) {
        impl_->last->unref();  // Frees the last scene now: the update above took the textures that it still needs.
    }
    c.draw(true);
    c.sync();
    scene->ref();
    c.remove();
    impl_->last = scene;
    if (present) {
        impl_->context->swap_buffers();
    }
}

/// Reads the back buffer of the default frame buffer, and turns the rows so that the first row is the top.
Image GlSurface::read_pixels() const {
    Image img;
    if (impl_->read_pixels == nullptr || impl_->bind_framebuffer == nullptr) {
        return img;
    }
    impl_->context->make_current();
    const int w = impl_->width;
    const int h = impl_->height;
    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
    impl_->bind_framebuffer(gl_read_framebuffer, 0);
    if (impl_->read_buffer != nullptr) {
        impl_->read_buffer(gl_back);
    }
    if (impl_->pixel_storei != nullptr) {
        impl_->pixel_storei(gl_pack_alignment, 1);
    }
    impl_->read_pixels(0, 0, w, h, gl_rgba, gl_unsigned_byte, rgba.data());
    img.width = w;
    img.height = h;
    img.pixels.resize(static_cast<std::size_t>(w) * static_cast<std::size_t>(h));
    for (int y = 0; y < h; ++y) {
        const std::uint8_t* row = rgba.data() + static_cast<std::size_t>(h - 1 - y) * static_cast<std::size_t>(w) * 4;
        for (int x = 0; x < w; ++x) {
            const std::uint8_t* p = row + static_cast<std::size_t>(x) * 4;
            img.pixels[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)] = {
                p[0], p[1], p[2], p[3]};
        }
    }
    return img;
}

#else

/// The GL surface state. This build has no GL engine, so it is empty.
struct GlSurface::Impl {
    std::string device;
    int width{0};
    int height{0};
};

/// Fails, because this build has no ThorVG GL engine.
Result<std::unique_ptr<GlSurface>> GlSurface::create(GlContext&, int, int, float) {
    return fail(ErrorCode::unsupported, "This build of dc_ui has no OpenGL engine.");
}

/// Frees nothing.
GlSurface::~GlSurface() = default;

/// Does nothing.
void GlSurface::resize(int, int, float) {}

/// Is never called, because create fails.
Painter& GlSurface::begin() {
    std::abort();
}

/// Does nothing.
void GlSurface::end(bool) {}

/// Gives an empty image.
Image GlSurface::read_pixels() const {
    return {};
}

#endif

/// Stores the state.
GlSurface::GlSurface(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

/// Gives the width in physical pixels.
int GlSurface::width() const noexcept {
    return impl_->width;
}

/// Gives the height in physical pixels.
int GlSurface::height() const noexcept {
    return impl_->height;
}

/// Gives the GL_RENDERER string of the driver.
const std::string& GlSurface::device() const noexcept {
    return impl_->device;
}

/// Looks for the names of the CPU drivers of Mesa, SwiftShader, Windows and macOS in the GL_RENDERER string.
bool GlSurface::is_software(const std::string& device) noexcept {
    for (const char* name : {"llvmpipe", "softpipe", "SwiftShader", "Software Rasterizer", "GDI Generic",
                             "Microsoft Basic Render", "Apple Software Renderer"}) {
        if (device.find(name) != std::string::npos) {
            return true;
        }
    }
    return false;
}

}  // namespace dc::ui::detail
