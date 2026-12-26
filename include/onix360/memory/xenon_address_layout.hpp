#pragma once
#include <cstdint>
#include <optional>

namespace onix360::memory {

struct XenonAddressLayout {
    static constexpr std::uint32_t virtual_4k_end = 0x40000000U;
    static constexpr std::uint32_t virtual_64k_end = 0x80000000U;
    static constexpr std::uint32_t xex_image_64k_end = 0x8C000000U;
    static constexpr std::uint32_t xex_encrypted_image_64k_end = 0x90000000U;
    static constexpr std::uint32_t xex_image_4k_end = 0xA0000000U;
    static constexpr std::uint32_t physical_64k_end = 0xC0000000U;
    static constexpr std::uint32_t physical_16m_end = 0xE0000000U;
    static constexpr std::uint32_t physical_alias_window_size = 0x20000000U;
};

enum class XenonAddressRegion : std::uint8_t {
    Virtual4K,
    Virtual64K,
    XexImage64K,
    XexEncryptedImage64K,
    XexImage4K,
    Physical64K,
    Physical16M,
    Physical4K,
    Unmapped
};

struct XenonAddressRegionInfo {
    XenonAddressRegion region{XenonAddressRegion::Unmapped};
    std::uint32_t page_size{};
    bool guest_virtual{};
    bool physical_alias{};
    bool encrypted_xex_window{};
};

// Software-visible Xbox 360 guest address-space windows, as modelled by Xenia.
// These ranges describe emulator mapping policy, not the hidden Xenon
// hypervisor/L2 physical-address translation table.
[[nodiscard]] constexpr std::optional<std::uint32_t>
xenon_physical_alias_address(std::uint32_t address) noexcept {
    if (address < XenonAddressLayout::xex_image_4k_end) return std::nullopt;
    return address & (XenonAddressLayout::physical_alias_window_size - 1U);
}

[[nodiscard]] constexpr XenonAddressRegionInfo classify_xenon_address(
    std::uint32_t address) noexcept {
    if (address < XenonAddressLayout::virtual_4k_end)
        return {XenonAddressRegion::Virtual4K, 0x1000U, true, false, false};
    if (address < XenonAddressLayout::virtual_64k_end)
        return {XenonAddressRegion::Virtual64K, 0x10000U, true, false, false};
    if (address < XenonAddressLayout::xex_image_64k_end)
        return {XenonAddressRegion::XexImage64K, 0x10000U, true, false, false};
    if (address < XenonAddressLayout::xex_encrypted_image_64k_end)
        return {XenonAddressRegion::XexEncryptedImage64K, 0x10000U, true, false, true};
    if (address < XenonAddressLayout::xex_image_4k_end)
        return {XenonAddressRegion::XexImage4K, 0x1000U, true, false, false};
    if (address < XenonAddressLayout::physical_64k_end)
        return {XenonAddressRegion::Physical64K, 0x10000U, false, true, false};
    if (address < XenonAddressLayout::physical_16m_end)
        return {XenonAddressRegion::Physical16M, 0x1000000U, false, true, false};
    return {XenonAddressRegion::Physical4K, 0x1000U, false, true, false};
}

} // namespace onix360::memory
