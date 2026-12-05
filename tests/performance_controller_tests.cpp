#include "onix360/machine/performance_controller.hpp"
#include <cstdlib>

int main() {
    using onix360::machine::PerformanceController;
    PerformanceController performance;
    if (performance.scale_instruction_budget(20000) != 20000) return EXIT_FAILURE;
    performance.set_cpu_clock_percent(150);
    if (performance.scale_instruction_budget(20000) != 30000) return EXIT_FAILURE;
    performance.set_cpu_clock_percent(50);
    if (performance.scale_instruction_budget(20000) != 10000) return EXIT_FAILURE;
    performance.set_cpu_cycle_skip(1);
    if (performance.scale_instruction_budget(20000) != 5000) return EXIT_FAILURE;
    performance.set_cpu_cycle_skip(3);
    if (performance.scale_instruction_budget(20000) != 2500) return EXIT_FAILURE;
    performance.set_cpu_cycle_skip(999);
    if (performance.cpu_cycle_skip() != 3) return EXIT_FAILURE;
    performance.set_cpu_cycle_skip(0);
    performance.set_cpu_clock_percent(999);
    if (performance.cpu_clock_percent() != 200) return EXIT_FAILURE;
    performance.set_cpu_clock_percent(0);
    if (performance.cpu_clock_percent() != 50) return EXIT_FAILURE;
    performance.configure_frame_pacing(false, 60, 0);
    if (!performance.should_present()) return EXIT_FAILURE;
    performance.configure_frame_pacing(false, 60, 2);
    if (performance.should_present()) return EXIT_FAILURE;
    if (performance.should_present()) return EXIT_FAILURE;
    if (!performance.should_present()) return EXIT_FAILURE;
    performance.configure_frame_pacing(false, 0, 0);
    if (performance.target_fps() != 0) return EXIT_FAILURE;
    return EXIT_SUCCESS;
}
