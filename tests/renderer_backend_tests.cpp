#include "onix360/gpu/renderer_backend.hpp"
#include "onix360/gpu/renderer_interface.hpp"
#include "onix360/gpu/renderer_factory.hpp"
#include <array>
#include <cstdlib>
#include <iostream>
using namespace onix360::gpu;
int main() {
    int failures = 0;
    auto check = [&](bool ok, const char* label) {
        if (!ok) { std::cerr << "FAIL: " << label << '\n'; ++failures; }
    };
    const auto compiled = compiled_renderer_availability();
    check(compiled.software, "software renderer is always compiled");
#ifdef _WIN32
    check(compiled.direct3d11, "Direct3D 11 backend is compiled on Windows");
    check(compiled.direct3d12, "Direct3D 12 backend is compiled on Windows");
#else
    check(!compiled.direct3d11, "Direct3D 11 is not advertised on non-Windows hosts");
    check(!compiled.direct3d12, "Direct3D 12 is not advertised on non-Windows hosts");
#endif
    const RendererAvailability software_only{};
    auto selected = select_renderer(RendererBackend::Automatic, software_only);
    check(selected.available && selected.selected == RendererBackend::Software &&
          !selected.fallback, "automatic selection uses software when no native backend is built");
    selected = select_renderer(RendererBackend::Vulkan, software_only);
    check(selected.available && selected.selected == RendererBackend::Software &&
          selected.fallback, "unavailable Vulkan request falls back to software");
    selected = select_renderer(RendererBackend::Direct3D11, software_only);
    check(selected.selected == RendererBackend::Software && selected.fallback,
          "unavailable Direct3D 11 falls back to software");
    selected = select_renderer(RendererBackend::Direct3D12, software_only);
    check(selected.selected == RendererBackend::Software && selected.fallback,
          "unavailable Direct3D 12 falls back to software");
    selected = select_renderer(RendererBackend::OpenGL, software_only);
    check(selected.selected == RendererBackend::Software && selected.fallback,
          "unavailable OpenGL falls back to software");
    const RendererAvailability all_native{true,true,true,true,true};
    selected = select_renderer(RendererBackend::Automatic, all_native);
    check(selected.selected == RendererBackend::Vulkan && selected.available,
          "automatic policy prefers Vulkan when explicitly available");
    selected = select_renderer(RendererBackend::Direct3D12, all_native);
    check(selected.selected == RendererBackend::Direct3D12 && !selected.fallback,
          "explicit available backend is selected");
    check(argb32_to_rgba8_word(0xFF112233U) == 0xFF332211U,
          "Xenos ARGB framebuffer pixels are converted to RGBA upload byte order");
    check(argb32_to_rgba8_word(0x80402010U) == 0x80102040U,
          "RGBA upload conversion preserves alpha and green channels");
    check(renderer_name(RendererBackend::Software) == "Software Renderer",
          "backend exposes readable software renderer name");
    auto factory_software = create_renderer(RendererBackend::Software, 2, 2);
    check(factory_software && factory_software.selected == RendererBackend::Software &&
          !factory_software.fallback,
          "renderer factory creates requested software backend");
    const std::array<RendererBackend,4> native_backends{
        RendererBackend::Vulkan, RendererBackend::Direct3D11,
        RendererBackend::Direct3D12, RendererBackend::OpenGL};
    bool exercised_unavailable_backend = false;
    for (const auto backend : native_backends) {
        if (renderer_available(backend, compiled)) continue;
        const auto fallback = create_renderer(backend, 2, 2);
        check(fallback && fallback.selected == RendererBackend::Software &&
              fallback.fallback,
              "renderer factory falls back to software for an uncompiled explicit backend");
        exercised_unavailable_backend = true;
        break;
    }
    check(exercised_unavailable_backend ||
          (compiled.vulkan && compiled.opengl && compiled.direct3d11 &&
           compiled.direct3d12),
          "factory fallback test exercises an unavailable backend when one exists");
    auto factory_automatic = create_renderer(RendererBackend::Automatic, 2, 2);
    check(static_cast<bool>(factory_automatic),
          "automatic renderer factory always returns an initialized backend");
    check(factory_automatic.selected == RendererBackend::Software ||
          (factory_automatic.selected == RendererBackend::Vulkan && compiled.vulkan) ||
          (factory_automatic.selected == RendererBackend::Direct3D11 && compiled.direct3d11) ||
          (factory_automatic.selected == RendererBackend::Direct3D12 && compiled.direct3d12) ||
          (factory_automatic.selected == RendererBackend::OpenGL && compiled.opengl),
          "automatic renderer factory selects only compiled backend implementations");
    SoftwareRendererBackend software;
    check(software.backend() == RendererBackend::Software,
          "software presentation adapter identifies its backend");
    check(software.initialize(2, 2), "software presentation target initializes bounded frame");
    const std::array<std::uint32_t,4> pixels{
        0xFF000001U, 0xFF000002U, 0xFF000003U, 0xFF000004U};
    check(software.present({2, 2, pixels}), "software backend presents RGBA8 frame");
    check(software.front_buffer().size() == 4 &&
          software.front_buffer()[2] == 0xFF000003U &&
          software.present_count() == 1,
          "software backend retains presented pixels and frame count");
    check(!software.present({1, 4, pixels}),
          "software backend rejects mismatched frame dimensions");
    check(software.front_buffer()[2] == 0xFF000003U &&
          software.present_count() == 1,
          "rejected frame leaves last software presentation unchanged");
    const std::array<std::uint32_t,3> short_pixels{
        0xFF00000AU, 0xFF00000BU, 0xFF00000CU};
    check(!software.present({2, 2, short_pixels}),
          "software backend rejects frame storage with incorrect pixel count");
    check(software.front_buffer()[2] == 0xFF000003U &&
          software.present_count() == 1,
          "invalid pixel storage does not publish a partial frame");
    check(!software.initialize(1921, 2),
          "software backend rejects width beyond host framebuffer limit");
    check(software.front_buffer().size() == 4 &&
          software.front_buffer()[2] == 0xFF000003U &&
          software.present_count() == 1,
          "rejected oversized reinitialization preserves last valid presentation");
    check(!software.initialize(0, 2),
          "software backend rejects zero-sized target");
    XenosFramebuffer framebuffer;
    check(framebuffer.resize(2, 2), "Xenos software framebuffer initializes");
    framebuffer.clear(0xFF336699U);
    check(software.present(framebuffer),
          "software renderer consumes Xenos framebuffer directly");
    check(software.front_buffer()[0] == 0xFF336699U &&
          software.present_count() == 2,
          "Xenos framebuffer contents reach software presentation buffer");

    SoftwareRendererBackend budgeted(16U);
    check(budgeted.initialize(2U, 2U),
          "software renderer accepts framebuffer exactly within byte budget");
    check(budgeted.allocated_bytes() == 16U &&
          budgeted.memory_budget_bytes() == 16U,
          "software renderer reports exact framebuffer memory accounting");
    check(!budgeted.initialize(3U, 2U),
          "software renderer rejects framebuffer exceeding byte budget");
    check(budgeted.front_buffer().size() == 4U,
          "over-budget resize preserves previous framebuffer");
    check(!budgeted.set_memory_budget_bytes(8U),
          "software renderer refuses budget below current allocation");
    check(budgeted.set_memory_budget_bytes(32U) &&
          budgeted.initialize(2U, 4U) &&
          budgeted.allocated_bytes() == 32U,
          "software renderer accepts a larger budget and bounded resize");
#ifdef _WIN32
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    constexpr wchar_t class_name[] = L"Onix360RendererFactoryWindowTest";
    WNDCLASSW window_class{};
    window_class.lpfnWndProc = DefWindowProcW;
    window_class.hInstance = instance;
    window_class.lpszClassName = class_name;
    if (RegisterClassW(&window_class) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
        HWND window = CreateWindowExW(0, class_name, L"Onix360 renderer factory",
            WS_OVERLAPPEDWINDOW, 0, 0, 96, 96, nullptr, nullptr, instance, nullptr);
        if (window) {
            auto window_renderer = create_renderer_for_window(
                RendererBackend::Direct3D11, window, 16, 16);
            check(window_renderer && window_renderer.selected == RendererBackend::Direct3D11 &&
                  !window_renderer.fallback,
                  "window-aware factory creates Direct3D 11 presentation backend");
            auto* d3d11 = dynamic_cast<Direct3D11RendererBackend*>(
                window_renderer.implementation.get());
            check(d3d11 && d3d11->has_swap_chain(),
                  "window-aware factory binds D3D11 renderer to the supplied HWND");
            window_renderer.implementation.reset();
            DestroyWindow(window);
        } else {
            check(false, "renderer factory test HWND creation");
        }
        UnregisterClassW(class_name, instance);
    } else {
        check(false, "renderer factory test window class registration");
    }
#endif
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
