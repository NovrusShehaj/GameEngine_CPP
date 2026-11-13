// engine/include/render/ktx_loader.h
// M3-03 KTX2 / Basis Universal & BC7/BC5 compressed texture loader + block encoder.
//
// Transcodes KTX2 (UASTC & ETC1S) mip chains directly into GPU-native BC7
// (SRGB / UNORM) for color/metallic-roughness and BC5 (UNORM) for tangent-space
// normal maps, falling back cleanly to RGBA8 if a driver lacks BPTC/RGTC.
#pragma once

#include "rhi/rhi_device.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace ge::render
{

enum class TextureColorSpace : std::uint8_t { SrgbColor, LinearData, LinearNormalMap };

// Loads a .ktx2 file from memory via Basis Universal's ktx2_transcoder and
// uploads all mip levels as BC7_SRGB / BC7_UNORM / BC5_UNORM (or RGBA8 fallback).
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

// Loads PNG/JPEG/TGA/BMP/PSD via stb_image with full GPU mipmap chain and
// explicit sRGB vs Linear format selection.
std::shared_ptr<rhi::ITexture>
loadImageTextureFromMemory(rhi::IDevice& device, const std::uint8_t* data, std::size_t byteSize,
                           bool srgb, bool generateMipmaps, const std::string& debugName,
                           std::string* outError = nullptr);

std::shared_ptr<rhi::ITexture> loadImageTextureFromFile(rhi::IDevice& device,
                                                        const std::filesystem::path& path,
                                                        bool srgb, bool generateMipmaps,
                                                        const std::string& debugName,
                                                        std::string* outError = nullptr);

// Deterministic BC7 Mode-6 (RGBA) and BC5 (RG normal map) block encoders +
// UASTC KTX2 container builder for compressing RGBA8 images into GPU-native
// BC7/BC5 mip pyramids and round-trip testing KTX2 transcoding.
std::vector<std::uint8_t> encodeBC7Mode6(const std::uint8_t* rgbaPixels, std::uint32_t width,
                                         std::uint32_t height);
std::vector<std::uint8_t> encodeBC5Unorm(const std::uint8_t* rgbaPixels, std::uint32_t width,
                                         std::uint32_t height);

std::shared_ptr<rhi::ITexture> createCompressedBC7Texture(rhi::IDevice& device,
                                                          const std::uint8_t* rgbaMip0,
                                                          std::uint32_t width, std::uint32_t height,
                                                          bool srgb, bool buildMipChain,
                                                          const std::string& debugName);

std::shared_ptr<rhi::ITexture>
createCompressedBC5NormalTexture(rhi::IDevice& device, const std::uint8_t* rgbaMip0,
                                 std::uint32_t width, std::uint32_t height, bool buildMipChain,
                                 const std::string& debugName);

// Builds a spec-compliant uncompressed UASTC KTX2 binary in memory from RGBA8
// pixels so tests and runtime utilities can exercise `loadKtx2FromMemory`
// through `basist::ktx2_transcoder` without external CLI tools.
std::vector<std::uint8_t> buildTestUastcKtx2(const std::uint8_t* rgbaPixels, std::uint32_t width,
                                             std::uint32_t height, bool srgb);

std::uint32_t computeMipCount(std::uint32_t width, std::uint32_t height) noexcept;

} // namespace ge::render
