#pragma once

#include <filesystem>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace onix360::storage {

// Returns mounted removable drive roots (USB flash drives and other media
// reported by Windows as DRIVE_REMOVABLE). Fixed disks are deliberately not
// scanned automatically to avoid recursively indexing the Windows/system disk.
class RemovableStorage {
public:
    [[nodiscard]] static std::vector<std::filesystem::path> mounted_roots() {
        std::vector<std::filesystem::path> roots;
#if defined(_WIN32)
        const DWORD mask = GetLogicalDrives();
        for (unsigned index = 0; index < 26; ++index) {
            if ((mask & (1u << index)) == 0) continue;
            wchar_t root[] = {static_cast<wchar_t>(L'A' + index), L':', L'\\', L'\0'};
            if (GetDriveTypeW(root) == DRIVE_REMOVABLE)
                roots.emplace_back(root);
        }
#endif
        return roots;
    }
};

} // namespace onix360::storage
