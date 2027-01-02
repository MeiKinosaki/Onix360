#include "onix360/gpu/d3d12_synchronization_guard.hpp"

#include <cstdlib>
#include <iostream>

int main() {
    onix360::gpu::D3D12SynchronizationGuard guard;
    if (guard.failed() || !guard.observe_signal(true) ||
        !guard.observe_wait(true) || guard.failed()) {
        std::cerr << "D3D12 synchronization guard rejected successful queue operations\n";
        return EXIT_FAILURE;
    }

    if (guard.observe_wait(false) || !guard.failed()) {
        std::cerr << "D3D12 synchronization guard did not latch a failed wait\n";
        return EXIT_FAILURE;
    }

    if (guard.observe_wait(true) || guard.observe_signal(true) || !guard.failed()) {
        std::cerr << "D3D12 synchronization guard allowed reuse after wait failure\n";
        return EXIT_FAILURE;
    }

    onix360::gpu::D3D12SynchronizationGuard resources_guard;
    if (!resources_guard.observe_submission_resources(true, true, true) ||
        resources_guard.failed()) {
        std::cerr << "D3D12 synchronization guard rejected available submission resources\\n";
        return EXIT_FAILURE;
    }
    for (int missing = 0; missing < 3; ++missing) {
        onix360::gpu::D3D12SynchronizationGuard missing_guard;
        const bool queue_available = missing != 0;
        const bool fence_available = missing != 1;
        const bool event_available = missing != 2;
        if (missing_guard.observe_submission_resources(queue_available,
                                                       fence_available,
                                                       event_available) ||
            !missing_guard.failed() ||
            missing_guard.observe_submission_resources(true, true, true)) {
            std::cerr << "D3D12 synchronization guard allowed submission without a required resource\\n";
            return EXIT_FAILURE;
        }
    }

    for (int missing = 0; missing < 3; ++missing) {
        onix360::gpu::D3D12SynchronizationGuard wait_resources_guard;
        const bool queue_available = missing != 0;
        const bool fence_available = missing != 1;
        const bool event_available = missing != 2;
        if (wait_resources_guard.observe_wait_resources(queue_available,
                                                         fence_available,
                                                         event_available) ||
            !wait_resources_guard.failed() ||
            wait_resources_guard.observe_wait_resources(true, true, true)) {
            std::cerr << "D3D12 synchronization guard allowed a wait without required resources\\n";
            return EXIT_FAILURE;
        }
    }

    onix360::gpu::D3D12SynchronizationGuard signal_guard;
    if (signal_guard.observe_signal(false) || !signal_guard.failed()) {
        std::cerr << "D3D12 synchronization guard did not latch a failed queue signal\n";
        return EXIT_FAILURE;
    }
    if (signal_guard.observe_signal(true) || signal_guard.observe_wait(true) ||
        !signal_guard.failed()) {
        std::cerr << "D3D12 synchronization guard allowed reuse after signal failure\n";
        return EXIT_FAILURE;
    }

    signal_guard.latch_failure();
    if (signal_guard.observe_wait(true) || !signal_guard.failed()) {
        std::cerr << "D3D12 synchronization guard cleared a latched failure\n";
        return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
}
