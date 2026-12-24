// tools/importers/include/importers/image_import.h
// Source-image loaders (M3-03), tools-only since M4-07 (D-12).
//
// Transcodes KTX2 (UASTC & ETC1S) via Basis Universal into BC7/BC5 (or RGBA8),
// and decodes PNG/JPEG/TGA/BMP/PSD via stb_image, uploading straight to the GPU.
// The cooker, the editor and tests use these; the runtime loads cooked .getex.
#pragma once

#include "render/texture_compression.h"
#include "rhi/rhi_device.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace ge::render
{

std::shared_ptr<rhi::ITexture> loadKtx2FromMemory(rhi::IDevice& device, const std::uint8_t* data,
                                                  std::size_t byteSize,
                                                  TextureColorSpace colorSpace,
                                                  const std::string& debugName,
                                                  std::string* outError = nullptr);

std::shared_ptr<rhi::ITexture> loadKtx2FromFile(rhi::IDevice& device,
                                                const std::filesystem::path& path,
                                                TextureColorSpace colorSpace,
                                                const std::string& debugName,
                                                std::string* outError = nullptr);

std::shared_ptr<rhi::ITexture>
loadImageTextureFromMemory(rhi::IDevice& device, const std::uint8_t* data, std::size_t byteSize,
                           bool srgb, bool generateMipmaps, const std::string& debugName,
                           std::string* outError = nullptr);

std::shared_ptr<rhi::ITexture> loadImageTextureFromFile(rhi::IDevice& device,
                                                        const std::filesystem::path& path,
                                                        bool srgb, bool generateMipmaps,
                                                        const std::string& debugName,
                                                        std::string* outError = nullptr);

// Builds a spec-compliant uncompressed UASTC KTX2 binary in memory from RGBA8
// pixels so tests can exercise loadKtx2FromMemory without external tools.
std::vector<std::uint8_t> buildTestUastcKtx2(const std::uint8_t* rgbaPixels, std::uint32_t width,
                                             std::uint32_t height, bool srgb);

} // namespace ge::render
