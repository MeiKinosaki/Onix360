#include "onix360/gpu/renderer_opengl.hpp"
#include <cstdlib>
#include <iostream>
int main() {
#if defined(ONIX360_HAS_OPENGL_BACKEND)
    onix360::gpu::OpenGLRendererBackend renderer;
    // This headless CI target has no guaranteed current OpenGL context.
    // Context creation is intentionally owned by the future window layer.
    if (!renderer.initialize(2,2)) {
        std::cout << "SKIP: no current OpenGL 4.6 Core context in this runner\n";
        return 77;
    }
    return EXIT_SUCCESS;
#else
    return 77;
#endif
}
