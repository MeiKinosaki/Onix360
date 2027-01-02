#pragma once

namespace onix360::gpu {

// Tracks whether D3D12 queue completion can still be trusted. Once a wait or
// submission operation fails, callers must stop reusing command resources.
class D3D12SynchronizationGuard final {
public:
    [[nodiscard]] bool failed() const noexcept { return failed_; }

    [[nodiscard]] bool observe_signal(bool succeeded) noexcept {
        if (failed_) return false;
        if (!succeeded) failed_ = true;
        return succeeded;
    }

    [[nodiscard]] bool observe_wait(bool succeeded) noexcept {
        if (failed_) return false;
        if (!succeeded) failed_ = true;
        return succeeded;
    }

    [[nodiscard]] bool observe_submission_resources(bool queue_available,
                                                       bool fence_available,
                                                       bool event_available) noexcept {
        if (failed_) return false;
        if (!queue_available || !fence_available || !event_available) {
            failed_ = true;
            return false;
        }
        return true;
    }

    [[nodiscard]] bool observe_wait_resources(bool queue_available,
                                                bool fence_available,
                                                bool event_available) noexcept {
        return observe_submission_resources(queue_available, fence_available,
                                            event_available);
    }

    // A wait is unnecessary before the first submission. Once work is pending,
    // missing synchronization objects make completion impossible to prove.
    [[nodiscard]] bool observe_wait_state(bool work_pending,
                                          bool queue_available,
                                          bool fence_available,
                                          bool event_available) noexcept {
        if (failed_) return false;
        if (!work_pending) return true;
        return observe_wait_resources(queue_available, fence_available,
                                      event_available);
    }

    void latch_failure() noexcept { failed_ = true; }

private:
    bool failed_{};
};

} // namespace onix360::gpu
