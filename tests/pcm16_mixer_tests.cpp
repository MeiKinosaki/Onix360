#include "onix360/audio/pcm16_mixer.hpp"
#include <cstdlib>
#include <vector>

int main() {
    using onix360::audio::Pcm16Mixer;
    std::vector<std::int16_t> output{99, 99};
    if (!Pcm16Mixer::mix({{30000, -30000, 100, -100}, {10000, -10000, -200, 200}}, output, 2)) return EXIT_FAILURE;
    if (output != std::vector<std::int16_t>{32767, -32768, -100, 100}) return EXIT_FAILURE;
    const auto original = output;
    if (Pcm16Mixer::mix({{1, 2}, {1}}, output, 8)) return EXIT_FAILURE;
    if (output != original) return EXIT_FAILURE;
    if (Pcm16Mixer::mix({{1, 2, 3}}, output, 8)) return EXIT_FAILURE;
    if (Pcm16Mixer::mix({{1, 2, 3, 4}}, output, 1)) return EXIT_FAILURE;
    return EXIT_SUCCESS;
}
