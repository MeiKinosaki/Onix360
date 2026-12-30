#pragma once

#include "onix360/gpu/renderer_interface.hpp"

#if defined(ONIX360_HAS_OPENGL_BACKEND)
#if defined(_WIN32)
#include <windows.h>
#endif
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>
#ifndef GL_MAJOR_VERSION
#define GL_MAJOR_VERSION 0x821B
#endif
#ifndef GL_MINOR_VERSION
#define GL_MINOR_VERSION 0x821C
#endif
#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif
#include <cstdint>
#include <vector>

#if !defined(_WIN32)
#define gl_gen_vertex_arrays_ glGenVertexArrays
#define gl_bind_vertex_array_ glBindVertexArray
#define gl_create_shader_ glCreateShader
#define gl_shader_source_ glShaderSource
#define gl_compile_shader_ glCompileShader
#define gl_get_shader_iv_ glGetShaderiv
#define gl_delete_shader_ glDeleteShader
#define gl_create_program_ glCreateProgram
#define gl_attach_shader_ glAttachShader
#define gl_link_program_ glLinkProgram
#define gl_get_program_iv_ glGetProgramiv
#define gl_delete_program_ glDeleteProgram
#define gl_use_program_ glUseProgram
#define gl_get_uniform_location_ glGetUniformLocation
#define gl_uniform_1i_ glUniform1i
#define gl_active_texture_ glActiveTexture
#define gl_draw_arrays_ glDrawArrays
#endif

namespace onix360::gpu {

// OpenGL 4.6 Core renderer with an optional native Win32 WGL context and
// textured full-frame presentation. Xenos shader translation remains separate.
class OpenGLRendererBackend final : public IRendererBackend {
public:
    ~OpenGLRendererBackend() override { release(); release_window_context(); }
    OpenGLRendererBackend() = default;
    OpenGLRendererBackend(const OpenGLRendererBackend&) = delete;
    OpenGLRendererBackend& operator=(const OpenGLRendererBackend&) = delete;

    [[nodiscard]] RendererBackend backend() const noexcept override {
        return RendererBackend::OpenGL;
    }

#if defined(_WIN32)
    [[nodiscard]] bool initialize_for_window(HWND window, std::uint32_t width,
                                             std::uint32_t height) {
        if (!window || !create_window_context(window)) return false;
        if (initialize(width, height)) return true;
        release_window_context();
        return false;
    }

    [[nodiscard]] bool resize(std::uint32_t width, std::uint32_t height) {
        if (!texture_ || width == 0 || height == 0 || width > 1920 || height > 1080)
            return false;
        glBindTexture(GL_TEXTURE_2D, texture_);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, static_cast<GLsizei>(width),
                     static_cast<GLsizei>(height), 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        if (glGetError() != GL_NO_ERROR) return false;
        width_ = width;
        height_ = height;
        return true;
    }

    [[nodiscard]] bool has_window_context() const noexcept { return context_ != nullptr; }
#endif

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
        if (!initialize_draw_pipeline()) {
            release();
            return false;
        }
        return true;
    }

    [[nodiscard]] bool present(RendererFrameView frame) override {
        if (!texture_ || frame.width != width_ || frame.height != height_ ||
            frame.rgba8.size() != static_cast<std::size_t>(width_) * height_)
            return false;
        while (glGetError() != GL_NO_ERROR) {}
        GLint previous_texture = 0;
        GLint previous_unpack_alignment = 4;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous_texture);
        glGetIntegerv(GL_UNPACK_ALIGNMENT, &previous_unpack_alignment);
        glBindTexture(GL_TEXTURE_2D, texture_);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, static_cast<GLsizei>(width_),
                        static_cast<GLsizei>(height_), GL_RGBA, GL_UNSIGNED_BYTE,
                        frame.rgba8.data());
        const GLenum upload_error = glGetError();
        glPixelStorei(GL_UNPACK_ALIGNMENT, previous_unpack_alignment);
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previous_texture));
        if (upload_error != GL_NO_ERROR) return false;
        glViewport(0, 0, static_cast<GLsizei>(width_), static_cast<GLsizei>(height_));
        glClear(GL_COLOR_BUFFER_BIT);
        gl_use_program_(program_);
        gl_active_texture_(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, texture_);
        gl_uniform_1i_(texture_uniform_, 0);
        gl_bind_vertex_array_(vertex_array_);
        gl_draw_arrays_(GL_TRIANGLE_STRIP, 0, 4);
        gl_bind_vertex_array_(0);
