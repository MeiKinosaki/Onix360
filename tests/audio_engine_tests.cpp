#include "onix360/audio/audio_engine.hpp"
#include <cstdlib>
#include <cstdint>
#include <span>
#include <vector>

namespace {
class FakePcmOutput final : public onix360::audio::IPcmOutput {
public:
    bool play(std::span<const std::int16_t> samples,
              std::uint32_t rate) noexcept override {
        ++calls;
        last_rate = rate;
        last_sample_count = samples.size();
        return succeeds;
    }
    std::uint32_t last_error() const noexcept override { return error; }

    bool succeeds{true};
    std::uint32_t error{};
    unsigned calls{};
    std::uint32_t last_rate{};
    std::size_t last_sample_count{};
};
}

int main() {
    onix360::audio::AudioEngine audio(4);
    if (!audio.submit_pcm16({1, -1, 2, -2})) return EXIT_FAILURE;
    if (audio.frames() != 2 || audio.pending()[1] != -1) return EXIT_FAILURE;
    if (audio.submit_pcm16({1, 2, 3})) return EXIT_FAILURE; // odd sample count
    if (audio.submit_pcm16({1, 2, 3, 4, 5, 6})) return EXIT_FAILURE; // capacity overflow
    if (audio.frames() != 2) return EXIT_FAILURE; // rejected input is atomic
    if (!audio.submit_pcm16({3, -3, 4, -4})) return EXIT_FAILURE;
    if (audio.frames() != 4 || audio.pending()[4] != 3) return EXIT_FAILURE;
    if (audio.submit_pcm16({5, -5})) return EXIT_FAILURE;
    audio.consume_frames(2);
    if (audio.frames() != 2 || audio.pending()[0] != 3) return EXIT_FAILURE;
    // Rejected device formats must not discard queued PCM.
    audio.consume_frames(2);
    if (!audio.submit_pcm16({7, -7})) return EXIT_FAILURE;
    if (audio.play_pending(0U)) return EXIT_FAILURE;
    if (audio.frames() != 1 || audio.pending()[0] != 7) return EXIT_FAILURE;
    if (audio.last_output_error() == 0U) return EXIT_FAILURE;
    audio.consume_frames(99);
    if (audio.frames() != 0) return EXIT_FAILURE;
    audio.reset();
    if (audio.frames() != 0) return EXIT_FAILURE;

    // A platform backend can be injected without changing the PCM mixer.
    FakePcmOutput fake{};
    onix360::audio::AudioEngine injected(8, &fake);
    if (!injected.submit_pcm16({10, -10, 20, -20})) return EXIT_FAILURE;
    if (!injected.play_pending(44100U)) return EXIT_FAILURE;
    if (fake.calls != 1U || fake.last_rate != 44100U ||
        fake.last_sample_count != 4U || injected.frames() != 0U)
        return EXIT_FAILURE;

    // Failed host playback retains the queue for retry/diagnostics.
    fake.succeeds = false;
    fake.error = 77U;
    if (!injected.submit_pcm16({30, -30})) return EXIT_FAILURE;
    if (injected.play_pending()) return EXIT_FAILURE;
    if (injected.frames() != 1U || injected.last_output_error() != 77U ||
        fake.calls != 2U)
        return EXIT_FAILURE;
    return EXIT_SUCCESS;
}
