// engine/src/render/screenshot.cpp
// M3-09 Screenshot capture implementation.
#include "render/screenshot.h"

#include "core/log.h"

#include <stb_image_write.h>

#include <cstring>

namespace ge::render
{

std::vector<std::uint8_t> Screenshot::captureTopDownRGBA8(const rhi::IDevice& device,
                                                          const rhi::IFramebuffer* framebuffer,
                                                          std::uint32_t width, std::uint32_t height)
{
    if (width == 0 || height == 0) {
        return {};
    }
    const std::vector<std::uint8_t> bottomUp =
        framebuffer != nullptr ? framebuffer->readPixelsRGBA8(0)
                               : device.readDefaultFramebufferRGBA8(width, height);
    const std::size_t rowBytes = static_cast<std::size_t>(width) * 4u;
    if (bottomUp.size() < rowBytes * height) {
        return {};
    }

    std::vector<std::uint8_t> topDown(bottomUp.size());
    for (std::uint32_t y = 0; y < height; ++y) {
        const std::size_t srcRow = static_cast<std::size_t>(height - 1u - y) * rowBytes;
        const std::size_t dstRow = static_cast<std::size_t>(y) * rowBytes;
        std::memcpy(topDown.data() + dstRow, bottomUp.data() + srcRow, rowBytes);
    }
    return topDown;
}

bool Screenshot::savePng(const rhi::IDevice& device, const rhi::IFramebuffer* framebuffer,
                         std::uint32_t width, std::uint32_t height,
                         const std::filesystem::path& outputPath)
{
    const std::vector<std::uint8_t> pixels =
        captureTopDownRGBA8(device, framebuffer, width, height);
    if (pixels.empty()) {
        GE_LOG_ERROR("Screenshot::savePng: empty pixel readback");
        return false;
    }

    std::error_code ec;
    if (outputPath.has_parent_path()) {
        std::filesystem::create_directories(outputPath.parent_path(), ec);
    }

    const int ok =
        stbi_write_png(outputPath.string().c_str(), static_cast<int>(width),
                       static_cast<int>(height), 4, pixels.data(), static_cast<int>(width * 4u));
    if (ok == 0) {
        GE_LOG_ERROR("Screenshot::savePng: stbi_write_png failed for " << outputPath.string());
        return false;
    }
    GE_LOG_INFO("Screenshot saved: " << outputPath.string() << " (" << width << "x" << height
                                     << ")");
    return true;
}

} // namespace ge::render
