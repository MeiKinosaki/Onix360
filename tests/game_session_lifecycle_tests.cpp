#include "onix360/machine/game_session.hpp"

#include <cstdint>
#include <filesystem>
#include <fstream>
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

    // An invalid STFS package must be rejected by the package launch
    // entry point without leaving a running session or allocating guest RAM.
    const auto bad_package = std::filesystem::temp_directory_path() /
        "onix360_invalid_stfs_launch_test.bin";
    {
        std::ofstream out(bad_package, std::ios::binary);
        out << "not an STFS package";
    }
    const auto package_failed = session.start_stfs_package(bad_package);
    std::error_code cleanup_error;
    std::filesystem::remove(bad_package, cleanup_error);
    if (package_failed.status != GameSession::Status::LoadFailed ||
        package_failed.package_error == onix360::storage::StfsParseError::None ||
        session.status() != GameSession::Status::LoadFailed ||
        !session.image_path().empty()) {
        std::cerr << "Invalid STFS package did not fail cleanly before launch\\n";
        return EXIT_FAILURE;
    }

    // An extracted GOD directory must locate default.xex recursively and
    // reject a directory without one before allocating guest RAM.
    const auto bad_god = std::filesystem::temp_directory_path() / "onix360_invalid_god_directory";
    std::error_code god_ec;
    std::filesystem::remove_all(bad_god, god_ec);
    std::filesystem::create_directories(bad_god / "00007000", god_ec);
    if (god_ec) return EXIT_FAILURE;
    const auto god_failed = session.start_god_directory(bad_god);
    std::filesystem::remove_all(bad_god, god_ec);
    if (god_failed.status != GameSession::Status::LoadFailed ||
        god_failed.package_error != onix360::storage::StfsParseError::InvalidDirectoryEntry ||
        session.status() != GameSession::Status::LoadFailed || !session.image_path().empty()) {
        std::cerr << "Invalid extracted GOD directory did not fail cleanly\\n";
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
