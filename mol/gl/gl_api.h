#pragma once

#include <std/sys/types.h>

// Minimal, self-contained OpenGL 3.3-core / GLES-3 API surface.
//
// No system GL headers are included on purpose: the Windows target is built
// with mingw, which ships only the OpenGL 1.1 headers, while the native target
// must not depend on any particular GL loader. Every entry point is resolved
// through the context owner's *GetProcAddress, so the module links against no
// GL library by itself. Missing entry points make the API unavailable instead
// of crashing.

namespace cx::gl {
    using GetProcAddress = void* (*)(char const* name);

    using GLenum = u32;
    using GLbitfield = u32;
    using GLboolean = u8;
    using GLbyte = i8;
    using GLubyte = u8;
    using GLshort = i16;
    using GLushort = u16;
    using GLint = i32;
    using GLuint = u32;
    using GLsizei = i32;
    using GLfloat = float;
    using GLchar = char;
    using GLintptr = i64;
    using GLsizeiptr = i64;

    // Enums (GL names without the prefix; the loader needs stable values, not
    // macros that could collide with a real gl.h in another translation unit).
    inline constexpr GLenum Triangles = 0x0004;
    inline constexpr GLenum UnsignedInt = 0x1405;
    inline constexpr GLenum Float = 0x1406;
    inline constexpr GLenum ArrayBuffer = 0x8892;
    inline constexpr GLenum ElementArrayBuffer = 0x8893;
    inline constexpr GLenum DynamicDraw = 0x88E8;
    inline constexpr GLenum StaticDraw = 0x88E4;
    inline constexpr GLenum VertexShader = 0x8B31;
    inline constexpr GLenum FragmentShader = 0x8B30;
    inline constexpr GLenum CompileStatus = 0x8B81;
    inline constexpr GLenum LinkStatus = 0x8B82;
    inline constexpr GLenum InfoLogLength = 0x8B84;
    inline constexpr GLenum Texture2D = 0x0DE1;
    inline constexpr GLenum Texture0 = 0x84C0;
    inline constexpr GLenum R8 = 0x8229;
    inline constexpr GLenum Red = 0x1903;
    inline constexpr GLenum Rgba = 0x1908;
    inline constexpr GLenum Rgba8 = 0x8058;
    inline constexpr GLenum UnsignedByte = 0x1401;
    inline constexpr GLenum Nearest = 0x2600;
    inline constexpr GLenum Linear = 0x2601;
    inline constexpr GLenum TextureMagFilter = 0x2800;
    inline constexpr GLenum TextureMinFilter = 0x2801;
    inline constexpr GLenum TextureWrapS = 0x2802;
    inline constexpr GLenum TextureWrapT = 0x2803;
    inline constexpr GLenum ClampToEdge = 0x812F;
    inline constexpr GLenum UnpackAlignment = 0x0CF5;
    inline constexpr GLenum Framebuffer = 0x8D40;
    inline constexpr GLenum ColorAttachment0 = 0x8CE0;
    inline constexpr GLenum FramebufferComplete = 0x8CD5;
    inline constexpr GLenum Blend = 0x0BE2;
    inline constexpr GLenum SrcAlpha = 0x0302;
    inline constexpr GLenum OneMinusSrcAlpha = 0x0303;
    inline constexpr GLenum One = 0x0001;
    inline constexpr GLenum ScissorTest = 0x0C11;
    inline constexpr GLenum DepthTest = 0x0B71;
    inline constexpr GLenum ColorBufferBit = 0x4000;
    inline constexpr GLenum NoError = 0;
    inline constexpr GLenum Vendor = 0x1F00;
    inline constexpr GLenum Renderer = 0x1F01;
    inline constexpr GLenum Version = 0x1F02;
    inline constexpr GLenum MaxTextureSize = 0x0D33;

