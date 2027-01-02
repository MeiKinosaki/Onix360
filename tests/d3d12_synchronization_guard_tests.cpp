#include "onix360/gpu/d3d12_synchronization_guard.hpp"

#include <cstdlib>
#include <iostream>

int main() {
    onix360::gpu::D3D12SynchronizationGuard guard;
    if (guard.failed() || !guard.observe_wait(true) || guard.failed()) {
        std::cerr << "D3D12 synchronization guard rejected a successful wait\n";
        return EXIT_FAILURE;
    }

    if (guard.observe_wait(false) || !guard.failed()) {
        std::cerr << "D3D12 synchronization guard did not latch a failed wait\n";
        return EXIT_FAILURE;
    }

    if (guard.observe_wait(true) || !guard.failed()) {
        std::cerr << "D3D12 synchronization guard allowed reuse after failure\n";
        return EXIT_FAILURE;
    }

    guard.latch_failure();
    if (guard.observe_wait(true) || !guard.failed()) {
        std::cerr << "D3D12 synchronization guard cleared a latched failure\n";
        return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
}
