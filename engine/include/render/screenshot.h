// engine/include/render/screenshot.h
// M3-09 Screenshot capture to PNG / raw RGBA8 top-down image buffer via RHI readback.
#pragma once

#include "rhi/rhi_device.h"

#include <cstdint>
#include <filesystem>
#include <vector>

namespace ge::render
{

class Screenshot
{
public:
    // Reads RGBA8 pixels from `framebuffer` (or default backbuffer when null),
    // flips OpenGL's bottom-left origin to standard top-left image row order,
    // and returns `width * height * 4` bytes.
    static std::vector<std::uint8_t> captureTopDownRGBA8(const rhi::IDevice& device,
                                                         const rhi::IFramebuffer* framebuffer,
                                                         std::uint32_t width, std::uint32_t height);

    // Captures `framebuffer` (or default backbuffer when null) and writes a
    // lossless PNG file to `outputPath` via `stb_image_write`.
    static bool savePng(const rhi::IDevice& device, const rhi::IFramebuffer* framebuffer,
                        std::uint32_t width, std::uint32_t height,
                        const std::filesystem::path& outputPath);
};

} // namespace ge::render
