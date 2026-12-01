#pragma once

#include "onix360/disc/iso_image.hpp"
#include "onix360/xex/xex_image_loader.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace onix360::disc {
enum class DiscLoadError : std::uint8_t {
    None, InvalidDisc, DefaultXexNotFound, InvalidXexExtent,
    DiscReadFailure, XexMetadataInvalid
};
struct DiscLoadDiagnostics {
    DiscLoadError error{DiscLoadError::None};
    std::string detail;
    xex::LoadDiagnostics xex{};
};

// Extracts the executable from XDVDFS. Metadata validation is not a claim
// that a commercial game has booted; the Xenon launch path must still succeed.
class GameDiscLoader {
public:
    [[nodiscard]] static DiscLoadError load_default_xex(
        const std::string& iso_path, xex::FullXexImage& output,
        DiscLoadDiagnostics* diagnostics_out = nullptr) {
        DiscLoadDiagnostics local{};
        auto& d = diagnostics_out ? *diagnostics_out : local;
        d = {};
        const auto fail = [&](DiscLoadError e, const char* message) {
            d.error = e; d.detail = message; return e;
        };
        IsoImage image;
        if (!image.open(iso_path))
            return fail(DiscLoadError::InvalidDisc, image.error().c_str());
        XdvdfsFileEntry executable{};
        if (!image.find_file("default.xex", executable) &&
            !image.find_file("Content/default.xex", executable))
            return fail(DiscLoadError::DefaultXexNotFound,
                        "default.xex not found at root or Content/");
        if (executable.is_directory || executable.size < 24U ||
            executable.size > 512U * 1024U * 1024U)
            return fail(DiscLoadError::InvalidXexExtent,
                        "default.xex has invalid or unsupported size");
        std::vector<std::uint8_t> bytes(executable.size);
        std::uint32_t offset = 0;
        while (offset < executable.size) {
            const auto count = std::min<std::uint32_t>(
                executable.size - offset, 1024U * 1024U);
            if (!image.read_file_range(executable, offset, bytes.data() + offset, count))
                return fail(DiscLoadError::DiscReadFailure,
                            "failed reading default.xex from XDVDFS");
            offset += count;
        }
        if (xex::XexImageLoader::read_complete_bytes(bytes, output, &d.xex) !=
            xex::LoadError::None)
            return fail(DiscLoadError::XexMetadataInvalid,
                        "default.xex metadata validation failed");
        d.error = DiscLoadError::None;
        d.detail.clear();
        return DiscLoadError::None;
    }
};
} // namespace onix360::disc