#if defined(_WIN32)
        if (device_context_ && !SwapBuffers(device_context_)) return false;
#else
        glFlush();
#endif
        if (glGetError() != GL_NO_ERROR) return false;
        ++present_count_;
        return true;
    }

    [[nodiscard]] GLuint texture() const noexcept { return texture_; }
    [[nodiscard]] std::uint64_t present_count() const noexcept { return present_count_; }

private:
    [[nodiscard]] bool initialize_draw_pipeline() {
#if defined(_WIN32)
        if (!load_gl_functions()) return false;
#endif
        static constexpr char vertex_source[] =
            "#version 460 core\\n"
            "out vec2 uv;\\n"
            "void main(){\\n"
            "vec2 p=vec2((gl_VertexID==1||gl_VertexID==2)?1.0:-1.0,"
            "gl_VertexID>=2?1.0:-1.0);\\n"
            "uv=vec2((p.x+1.0)*0.5,1.0-(p.y+1.0)*0.5);"
            "gl_Position=vec4(p,0.0,1.0);}";
        static constexpr char fragment_source[] =
            "#version 460 core\\n"
            "in vec2 uv; out vec4 color; uniform sampler2D frame_texture;\\n"
            "void main(){color=texture(frame_texture,uv);}";
        const GLuint vertex = gl_create_shader_(GL_VERTEX_SHADER);
        const GLuint fragment = gl_create_shader_(GL_FRAGMENT_SHADER);
        if (!vertex || !fragment) return false;
        gl_shader_source_(vertex, 1, &vertex_source, nullptr);
        gl_shader_source_(fragment, 1, &fragment_source, nullptr);
        gl_compile_shader_(vertex);
        gl_compile_shader_(fragment);
        GLint vertex_ok = GL_FALSE, fragment_ok = GL_FALSE;
        gl_get_shader_iv_(vertex, GL_COMPILE_STATUS, &vertex_ok);
        gl_get_shader_iv_(fragment, GL_COMPILE_STATUS, &fragment_ok);
        if (vertex_ok != GL_TRUE || fragment_ok != GL_TRUE) {
            gl_delete_shader_(vertex);
            gl_delete_shader_(fragment);
            return false;
        }
        program_ = gl_create_program_();
        if (!program_) {
            gl_delete_shader_(vertex);
            gl_delete_shader_(fragment);
            return false;
        }
        gl_attach_shader_(program_, vertex);
        gl_attach_shader_(program_, fragment);
        gl_link_program_(program_);
        GLint linked = GL_FALSE;
        gl_get_program_iv_(program_, GL_LINK_STATUS, &linked);
        gl_delete_shader_(vertex);
        gl_delete_shader_(fragment);
        if (linked != GL_TRUE) return false;
        texture_uniform_ = gl_get_uniform_location_(program_, "frame_texture");
        gl_gen_vertex_arrays_(1, &vertex_array_);
        return texture_uniform_ >= 0 && vertex_array_ != 0;
    }

