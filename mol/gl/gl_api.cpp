#include <mol/gl/gl_api.h>

namespace cx::gl {
    namespace {
        Api table{};
        bool loaded = false;
    }

    bool Api::load(GetProcAddress get) {
        if (get == nullptr) {
            return false;
        }

        bool ok = true;

#define CX_GL_LOAD(fn)                                                                                                 \
    fn = reinterpret_cast<decltype(fn)>(get("gl" #fn));                                                               \
    if (fn == nullptr) {                                                                                              \
        ok = false;                                                                                                   \
    }

        CX_GL_LOAD(GenBuffers)
        CX_GL_LOAD(DeleteBuffers)
        CX_GL_LOAD(BindBuffer)
        CX_GL_LOAD(BufferData)
        CX_GL_LOAD(BufferSubData)
        CX_GL_LOAD(GenVertexArrays)
        CX_GL_LOAD(DeleteVertexArrays)
        CX_GL_LOAD(BindVertexArray)
        CX_GL_LOAD(VertexAttribPointer)
        CX_GL_LOAD(EnableVertexAttribArray)
        CX_GL_LOAD(DisableVertexAttribArray)
        CX_GL_LOAD(CreateShader)
        CX_GL_LOAD(ShaderSource)
        CX_GL_LOAD(CompileShader)
        CX_GL_LOAD(GetShaderiv)
        CX_GL_LOAD(GetShaderInfoLog)
        CX_GL_LOAD(DeleteShader)
        CX_GL_LOAD(CreateProgram)
        CX_GL_LOAD(AttachShader)
        CX_GL_LOAD(LinkProgram)
        CX_GL_LOAD(GetProgramiv)
        CX_GL_LOAD(GetProgramInfoLog)
        CX_GL_LOAD(DeleteProgram)
        CX_GL_LOAD(UseProgram)
        CX_GL_LOAD(GetUniformLocation)
        CX_GL_LOAD(Uniform1i)
        CX_GL_LOAD(Uniform2f)
        CX_GL_LOAD(GenTextures)
        CX_GL_LOAD(DeleteTextures)
        CX_GL_LOAD(BindTexture)
        CX_GL_LOAD(ActiveTexture)
        CX_GL_LOAD(TexImage2D)
        CX_GL_LOAD(TexSubImage2D)
        CX_GL_LOAD(TexParameteri)
        CX_GL_LOAD(PixelStorei)
        CX_GL_LOAD(Viewport)
        CX_GL_LOAD(Scissor)
        CX_GL_LOAD(Enable)
        CX_GL_LOAD(Disable)
        CX_GL_LOAD(BlendFunc)
        CX_GL_LOAD(BlendFuncSeparate)
        CX_GL_LOAD(Clear)
        CX_GL_LOAD(ClearColor)
        CX_GL_LOAD(DrawElements)
        CX_GL_LOAD(Finish)
        CX_GL_LOAD(GetError)
        CX_GL_LOAD(GetString)
        CX_GL_LOAD(GetIntegerv)
        CX_GL_LOAD(ReadPixels)
        CX_GL_LOAD(GenFramebuffers)
        CX_GL_LOAD(BindFramebuffer)
        CX_GL_LOAD(FramebufferTexture2D)
        CX_GL_LOAD(CheckFramebufferStatus)
        CX_GL_LOAD(DeleteFramebuffers)

#undef CX_GL_LOAD

        return ok;
    }

    bool Api::valid() const noexcept {
        // The renderer cannot do anything useful without these; checking all of
        // them again would just repeat `load`'s result.
        return GenBuffers != nullptr && BindVertexArray != nullptr && CreateProgram != nullptr && DrawElements != nullptr &&
               GenFramebuffers != nullptr && ReadPixels != nullptr;
    }

    Api& api() noexcept {
        return table;
    }

    bool available() noexcept {
        return loaded;
    }

    bool ensureLoaded(GetProcAddress get) noexcept {
        if (loaded) {
            return true;
        }

        loaded = table.load(get) && table.valid();

        return loaded;
    }
}
