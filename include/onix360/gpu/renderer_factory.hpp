#pragma once
#include "onix360/gpu/renderer_interface.hpp"
#ifdef ONIX360_HAS_VULKAN_BACKEND
#include "onix360/gpu/renderer_vulkan.hpp"
#endif
#ifdef ONIX360_HAS_OPENGL_BACKEND
#include "onix360/gpu/renderer_opengl.hpp"
#endif
#ifdef _WIN32
#include "onix360/gpu/renderer_d3d11.hpp"
#include "onix360/gpu/renderer_d3d12.hpp"
#endif
#include <memory>
#include <utility>

namespace onix360::gpu {

struct RendererInstance {
    std::unique_ptr<IRendererBackend> implementation{};
    RendererBackend selected{RendererBackend::Software};
    bool fallback{};
    [[nodiscard]] explicit operator bool() const noexcept {
        return static_cast<bool>(implementation);
    }
};

[[nodiscard]] inline RendererInstance create_renderer(
    RendererBackend requested, std::uint32_t width, std::uint32_t height) {
    const auto availability = compiled_renderer_availability();
    const auto selection = select_renderer(requested, availability);

    // An explicit software request is a successful selection, not a fallback.
    if (requested == RendererBackend::Software) {
        auto software = std::make_unique<SoftwareRendererBackend>();
        if (!software->initialize(width, height)) return {};
        return {std::move(software), RendererBackend::Software, false};
    }

    if (requested == RendererBackend::Automatic) {
        // Automatic mode tries every compiled backend in priority order and
        // continues when device/context creation fails at runtime.
#ifdef ONIX360_HAS_VULKAN_BACKEND
        if (availability.vulkan) {
            auto native = std::make_unique<VulkanRendererBackend>();
            if (native->initialize(width, height))
                return {std::move(native), RendererBackend::Vulkan, false};
        }
#endif
#ifdef _WIN32
        if (availability.direct3d12) {
            auto native = std::make_unique<Direct3D12RendererBackend>();
            if (native->initialize(width, height))
                return {std::move(native), RendererBackend::Direct3D12, false};
        }
        if (availability.direct3d11) {
            auto native = std::make_unique<Direct3D11RendererBackend>();
            if (native->initialize(width, height))
                return {std::move(native), RendererBackend::Direct3D11, false};
        }
#endif
#ifdef ONIX360_HAS_OPENGL_BACKEND
        if (availability.opengl) {
            auto native = std::make_unique<OpenGLRendererBackend>();
            if (native->initialize(width, height))
                return {std::move(native), RendererBackend::OpenGL, false};
        }
#endif
    } else {
        // Explicit requests try the selected native backend first. If device
        // or context initialization fails, the common software fallback below
        // remains available and is reported as a fallback.
        if (selection.available) {
#ifdef ONIX360_HAS_VULKAN_BACKEND
            if (selection.selected == RendererBackend::Vulkan) {
                auto native = std::make_unique<VulkanRendererBackend>();
                if (native->initialize(width, height))
                    return {std::move(native), RendererBackend::Vulkan, false};
            }
#endif
#ifdef _WIN32
            if (selection.selected == RendererBackend::Direct3D12) {
                auto native = std::make_unique<Direct3D12RendererBackend>();
                if (native->initialize(width, height))
                    return {std::move(native), RendererBackend::Direct3D12, false};
            }
            if (selection.selected == RendererBackend::Direct3D11) {
                auto native = std::make_unique<Direct3D11RendererBackend>();
                if (native->initialize(width, height))
                    return {std::move(native), RendererBackend::Direct3D11, false};
            }
#endif
#ifdef ONIX360_HAS_OPENGL_BACKEND
            if (selection.selected == RendererBackend::OpenGL) {
                auto native = std::make_unique<OpenGLRendererBackend>();
                if (native->initialize(width, height))
                    return {std::move(native), RendererBackend::OpenGL, false};
            }
#endif
        }
    }

    auto software = std::make_unique<SoftwareRendererBackend>();
    if (!software->initialize(width, height)) return {};
    return {std::move(software), RendererBackend::Software,
            requested != RendererBackend::Automatic ||
            selection.selected != RendererBackend::Software || selection.fallback};
}

} // namespace onix360::gpu
