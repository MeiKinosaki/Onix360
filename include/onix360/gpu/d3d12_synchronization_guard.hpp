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

    void latch_failure() noexcept { failed_ = true; }

private:
    bool failed_{};
};

} // namespace onix360::gpu
