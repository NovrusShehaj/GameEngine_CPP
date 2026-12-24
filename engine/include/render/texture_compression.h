// engine/include/render/texture_compression.h
// M3-03 BC7 (mode 6) / BC5 block encoders and compressed GPU texture creation.
//
// Since M4-07 this header holds only pixel processing the runtime may need
// (procedural textures, fallbacks). Decoding KTX2/PNG/JPEG/TGA/HDR source
// files is tools-only: see tools/importers (D-12).
#pragma once

#include "rhi/rhi_device.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace ge::render
{

enum class TextureColorSpace : std::uint8_t { SrgbColor, LinearData, LinearNormalMap };

// Deterministic BC7 Mode-6 (RGBA) and BC5 (RG normal map) block encoders.
std::vector<std::uint8_t> encodeBC7Mode6(const std::uint8_t* rgbaPixels, std::uint32_t width,
                                         std::uint32_t height);
std::vector<std::uint8_t> encodeBC5Unorm(const std::uint8_t* rgbaPixels, std::uint32_t width,
                                         std::uint32_t height);

// Uploads RGBA8 pixels as a BC7 (or RGBA8 when BPTC is unsupported) texture with
// an optional mip chain.
std::shared_ptr<rhi::ITexture> createCompressedBC7Texture(rhi::IDevice& device,
                                                          const std::uint8_t* rgbaMip0,
                                                          std::uint32_t width, std::uint32_t height,
                                                          bool srgb, bool buildMipChain,
                                                          const std::string& debugName);

std::shared_ptr<rhi::ITexture>
createCompressedBC5NormalTexture(rhi::IDevice& device, const std::uint8_t* rgbaMip0,
                                 std::uint32_t width, std::uint32_t height, bool buildMipChain,
                                 const std::string& debugName);

std::uint32_t computeMipCount(std::uint32_t width, std::uint32_t height) noexcept;

} // namespace ge::render