#if defined(_WIN32)
    using WglCreateContextAttribs = HGLRC (WINAPI*)(HDC, HGLRC, const int*);
    using GlGenVertexArrays = void (APIENTRY*)(GLsizei, GLuint*);
    using GlDeleteVertexArrays = void (APIENTRY*)(GLsizei, const GLuint*);
    using GlBindVertexArray = void (APIENTRY*)(GLuint);
    using GlCreateShader = GLuint (APIENTRY*)(GLenum);
    using GlShaderSource = void (APIENTRY*)(GLuint, GLsizei, const char* const*, const GLint*);
    using GlCompileShader = void (APIENTRY*)(GLuint);
    using GlGetShaderiv = void (APIENTRY*)(GLuint, GLenum, GLint*);
    using GlDeleteShader = void (APIENTRY*)(GLuint);
    using GlCreateProgram = GLuint (APIENTRY*)();
    using GlAttachShader = void (APIENTRY*)(GLuint, GLuint);
    using GlLinkProgram = void (APIENTRY*)(GLuint);
    using GlGetProgramiv = void (APIENTRY*)(GLuint, GLenum, GLint*);
    using GlDeleteProgram = void (APIENTRY*)(GLuint);
    using GlUseProgram = void (APIENTRY*)(GLuint);
    using GlGetUniformLocation = GLint (APIENTRY*)(GLuint, const char*);
    using GlUniform1i = void (APIENTRY*)(GLint, GLint);
    using GlActiveTexture = void (APIENTRY*)(GLenum);
    using GlDrawArrays = void (APIENTRY*)(GLenum, GLint, GLsizei);

    template <typename T> [[nodiscard]] bool load_proc(T& target, const char* name) {
        target = reinterpret_cast<T>(wglGetProcAddress(name));
        return target && target != reinterpret_cast<T>(1) &&
               target != reinterpret_cast<T>(2) && target != reinterpret_cast<T>(3) &&
               target != reinterpret_cast<T>(-1);
    }
    [[nodiscard]] bool load_gl_functions() {
        return load_proc(gl_gen_vertex_arrays_, "glGenVertexArrays") &&
            load_proc(gl_delete_vertex_arrays_, "glDeleteVertexArrays") &&
            load_proc(gl_bind_vertex_array_, "glBindVertexArray") &&
            load_proc(gl_create_shader_, "glCreateShader") &&
            load_proc(gl_shader_source_, "glShaderSource") &&
            load_proc(gl_compile_shader_, "glCompileShader") &&
            load_proc(gl_get_shader_iv_, "glGetShaderiv") &&
            load_proc(gl_delete_shader_, "glDeleteShader") &&
            load_proc(gl_create_program_, "glCreateProgram") &&
            load_proc(gl_attach_shader_, "glAttachShader") &&
            load_proc(gl_link_program_, "glLinkProgram") &&
            load_proc(gl_get_program_iv_, "glGetProgramiv") &&
            load_proc(gl_delete_program_, "glDeleteProgram") &&
            load_proc(gl_use_program_, "glUseProgram") &&
            load_proc(gl_get_uniform_location_, "glGetUniformLocation") &&
            load_proc(gl_uniform_1i_, "glUniform1i") &&
            load_proc(gl_active_texture_, "glActiveTexture") &&
            load_proc(gl_draw_arrays_, "glDrawArrays");
    }
    [[nodiscard]] bool create_window_context(HWND window) {
        window_ = window;
        device_context_ = GetDC(window);
        if (!device_context_) { window_ = nullptr; return false; }
        PIXELFORMATDESCRIPTOR pfd{};
        pfd.nSize = sizeof(pfd);
        pfd.nVersion = 1;
        pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
        pfd.iPixelType = PFD_TYPE_RGBA;
        pfd.cColorBits = 32;
        pfd.cAlphaBits = 8;
        pfd.iLayerType = PFD_MAIN_PLANE;
        const int format = ChoosePixelFormat(device_context_, &pfd);
        if (!format || !SetPixelFormat(device_context_, format, &pfd)) {
            release_window_context();
            return false;
        }
        HGLRC legacy = wglCreateContext(device_context_);
        if (!legacy || !wglMakeCurrent(device_context_, legacy)) {
            if (legacy) wglDeleteContext(legacy);
            release_window_context();
            return false;
        }
        auto create_attribs = reinterpret_cast<WglCreateContextAttribs>(
            wglGetProcAddress("wglCreateContextAttribsARB"));
        if (!create_attribs) {
            wglMakeCurrent(nullptr, nullptr);
            wglDeleteContext(legacy);
            release_window_context();
            return false;
        }
        constexpr int WGL_CONTEXT_MAJOR_VERSION_ARB = 0x2091;
        constexpr int WGL_CONTEXT_MINOR_VERSION_ARB = 0x2092;
        constexpr int WGL_CONTEXT_PROFILE_MASK_ARB = 0x9126;
        constexpr int WGL_CONTEXT_CORE_PROFILE_BIT_ARB = 0x00000001;
        const int attributes[] = {WGL_CONTEXT_MAJOR_VERSION_ARB, 4,
            WGL_CONTEXT_MINOR_VERSION_ARB, 6, WGL_CONTEXT_PROFILE_MASK_ARB,
            WGL_CONTEXT_CORE_PROFILE_BIT_ARB, 0};
        context_ = create_attribs(device_context_, nullptr, attributes);
        wglMakeCurrent(nullptr, nullptr);
        wglDeleteContext(legacy);
        if (!context_ || !wglMakeCurrent(device_context_, context_)) {
            release_window_context();
            return false;
        }
        return true;
    }
    void release_window_context() noexcept {
        if (context_) {
            if (wglGetCurrentContext() == context_) wglMakeCurrent(nullptr, nullptr);
            wglDeleteContext(context_);
            context_ = nullptr;
        }
        if (device_context_) {
            // The HWND is owned by the window layer; only release our DC reference.
            // ReleaseDC needs the HWND, stored alongside the HDC.
            if (window_) ReleaseDC(window_, device_context_);
            device_context_ = nullptr;
        }
        window_ = nullptr;
    }
