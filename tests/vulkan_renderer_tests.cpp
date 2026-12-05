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
    if (!renderer.present({2,2,pixels}) || renderer.present_count()!=1) {
        std::cerr << "Vulkan offscreen upload failed\n";
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
#else
    return 77;
#endif
}
