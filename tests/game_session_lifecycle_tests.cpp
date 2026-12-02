#include "onix360/machine/game_session.hpp"

#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <vector>

int main() {
    using onix360::machine::GameSession;
    using onix360::machine::RunResult;
    using onix360::xex::LoadError;

    GameSession session;
    if (session.status() != GameSession::Status::Stopped) {
        std::cerr << "New game session must start stopped\\n";
        return EXIT_FAILURE;
    }

    // A truncated image must be rejected before the 512 MiB guest RAM is
    // allocated, and the failed attempt must leave no stale game identity.
    const std::vector<std::uint8_t> truncated_xex{ 'X', 'E', 'X', '2' };
    const auto failed = session.start_xex_bytes(truncated_xex, "invalid.xex");
    if (failed.status != GameSession::Status::LoadFailed ||
        failed.load_error != LoadError::InvalidFileSize ||
        session.status() != GameSession::Status::LoadFailed ||
        !session.image_path().empty()) {
        std::cerr << "Truncated XEX did not fail cleanly before launch\\n";
        return EXIT_FAILURE;
    }

    const auto inactive_batch = session.run_batch(1);
    if (inactive_batch.stop_reason != RunResult::Paused ||
        inactive_batch.instructions_executed != 0) {
        std::cerr << "Failed session must not execute guest instructions\\n";
        return EXIT_FAILURE;
    }

    session.stop();
    if (session.status() != GameSession::Status::Stopped ||
        !session.image_path().empty()) {
        std::cerr << "Stopping a failed session did not clear its state\\n";
        return EXIT_FAILURE;
    }

    // Repeated stop/start failures must remain deterministic; no guest
    // execution or previous image identity may leak into the next attempt.
    const auto second_failed = session.start_xex_bytes(truncated_xex, "second-invalid.xex");
    if (second_failed.status != GameSession::Status::LoadFailed ||
        second_failed.load_error != LoadError::InvalidFileSize ||
        !session.image_path().empty()) {
        std::cerr << "Second XEX attempt inherited stale session state\\n";
        return EXIT_FAILURE;
    }

    std::cout << "Onix360 GameSession failure/stop lifecycle tests passed\\n";
    return EXIT_SUCCESS;
}
