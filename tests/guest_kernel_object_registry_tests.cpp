#include "onix360/kernel/guest_kernel_object_registry.hpp"
#include <array>
#include <cstdint>
#include <iostream>

int main() {
    using namespace onix360;
    int failures = 0;
    const auto check = [&](bool ok, const char* message) {
        if (!ok) { std::cerr << "FAIL: " << message << '\n'; ++failures; }
    };

    memory::PhysicalMemory ram(0x8000);
    memory::AddressSpace space;
    check(space.map_page(0x1000, 0x3000, 7) == memory::MemoryResult::Ok,
          "maps guest dispatcher-object page");
    kernel::KernelSynchronization sync;
    kernel::GuestKernelObjectRegistry registry;

    check(registry.initialize_event(0x1000, 0, false, sync, space, ram),
          "initializes guest notification event");
    std::array<std::uint8_t, 4> word{};
    check(ram.read(0x3004, word) == memory::MemoryResult::Ok &&
          word == std::array<std::uint8_t,4>{0,0,0,0},
          "writes event signal state in big-endian guest memory");
    check(registry.set_event(0x1000, sync, space, ram),
          "sets registered guest event");
    check(ram.read(0x3004, word) == memory::MemoryResult::Ok &&
          word == std::array<std::uint8_t,4>{0,0,0,1},
          "publishes signaled state to guest memory");
    check(registry.reset_event(0x1000, sync, space, ram),
          "resets registered guest event");
    check(ram.read(0x3004, word) == memory::MemoryResult::Ok &&
          word == std::array<std::uint8_t,4>{0,0,0,0},
          "publishes reset state to guest memory");
    check(!registry.initialize_event(0x1000, 1, false, sync, space, ram),
          "rejects duplicate guest object address");
    check(!registry.initialize_event(0x5000, 0, false, sync, space, ram),
          "rejects unmapped guest object memory");

    check(registry.initialize_semaphore(0x1020, 2, 3, sync, space, ram),
          "initializes guest semaphore");
    check(ram.read(0x3024, word) == memory::MemoryResult::Ok &&
          word == std::array<std::uint8_t,4>{0,0,0,2},
          "writes semaphore count in big-endian guest memory");
    check(ram.read(0x3030, word) == memory::MemoryResult::Ok &&
          word == std::array<std::uint8_t,4>{0,0,0,3},
          "writes semaphore limit at guest ABI offset 0x10");
    check(registry.release_semaphore(0x1020, 1, sync, space, ram),
          "releases registered guest semaphore");
    check(ram.read(0x3024, word) == memory::MemoryResult::Ok &&
          word == std::array<std::uint8_t,4>{0,0,0,3},
          "publishes updated semaphore count");
    check(!registry.release_semaphore(0x1020, 1, sync, space, ram),
          "rejects release beyond semaphore limit");
    check(!registry.set_event(0x1020, sync, space, ram),
          "rejects event operation on semaphore object");
    return failures == 0 ? 0 : 1;
}
