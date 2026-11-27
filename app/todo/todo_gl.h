#pragma once

#include <mol/gl/egl_surface.h>
#include <mol/gl/surface.h>

#include <mol/paint/canvas.h>
#include <mol/paint/draw_list.h>
#include <mol/paint/geom.h>
#include <mol/text/text.h>

#include <std/lib/buffer.h>
#include <std/sys/types.h>

#include <mol/host/sdl3_gl.h>

#if defined(_WIN32)
#include <mol/host/win32_gl.h>
#endif

#if defined(_WIN32) || CX_SDL_GL_COMPILED_IN || CX_EGL_SURFACE_COMPILED_IN
#define CX_TODO_GL 1
#else
#define CX_TODO_GL 0
#endif

#if CX_TODO_GL
#include <mol/gl/renderer.h>
#endif

// The GL side of the todo slice: an offscreen surface with an FBO, used by
// `--compare` and the GL half of `--bench4k`. On Linux it is an EGL surfaceless
// GLES context ("gl"); on Windows a hidden-window WGL 3.3-core context
// ("win32+gl"). A build with neither keeps `compiledIn()` false and links
// nothing GL.
namespace todo_gl {
    inline bool compiledIn() noexcept {
        return CX_TODO_GL != 0;
    }

    inline char const* rendererName() noexcept {
#if defined(_WIN32)
        return "win32+gl";
#elif CX_SDL_GL_COMPILED_IN
        return "sdl+gl";
#else
        return "gl";
#endif
    }

#if CX_TODO_GL
#if defined(_WIN32)
    using PlatformSurface = cx::Win32GlSurface;
#elif CX_SDL_GL_COMPILED_IN
    using PlatformSurface = cx::Sdl3GlSurface;
#else
    using PlatformSurface = cx::gl::EglSurface;
#endif

    struct GlTarget {
        PlatformSurface surface;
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

        // Renderer identity for the comparison line, with the host part the GL
        // backend itself does not know ("sdl+gl", "win32+gl").
        char const* rendererName() const noexcept {
            return todo_gl::rendererName();
        }

        // Backend report for the shared comparison line: the GL version string,
        // and (no GL failure reason: init either has a context or fails outright).
        char const* versionString() const noexcept {
            return surface.versionString();
        }

        char const* reason() const noexcept {
            return "no GL context";
        }

        // GL has no path choice, so the shared comparison line gains nothing:
        // the field is appended unconditionally by the shared body.
        char const* extraSummary() const noexcept {
            return "";
        }

        // The dump is a Vulkan-path tool (the two-path byte comparison); the GL
        // target has no such second path.
        bool writePixels(stl::StringView) const noexcept {
            return false;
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
