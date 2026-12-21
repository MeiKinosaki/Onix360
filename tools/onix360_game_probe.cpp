#include "onix360/gpu/framebuffer_image.hpp"
#include "onix360/machine/game_session.hpp"

#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace {
constexpr std::size_t kDefaultFrames = 300U;
constexpr std::size_t kMaximumFrames = 100000U;
constexpr std::size_t kInstructionsPerBatch = 20000U;
constexpr std::size_t kBatchesPerFrame = 4U;

bool parse_frame_count(const char* text, std::size_t& value) {
    errno = 0;
    char* end = nullptr;
    const auto parsed = std::strtoull(text, &end, 10);
    if (errno != 0 || end == text || *end != '\\0' ||
        parsed == 0U || parsed > kMaximumFrames)
        return false;
    value = static_cast<std::size_t>(parsed);
    return true;
}
}

int main(int argc, char** argv) {
    using namespace onix360;
    if (argc < 2 || argc > 4) {
        std::cerr << "Usage: Onix360-Game-Probe <game.xex|game.iso|package> [frames] [framebuffer.ppm]\\n";
        return 2;
    }

    std::size_t frame_limit = kDefaultFrames;
    if (argc >= 3 && !parse_frame_count(argv[2], frame_limit)) {
        std::cerr << "Frame count must be between 1 and " << kMaximumFrames << ".\\n";
        return 2;
    }

    machine::GameSession session;
    const std::filesystem::path game_path(argv[1]);
    const auto started = session.start_content(game_path);
    if (!started) {
        std::cerr << "Game session launch failed. status="
                  << static_cast<unsigned>(started.status)
                  << " load_error=" << static_cast<unsigned>(started.load_error)
                  << " failure_stage=" << static_cast<unsigned>(started.failure_stage)
                  << " import_error=" << static_cast<unsigned>(started.diagnostics.import_error)
                  << " missing_import=" << started.diagnostics.failed_import_library
                  << " ordinal=0x" << std::hex
                  << started.diagnostics.failed_import_ordinal << std::dec << "\\n";
        return 3;
    }

    std::cout << "Onix360 GameSession probe\\n"
              << "Content: " << game_path.string() << "\\n"
              << "Entry PC: 0x" << std::hex << session.core().state.pc << std::dec << "\\n"
              << "Guest RAM: " << machine::GameSession::kGuestRamSize / (1024U * 1024U)
              << " MiB\\n"
              << "Executing up to " << frame_limit << " bounded frontend frames...\\n";

    std::uint64_t total_instructions = 0U;
    std::size_t completed_frames = 0U;
    machine::XenonCore::RunBatchResult last{};
    for (; completed_frames < frame_limit; ++completed_frames) {
        last = session.run_frame(kBatchesPerFrame, kInstructionsPerBatch);
        total_instructions += last.instructions_executed;
        if (session.status() != machine::GameSession::Status::Running ||
            last.gpu_command_fault ||
            (last.instructions_executed == 0U &&
             last.stop_reason != machine::RunResult::Executed))
            break;
    }

    const auto& framebuffer = session.core().gpu.framebuffer();
    std::cout << "Frames processed: " << completed_frames + (completed_frames < frame_limit ? 1U : 0U) << "\\n"
              << "Guest instructions executed: " << total_instructions << "\\n"
              << "Session status: " << static_cast<unsigned>(session.status()) << "\\n"
              << "Last stop reason: " << static_cast<unsigned>(last.stop_reason) << "\\n"
              << "Final PC: 0x" << std::hex << session.core().state.pc << std::dec << "\\n"
              << "GPU presents: " << framebuffer.present_count() << "\\n"
              << "Framebuffer: " << framebuffer.width() << "x" << framebuffer.height() << "\\n";

    if (argc == 4) {
        const auto& pixels = framebuffer.front_buffer().empty()
            ? framebuffer.pixels() : framebuffer.front_buffer();
        std::ofstream image(argv[3], std::ios::binary);
        if (!image || !gpu::write_framebuffer_ppm(
                image, framebuffer.width(), framebuffer.height(), pixels)) {
            std::cerr << "Could not write framebuffer image: " << argv[3] << "\\n";
            return 4;
        }
        std::cout << "Framebuffer image written: " << argv[3] << "\\n";
    }

    const bool guest_executed = total_instructions != 0U;
    session.stop();
    return guest_executed ? 0 : 5;
}
