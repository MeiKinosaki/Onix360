#pragma once

#include <cstdint>
#include <span>

namespace onix360::audio {

// Host audio-device boundary. The emulator mixer produces platform-neutral
// interleaved stereo PCM16; each platform supplies its own device output.
class IPcmOutput {
public:
    virtual ~IPcmOutput() = default;

    [[nodiscard]] virtual bool play(
        std::span<const std::int16_t> samples,
        std::uint32_t sample_rate) noexcept = 0;

    [[nodiscard]] virtual std::uint32_t last_error() const noexcept = 0;
};

} // namespace onix360::audio
