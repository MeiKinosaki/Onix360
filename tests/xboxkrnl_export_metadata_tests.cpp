#include "onix360/kernel/xbox360_export_metadata.hpp"

#include <cstdlib>
#include <iostream>

int main() {
    using namespace onix360::kernel;
    int failures = 0;
    const auto check = [&](bool ok, const char* label) {
        if (!ok) { std::cerr << "FAIL: " << label << '\n'; ++failures; }
    };

    struct Expected { std::uint16_t ordinal; std::string_view name; };
    constexpr Expected synchronization_exports[] = {
        {0x0070, "KeInitializeEvent"},
        {0x0074, "KeInitializeSemaphore"},
        {0x0088, "KeReleaseSemaphore"},
        {0x008F, "KeResetEvent"},
        {0x009D, "KeSetEvent"},
        {0x00B0, "KeWaitForSingleObject"},
    };
    for (const auto& expected : synchronization_exports) {
        const auto* item = find_export_metadata("xboxkrnl.exe", expected.ordinal);
        check(item && item->kind == ExportMetadataKind::Function &&
              item->name == expected.name,
              "resolves source-listed Xbox 360 synchronization export metadata");
    }
    check(find_export_metadata("XBOXKRNL.EXE", 0x00B0) != nullptr,
          "matches kernel library names case-insensitively");
    const auto* free_virtual = find_export_metadata("xboxkrnl.exe", 0x00DC);
    check(free_virtual && free_virtual->name == "NtFreeVirtualMemory" &&
          free_virtual->kind == ExportMetadataKind::Function,
          "resolves NtFreeVirtualMemory source-listed export metadata");
    check(find_export_metadata("xboxkrnl.exe", 0x00B1) == nullptr,
          "does not infer adjacent unlisted ordinals");

    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
