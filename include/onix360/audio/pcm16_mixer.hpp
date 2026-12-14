#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace onix360::audio {

// Saturating interleaved stereo PCM16 mixer. All sources must use the same
// sample rate and frame count; resampling and XMA decoding are separate stages.
class Pcm16Mixer {
public:
    [[nodiscard]] static bool mix(
        const std::vector<std::vector<std::int16_t>>& sources,
        std::vector<std::int16_t>& output,
        std::size_t max_frames = 16384U) {
        if (sources.empty()) return false;
        const auto sample_count = sources.front().size();
        if ((sample_count & 1U) != 0U || sample_count / 2U > max_frames)
            return false;
        for (const auto& source : sources)
            if (source.size() != sample_count || (source.size() & 1U) != 0U)
                return false;
        std::vector<std::int16_t> mixed(sample_count);
        for (std::size_t i = 0; i < sample_count; ++i) {
            std::int32_t sum = 0;
            for (const auto& source : sources) sum += source[i];
            mixed[i] = static_cast<std::int16_t>(
                std::clamp(sum, -32768, 32767));
        }
        output.swap(mixed);
        return true;
    }
};

} // namespace onix360::audio
