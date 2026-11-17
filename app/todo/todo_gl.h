#pragma once

#include <mol/gl/egl_surface.h>

#include <mol/paint/canvas.h>
#include <mol/paint/draw_list.h>
#include <mol/paint/geom.h>
#include <mol/text/text.h>

#include <std/lib/buffer.h>
#include <std/sys/types.h>

#if CX_EGL_SURFACE_COMPILED_IN
#include <mol/gl/renderer.h>
#endif

// The GL side of the todo slice: an offscreen EGL surface with an FBO, used by
// `--compare` and the GL half of `--bench4k`. On a build without EGL headers
// (the Windows target) `compiledIn()` is false and nothing here links GL.
namespace todo_gl {
    inline bool compiledIn() noexcept {
        return CX_EGL_SURFACE_COMPILED_IN != 0;
    }

#if CX_EGL_SURFACE_COMPILED_IN
    struct GlTarget {
        cx::gl::EglSurface surface;
        cx::gl::GlRenderer renderer;
        stl::Buffer rgba;
        i32 width = 0;
        i32 height = 0;

        bool init(i32 w, i32 h) noexcept {
            width = w;
            height = h;
            if (!surface.init(w, h)) {
                return false;
            }
            if (!renderer.init(surface)) {
                return false;
            }
            rgba.grow(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);

            return true;
        }

        void clear(cx::Color color) noexcept {
            cx::gl::Api& gl = cx::gl::api();
            gl.BindFramebuffer(cx::gl::Framebuffer, surface.framebuffer());
            gl.Viewport(0, 0, width, height);
            gl.ClearColor(static_cast<float>(color.r) / 255.0f, static_cast<float>(color.g) / 255.0f, static_cast<float>(color.b) / 255.0f, static_cast<float>(color.a) / 255.0f);
            gl.Clear(cx::gl::ColorBufferBit);
        }

        void draw(cx::DrawList const& list) noexcept {
            renderer.draw(list);
        }

        void finish() noexcept {
            cx::gl::api().Finish();
        }

        bool read() noexcept {
            return surface.readPixels(static_cast<u8*>(rgba.mutData()));
        }

        // Top-left window coordinates; the FBO is read bottom-up.
        cx::Color pixel(i32 x, i32 y) const noexcept {
            const u8* row = static_cast<const u8*>(rgba.data()) + static_cast<size_t>(height - 1 - y) * static_cast<size_t>(width) * 4u;
            const u8* px = row + static_cast<size_t>(x) * 4u;

            return cx::Color{px[0], px[1], px[2], px[3]};
        }
    };
#endif
}
