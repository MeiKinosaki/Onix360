#pragma once
#include "onix360/audio/windows_pcm_output.hpp"
#include "onix360/audio/pcm16_mixer.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace onix360::audio {
// Bounded host-side PCM16 stereo queue. Mixing is platform-neutral; an
// optional IPcmOutput supplies the host device implementation.
// Xbox 360 XMA decoding and mixing are not implemented.
class AudioEngine {
public:
    explicit AudioEngine(std::size_t max_frames = 16384,
                         IPcmOutput* output = nullptr)
        : max_frames_(max_frames), external_output_(output) {}

    [[nodiscard]] bool submit_mixed_pcm16(
        const std::vector<std::vector<std::int16_t>>& sources) {
        std::vector<std::int16_t> mixed;
        if (!Pcm16Mixer::mix(sources, mixed, max_frames_ - frames())) return false;
        return submit_pcm16(mixed);
    }

    [[nodiscard]] bool submit_pcm16(const std::vector<std::int16_t>& samples) {
        if ((samples.size() % 2U) != 0U) return false;
        const std::size_t incoming_frames = samples.size() / 2U;
        if (incoming_frames > max_frames_ - frames()) return false;
        pending_.insert(pending_.end(), samples.begin(), samples.end());
        return true;
    }

    void consume_frames(std::size_t count) noexcept {
        const std::size_t available = frames();
        const std::size_t consumed = std::min(count, available);
        const std::size_t samples = consumed * 2U;
        pending_.erase(pending_.begin(),
                       pending_.begin() + static_cast<std::ptrdiff_t>(samples));
    }

    [[nodiscard]] bool play_pending(std::uint32_t sample_rate = 48000U) noexcept {
        if (pending_.empty() || !output().play(pending_, sample_rate)) return false;
        pending_.clear();
        return true;
    }

    [[nodiscard]] std::uint32_t last_output_error() const noexcept {
        return output().last_error();
    }

    void reset() noexcept { pending_.clear(); }
    [[nodiscard]] const std::vector<std::int16_t>& pending() const noexcept { return pending_; }
    [[nodiscard]] std::size_t frames() const noexcept { return pending_.size() / 2U; }
    [[nodiscard]] std::size_t capacity_frames() const noexcept { return max_frames_; }

private:
    [[nodiscard]] IPcmOutput& output() noexcept {
        return external_output_ ? *external_output_ : default_output_;
    }
    [[nodiscard]] const IPcmOutput& output() const noexcept {
        return external_output_ ? *external_output_
                                : static_cast<const IPcmOutput&>(default_output_);
    }

    std::size_t max_frames_;
    std::vector<std::int16_t> pending_;
    WindowsPcmOutput default_output_{};
    IPcmOutput* external_output_{};
};
} // namespace onix360::audio
