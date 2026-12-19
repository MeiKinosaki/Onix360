#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace onix360::kernel {

// Names, ordinals and kinds transcribed from Xenia's public export tables.
// This is metadata only: an entry is NOT a callable implementation until a
// matching host service and guest trampoline are registered in KernelRuntime.
enum class ExportMetadataKind : std::uint8_t { Function, Variable };

struct ExportMetadata {
    std::string_view library;
    std::uint16_t ordinal;
    std::string_view name;
    ExportMetadataKind kind;
};

inline constexpr std::array<ExportMetadata, 65> kKnownExportMetadata{{
    {"xboxkrnl.exe", 0x0001, "DbgBreakPoint", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x0002, "DbgBreakPointWithStatus", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x0003, "DbgPrint", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x0004, "DbgPrompt", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x0009, "ExAllocatePool", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x000A, "ExAllocatePoolWithTag", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x000C, "ExConsoleGameRegion", ExportMetadataKind::Variable},
    {"xboxkrnl.exe", 0x000D, "ExCreateThread", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x000F, "ExFreePool", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x005A, "KeDelayExecutionThread", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x0010, "ExGetXConfigSetting", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x0066, "KeGetCurrentProcessType", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x00CC, "NtAllocateVirtualMemory", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x00DC, "NtFreeVirtualMemory", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x00E1, "NtProtectVirtualMemory", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x00EE, "NtQueryVirtualMemory", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x0125, "RtlEnterCriticalSection", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x012E, "RtlInitializeCriticalSection", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x012F, "RtlInitializeCriticalSectionAndSpinCount", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x0130, "RtlLeaveCriticalSection", ExportMetadataKind::Function},
    {"xam.xex", 0x0001, "NetDll_WSAStartup", ExportMetadataKind::Function},
    {"xam.xex", 0x0002, "NetDll_WSACleanup", ExportMetadataKind::Function},
    {"xam.xex", 0x0003, "NetDll_socket", ExportMetadataKind::Function},
    {"xam.xex", 0x0004, "NetDll_closesocket", ExportMetadataKind::Function},
    {"xam.xex", 0x0005, "NetDll_shutdown", ExportMetadataKind::Function},
    {"xam.xex", 0x0006, "NetDll_ioctlsocket", ExportMetadataKind::Function},
    {"xam.xex", 0x0191, "XamInputGetState", ExportMetadataKind::Function},
    {"xam.xex", 0x0192, "XamInputGetCapabilities", ExportMetadataKind::Function},
    {"xam.xex", 0x0193, "XamInputSetState", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x0070, "KeInitializeEvent", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x0074, "KeInitializeSemaphore", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x0088, "KeReleaseSemaphore", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x008F, "KeResetEvent", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x009D, "KeSetEvent", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x00B0, "KeWaitForSingleObject", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x00CF, "NtClose", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x00DF, "NtOpenFile", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x00E8, "NtQueryInformationFile", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x00F0, "NtReadFile", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x0019, "ExTerminateThread", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x001A, "ExTerminateTitleProcess", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x0054, "KeCancelTimer", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x006F, "KeInitializeDpc", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x007B, "KeInsertQueueDpc", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x0092, "KeResumeThread", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x00A6, "KeSetTimer", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x00A9, "KeSuspendThread", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x00AF, "KeWaitForMultipleObjects", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x00B9, "MmAllocatePhysicalMemory", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x00BA, "MmAllocatePhysicalMemoryEx", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x00BD, "MmFreePhysicalMemory", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x00BE, "MmGetPhysicalAddress", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x00D2, "NtCreateFile", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x00D9, "NtDeviceIoControlFile", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x00E4, "NtQueryDirectoryFile", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x00FF, "NtWriteFile", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x0197, "XexGetProcedureAddress", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x0198, "XexLoadExecutable", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x0199, "XexLoadImage", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x01D3, "VdSetDisplayMode", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x01E6, "XInputdReadState", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x01F5, "XAudioSubmitRenderDriverFrame", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x0225, "XMAInitializeContext", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x00E8, "NtQueryInformationFile", ExportMetadataKind::Function},
    {"xboxkrnl.exe", 0x00F0, "NtReadFile", ExportMetadataKind::Function},
}};

[[nodiscard]] constexpr char export_ascii_lower(char ch) noexcept {
    return ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch + ('a' - 'A')) : ch;
}

[[nodiscard]] constexpr bool export_library_equal(
    std::string_view left, std::string_view right) noexcept {
    if (left.size() != right.size()) return false;
    for (std::size_t i = 0; i < left.size(); ++i) {
        if (export_ascii_lower(left[i]) != export_ascii_lower(right[i]))
            return false;
    }
    return true;
}

[[nodiscard]] constexpr const ExportMetadata* find_export_metadata(
    std::string_view library, std::uint16_t ordinal) noexcept {
    for (const auto& item : kKnownExportMetadata) {
        if (export_library_equal(item.library, library) &&
            item.ordinal == ordinal) return &item;
    }
    return nullptr;
}

} // namespace onix360::kernel