    struct Api {
        void (*GenBuffers)(GLsizei, GLuint*) = nullptr;
        void (*DeleteBuffers)(GLsizei, const GLuint*) = nullptr;
        void (*BindBuffer)(GLenum, GLuint) = nullptr;
        void (*BufferData)(GLenum, GLsizeiptr, const void*, GLenum) = nullptr;
        void (*BufferSubData)(GLenum, GLintptr, GLsizeiptr, const void*) = nullptr;
        void (*GenVertexArrays)(GLsizei, GLuint*) = nullptr;
        void (*DeleteVertexArrays)(GLsizei, const GLuint*) = nullptr;
        void (*BindVertexArray)(GLuint) = nullptr;
        void (*VertexAttribPointer)(GLuint, GLint, GLenum, GLboolean, GLsizei, const void*) = nullptr;
        void (*EnableVertexAttribArray)(GLuint) = nullptr;
        void (*DisableVertexAttribArray)(GLuint) = nullptr;
        GLuint (*CreateShader)(GLenum) = nullptr;
        void (*ShaderSource)(GLuint, GLsizei, const GLchar* const*, const GLint*) = nullptr;
        void (*CompileShader)(GLuint) = nullptr;
        void (*GetShaderiv)(GLuint, GLenum, GLint*) = nullptr;
        void (*GetShaderInfoLog)(GLuint, GLsizei, GLsizei*, GLchar*) = nullptr;
        void (*DeleteShader)(GLuint) = nullptr;
        GLuint (*CreateProgram)() = nullptr;
        void (*AttachShader)(GLuint, GLuint) = nullptr;
        void (*LinkProgram)(GLuint) = nullptr;
        void (*GetProgramiv)(GLuint, GLenum, GLint*) = nullptr;
        void (*GetProgramInfoLog)(GLuint, GLsizei, GLsizei*, GLchar*) = nullptr;
        void (*DeleteProgram)(GLuint) = nullptr;
        void (*UseProgram)(GLuint) = nullptr;
        GLint (*GetUniformLocation)(GLuint, const GLchar*) = nullptr;
        void (*Uniform1i)(GLint, GLint) = nullptr;
        void (*Uniform2f)(GLint, GLfloat, GLfloat) = nullptr;
        void (*GenTextures)(GLsizei, GLuint*) = nullptr;
        void (*DeleteTextures)(GLsizei, const GLuint*) = nullptr;
        void (*BindTexture)(GLenum, GLuint) = nullptr;
        void (*ActiveTexture)(GLenum) = nullptr;
        void (*TexImage2D)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*) = nullptr;
        void (*TexSubImage2D)(GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void*) = nullptr;
        void (*TexParameteri)(GLenum, GLenum, GLint) = nullptr;
        void (*PixelStorei)(GLenum, GLint) = nullptr;
        void (*Viewport)(GLint, GLint, GLsizei, GLsizei) = nullptr;
        void (*Scissor)(GLint, GLint, GLsizei, GLsizei) = nullptr;
        void (*Enable)(GLenum) = nullptr;
        void (*Disable)(GLenum) = nullptr;
        void (*BlendFunc)(GLenum, GLenum) = nullptr;
        void (*BlendFuncSeparate)(GLenum, GLenum, GLenum, GLenum) = nullptr;
        void (*Clear)(GLbitfield) = nullptr;
        void (*ClearColor)(GLfloat, GLfloat, GLfloat, GLfloat) = nullptr;
        void (*DrawElements)(GLenum, GLsizei, GLenum, const void*) = nullptr;
        void (*Finish)() = nullptr;
        GLenum (*GetError)() = nullptr;
        const GLubyte* (*GetString)(GLenum) = nullptr;
        void (*GetIntegerv)(GLenum, GLint*) = nullptr;
        void (*ReadPixels)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*) = nullptr;
        void (*GenFramebuffers)(GLsizei, GLuint*) = nullptr;
        void (*BindFramebuffer)(GLenum, GLuint) = nullptr;
        void (*FramebufferTexture2D)(GLenum, GLenum, GLenum, GLuint, GLint) = nullptr;
        GLenum (*CheckFramebufferStatus)(GLenum) = nullptr;
        void (*DeleteFramebuffers)(GLsizei, const GLuint*) = nullptr;

        // Resolves every entry point; false if any is missing (the renderer then
        // stays inert rather than calling a null pointer).
        bool load(GetProcAddress get);
        bool valid() const noexcept;
    };

    // The process-wide API table. `available()` is true only after a successful
    // load (and stays false for a null loader).
    Api& api() noexcept;
    bool available() noexcept;

    // Loads the table once (idempotent) and returns whether it is usable. This
    // is what a context owner calls after making a context current.
    bool ensureLoaded(GetProcAddress get) noexcept;
}
