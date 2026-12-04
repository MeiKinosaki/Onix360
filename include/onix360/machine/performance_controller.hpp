#pragma once

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <thread>

namespace onix360::machine {

// Host-side pacing and guest instruction-budget controls. Clock percentage
// changes the amount of guest work scheduled per host batch; it does not
// rewrite the Xenon timebase or claim physical CPU overclocking.
class PerformanceController {
public:
    using Clock = std::chrono::steady_clock;

    void set_cpu_clock_percent(unsigned percent) noexcept {
        cpu_clock_percent_ = (std::clamp)(percent, 50U, 200U);
    }
    [[nodiscard]] unsigned cpu_clock_percent() const noexcept {
        return cpu_clock_percent_;
    }
    void set_cpu_cycle_skip(unsigned level) noexcept {
        cpu_cycle_skip_ = (std::min)(level, 3U);
    }
    [[nodiscard]] unsigned cpu_cycle_skip() const noexcept { return cpu_cycle_skip_; }

    [[nodiscard]] std::size_t scale_instruction_budget(
        std::size_t base_budget) const noexcept {
        if (base_budget == 0) return 0;
        const auto scaled = (static_cast<std::uint64_t>(base_budget) *
            cpu_clock_percent_) / (100U * (cpu_cycle_skip_ + 1U));
        return static_cast<std::size_t>((std::max)(std::uint64_t{1}, scaled));
    }

    void configure_frame_pacing(bool enabled, unsigned target_fps,
                                unsigned frame_skip) noexcept {
        frame_limiter_enabled_ = enabled;
        target_fps_ = target_fps == 0 ? 0U :
            (std::clamp)(target_fps, 15U, 360U);
        frame_skip_ = (std::min)(frame_skip, 5U);
        frames_since_present_ = 0;
        next_frame_ = Clock::now();
    }

    [[nodiscard]] bool should_present() noexcept {
        if (frame_skip_ == 0) return true;
        const bool present = frames_since_present_ >= frame_skip_;
        if (present) frames_since_present_ = 0;
        else ++frames_since_present_;
        return present;
    }

    void pace_frame() noexcept {
        if (!frame_limiter_enabled_ || target_fps_ == 0) return;
        const auto interval = std::chrono::nanoseconds(
            1'000'000'000LL / static_cast<long long>(target_fps_));
        const auto now = Clock::now();
        if (next_frame_ < now - interval * 4) next_frame_ = now;
        next_frame_ += interval;
        std::this_thread::sleep_until(next_frame_);
    }

    [[nodiscard]] unsigned target_fps() const noexcept { return target_fps_; }
    [[nodiscard]] unsigned frame_skip() const noexcept { return frame_skip_; }

private:
    unsigned cpu_clock_percent_{100};
    unsigned cpu_cycle_skip_{};
    unsigned target_fps_{60};
    unsigned frame_skip_{};
    unsigned frames_since_present_{};
    bool frame_limiter_enabled_{true};
    Clock::time_point next_frame_{Clock::now()};
};

} // namespace onix360::machine