#endif

    void release() noexcept {
#if defined(_WIN32)
        if (context_ && wglGetCurrentContext() != context_ && device_context_)
            wglMakeCurrent(device_context_, context_);
#endif
#if defined(_WIN32)
        if (vertex_array_ && gl_delete_vertex_arrays_)
            gl_delete_vertex_arrays_(1, &vertex_array_);
#else
        if (vertex_array_) glDeleteVertexArrays(1, &vertex_array_);
#endif
        if (program_) gl_delete_program_(program_);
        vertex_array_ = 0;
        program_ = 0;
        texture_uniform_ = -1;
        if (texture_) glDeleteTextures(1, &texture_);
        texture_ = 0;
        width_ = height_ = 0;
        present_count_ = 0;
    }
    GLuint texture_{};
    GLuint program_{};
    GLuint vertex_array_{};
    GLint texture_uniform_{-1};
#if defined(_WIN32)
    HWND window_{};
    HDC device_context_{};
    HGLRC context_{};
    GlGenVertexArrays gl_gen_vertex_arrays_{};
    GlDeleteVertexArrays gl_delete_vertex_arrays_{};
    GlBindVertexArray gl_bind_vertex_array_{};
    GlCreateShader gl_create_shader_{};
    GlShaderSource gl_shader_source_{};
    GlCompileShader gl_compile_shader_{};
    GlGetShaderiv gl_get_shader_iv_{};
    GlDeleteShader gl_delete_shader_{};
    GlCreateProgram gl_create_program_{};
    GlAttachShader gl_attach_shader_{};
    GlLinkProgram gl_link_program_{};
    GlGetProgramiv gl_get_program_iv_{};
    GlDeleteProgram gl_delete_program_{};
    GlUseProgram gl_use_program_{};
    GlGetUniformLocation gl_get_uniform_location_{};
    GlUniform1i gl_uniform_1i_{};
    GlActiveTexture gl_active_texture_{};
    GlDrawArrays gl_draw_arrays_{};
#endif
    std::uint32_t width_{}, height_{};
    std::uint64_t present_count_{};
};

} // namespace onix360::gpu
#if !defined(_WIN32)
#undef gl_gen_vertex_arrays_
#undef gl_bind_vertex_array_
#undef gl_create_shader_
#undef gl_shader_source_
#undef gl_compile_shader_
#undef gl_get_shader_iv_
#undef gl_delete_shader_
#undef gl_create_program_
#undef gl_attach_shader_
#undef gl_link_program_
#undef gl_get_program_iv_
#undef gl_delete_program_
#undef gl_use_program_
#undef gl_get_uniform_location_
#undef gl_uniform_1i_
#undef gl_active_texture_
#undef gl_draw_arrays_
#endif
#endif
