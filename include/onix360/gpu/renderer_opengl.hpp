#pragma once

#include "onix360/gpu/renderer_interface.hpp"

#if defined(ONIX360_HAS_OPENGL_BACKEND)
#if defined(_WIN32)
#include <windows.h>
#endif
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#ifndef GL_MAJOR_VERSION
#define GL_MAJOR_VERSION 0x821B
#endif
#ifndef GL_MINOR_VERSION
#define GL_MINOR_VERSION 0x821C
#endif
#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif
// Windows SDK's legacy GL/gl.h may omit this OpenGL 1.2 pixel format token.
#ifndef GL_BGRA
#define GL_BGRA 0x80E1
#endif
#include <cstdint>
#include <vector>

namespace onix360::gpu {

// OpenGL 4.6 Core upload backend. The application must make a 4.6 Core
// context current before initialize(); context/window creation and swap
// presentation are handled by the platform window layer.
class OpenGLRendererBackend final : public IRendererBackend {
public:
    ~OpenGLRendererBackend() override { release(); }
    OpenGLRendererBackend() = default;
    OpenGLRendererBackend(const OpenGLRendererBackend&) = delete;
    OpenGLRendererBackend& operator=(const OpenGLRendererBackend&) = delete;

    [[nodiscard]] RendererBackend backend() const noexcept override {
        return RendererBackend::OpenGL;
    }

    [[nodiscard]] bool initialize(std::uint32_t width,
                                  std::uint32_t height) override {
        release();
        if (!glGetString(GL_VERSION) || width == 0 || height == 0 ||
            width > 1920 || height > 1080) return false;
        GLint major = 0, minor = 0;
        glGetIntegerv(GL_MAJOR_VERSION, &major);
        glGetIntegerv(GL_MINOR_VERSION, &minor);
        if (major < 4 || (major == 4 && minor < 6)) return false;
        while (glGetError() != GL_NO_ERROR) {}
        GLint previous_texture = 0;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous_texture);
        GLuint texture = 0;
        glGenTextures(1, &texture);
        if (!texture) return false;
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, static_cast<GLsizei>(width),
                     static_cast<GLsizei>(height), 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        const GLenum allocation_error = glGetError();
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previous_texture));
        if (allocation_error != GL_NO_ERROR) {
            glDeleteTextures(1, &texture);
            return false;
        }
        texture_ = texture;
        width_ = width;
        height_ = height;
        return true;
    }

    [[nodiscard]] bool present(RendererFrameView frame) override {
        if (!texture_ || frame.width != width_ || frame.height != height_ ||
            frame.pixels_argb32.size() != static_cast<std::size_t>(width_) * height_)
            return false;
        while (glGetError() != GL_NO_ERROR) {}
        GLint previous_texture = 0;
        GLint previous_unpack_alignment = 4;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous_texture);
        glGetIntegerv(GL_UNPACK_ALIGNMENT, &previous_unpack_alignment);
        glBindTexture(GL_TEXTURE_2D, texture_);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, static_cast<GLsizei>(width_),
                        static_cast<GLsizei>(height_), GL_BGRA, GL_UNSIGNED_BYTE,
                        frame.pixels_argb32.data());
        const GLenum upload_error = glGetError();
        glPixelStorei(GL_UNPACK_ALIGNMENT, previous_unpack_alignment);
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previous_texture));
        if (upload_error != GL_NO_ERROR) return false;
        ++present_count_;
        return true;
    }

    [[nodiscard]] GLuint texture() const noexcept { return texture_; }
    [[nodiscard]] std::uint64_t present_count() const noexcept { return present_count_; }

private:
    void release() noexcept {
        if (texture_) glDeleteTextures(1, &texture_);
        texture_ = 0;
        width_ = height_ = 0;
        present_count_ = 0;
    }
    GLuint texture_{};
    std::uint32_t width_{}, height_{};
    std::uint64_t present_count_{};
};

} // namespace onix360::gpu
#endif
