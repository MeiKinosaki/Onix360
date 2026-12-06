#include "onix360/gpu/renderer_vulkan.hpp"
#include <array>
#include <cstdlib>
#include <iostream>
int main() {
#if defined(ONIX360_HAS_VULKAN_BACKEND)
    onix360::gpu::VulkanRendererBackend renderer;
    if (!renderer.initialize(2, 2)) {
        std::cout << "SKIP: Vulkan 1.2 device unavailable in this runner\n";
        return 77;
    }
    const std::array<std::uint32_t,4> pixels{
        0xFF0000FFU,0xFF00FF00U,0xFFFF0000U,0xFFFFFFFFU};
    for (std::uint64_t frame = 1; frame <= 8; ++frame) {
        auto frame_pixels = pixels;
        frame_pixels[0] ^= static_cast<std::uint32_t>(frame);
        if (!renderer.present({2,2,frame_pixels}) ||
            renderer.present_count() != frame) {
            std::cerr << "Vulkan repeated offscreen upload failed at frame "
                      << frame << '\n';
            return EXIT_FAILURE;
        }
    }
    return EXIT_SUCCESS;
#else
    return 77;
#endif
}
