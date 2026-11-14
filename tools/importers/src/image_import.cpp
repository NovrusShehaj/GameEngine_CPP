// tools/importers/src/image_import.cpp
// M3-03 KTX2 (Basis Universal) and stb_image source-image loading. Tools-only
// since M4-07 (D-12): the shipped runtime loads cooked .getex textures and never
// links these decoders.
#include "importers/image_import.h"

#include "core/log.h"
#include "render/texture_compression.h"

#include <basisu_transcoder.h>
#include <stb_image.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <mutex>
#include <utility>

namespace ge::render
{

namespace
{

void ensureBasisInitialized()
{
    static std::once_flag s_once;
    std::call_once(s_once, [] { basist::basisu_transcoder_init(); });
}

bool readFileBytes(const std::filesystem::path& path, std::vector<std::uint8_t>& out,
                   std::string* outError)
{
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) {
        if (outError != nullptr) {
            *outError = "cannot open file: " + path.string();
        }
        return false;
    }
    const std::streamoff sz = file.tellg();
    if (sz <= 0 || sz > static_cast<std::streamoff>(256ull * 1024ull * 1024ull)) {
        if (outError != nullptr) {
            *outError = "invalid or oversized file: " + path.string();
        }
        return false;
    }
    out.resize(static_cast<std::size_t>(sz));
    file.seekg(0, std::ios::beg);
    file.read(reinterpret_cast<char*>(out.data()), sz);
    return file.gcount() == sz;
}

class BitWriter128
{
public:
    void writeBits(std::uint32_t value, std::uint32_t bitCount) noexcept
    {
        for (std::uint32_t i = 0; i < bitCount && m_bitPos < 128u; ++i) {
            if (((value >> i) & 1u) != 0u) {
                m_bytes[m_bitPos >> 3u] |= static_cast<std::uint8_t>(1u << (m_bitPos & 7u));
            }
            ++m_bitPos;
        }
    }

    const std::array<std::uint8_t, 16>& bytes() const noexcept
    {
        return m_bytes;
    }

private:
    std::array<std::uint8_t, 16> m_bytes{};
    std::uint32_t m_bitPos = 0;
};

std::vector<std::uint8_t> boxDownsampleMip(const std::uint8_t* src, std::uint32_t srcW,
                                           std::uint32_t srcH, bool srgb)
{
    const std::uint32_t dstW = std::max(1u, srcW >> 1u);
    const std::uint32_t dstH = std::max(1u, srcH >> 1u);
    std::vector<std::uint8_t> dst(static_cast<std::size_t>(dstW) * dstH * 4u);

    for (std::uint32_t y = 0; y < dstH; ++y) {
        const std::uint32_t sy0 = std::min(srcH - 1u, y * 2u);
        const std::uint32_t sy1 = std::min(srcH - 1u, y * 2u + 1u);
        for (std::uint32_t x = 0; x < dstW; ++x) {
            const std::uint32_t sx0 = std::min(srcW - 1u, x * 2u);
            const std::uint32_t sx1 = std::min(srcW - 1u, x * 2u + 1u);
            const std::uint8_t* p00 = src + (static_cast<std::size_t>(sy0) * srcW + sx0) * 4u;
            const std::uint8_t* p10 = src + (static_cast<std::size_t>(sy0) * srcW + sx1) * 4u;
            const std::uint8_t* p01 = src + (static_cast<std::size_t>(sy1) * srcW + sx0) * 4u;
            const std::uint8_t* p11 = src + (static_cast<std::size_t>(sy1) * srcW + sx1) * 4u;
            std::uint8_t* outP = dst.data() + (static_cast<std::size_t>(y) * dstW + x) * 4u;
            if (srgb) {
                // Fast gamma-2.0 integer square/sqrt mip filter (avoids std::pow per texel)
                for (int c = 0; c < 3; ++c) {
                    const std::uint32_t sq = (static_cast<std::uint32_t>(p00[c]) * p00[c] +
                                              static_cast<std::uint32_t>(p10[c]) * p10[c] +
                                              static_cast<std::uint32_t>(p01[c]) * p01[c] +
                                              static_cast<std::uint32_t>(p11[c]) * p11[c] + 2u) >>
                                             2u;
                    outP[c] =
                        static_cast<std::uint8_t>(std::lround(std::sqrt(static_cast<float>(sq))));
                }
            } else {
                for (int c = 0; c < 3; ++c) {
                    outP[c] = static_cast<std::uint8_t>(
                        (static_cast<std::uint32_t>(p00[c]) + p10[c] + p01[c] + p11[c] + 2u) >> 2u);
                }
            }
            outP[3] = static_cast<std::uint8_t>(
                (static_cast<std::uint32_t>(p00[3]) + p10[3] + p01[3] + p11[3] + 2u) >> 2u);
        }
    }
    return dst;
}
} // namespace

std::shared_ptr<rhi::ITexture> loadKtx2FromMemory(rhi::IDevice& device, const std::uint8_t* data,
                                                  std::size_t byteSize,
                                                  TextureColorSpace colorSpace,
                                                  const std::string& debugName,
                                                  std::string* outError)
{
    if (data == nullptr || byteSize == 0 || byteSize > 0x7FFFFFFFu) {
        if (outError != nullptr) {
            *outError = "empty or oversized KTX2 buffer";
        }
        return nullptr;
    }

    ensureBasisInitialized();

    basist::ktx2_transcoder transcoder;
    if (!transcoder.init(data, static_cast<std::uint32_t>(byteSize))) {
        if (outError != nullptr) {
            *outError = "ktx2_transcoder::init rejected input";
        }
        return nullptr;
    }
    if (!transcoder.start_transcoding()) {
        if (outError != nullptr) {
            *outError = "ktx2_transcoder::start_transcoding failed";
        }
        return nullptr;
    }

    const rhi::DeviceCapabilities& caps = device.capabilities();
    basist::transcoder_texture_format basisFmt = basist::transcoder_texture_format::cTFRGBA32;
    rhi::TextureFormat rhiFmt = (colorSpace == TextureColorSpace::SrgbColor)
                                    ? rhi::TextureFormat::SRGB8_ALPHA8
                                    : rhi::TextureFormat::RGBA8_UNORM;
    bool compressedOut = false;

    if (colorSpace == TextureColorSpace::LinearNormalMap && caps.supportsBC5) {
        basisFmt = basist::transcoder_texture_format::cTFBC5_RG;
        rhiFmt = rhi::TextureFormat::BC5_UNORM;
        compressedOut = true;
    } else if (caps.supportsBC7) {
        basisFmt = basist::transcoder_texture_format::cTFBC7_RGBA;
        rhiFmt = (colorSpace == TextureColorSpace::SrgbColor) ? rhi::TextureFormat::BC7_SRGB
                                                              : rhi::TextureFormat::BC7_UNORM;
        compressedOut = true;
    }

    const std::uint32_t levels = std::max(1u, transcoder.get_levels());
    const std::uint32_t faces = std::max(1u, transcoder.get_faces());

    rhi::TextureDesc desc;
    desc.dimension = (faces == 6u) ? rhi::TextureDimension::TexCube : rhi::TextureDimension::Tex2D;
    desc.format = rhiFmt;
    desc.width = transcoder.get_width();
    desc.height = transcoder.get_height();
    desc.arrayLayers = faces;
    desc.mipLevels = levels;
    desc.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::TransferDst;
    desc.debugName = debugName;

    auto texture = device.createTexture(desc);

    for (std::uint32_t mip = 0; mip < levels; ++mip) {
        for (std::uint32_t face = 0; face < faces; ++face) {
            basist::ktx2_image_level_info info{};
            if (!transcoder.get_image_level_info(info, mip, 0, face)) {
                if (outError != nullptr) {
                    *outError = "ktx2_transcoder::get_image_level_info failed";
                }
                return nullptr;
            }

            if (compressedOut) {
                const std::uint32_t totalBlocks = info.m_total_blocks;
                const std::size_t byteLen = static_cast<std::size_t>(totalBlocks) * 16u;
                std::vector<std::uint8_t> blockBytes(byteLen);
                if (!transcoder.transcode_image_level(mip, 0, face, blockBytes.data(), totalBlocks,
                                                      basisFmt)) {
                    if (outError != nullptr) {
                        *outError = "ktx2_transcoder::transcode_image_level (BC7/BC5) failed";
                    }
                    return nullptr;
                }
                texture->uploadCompressedMip(mip, face, blockBytes.data(), blockBytes.size());
            } else {
                const std::uint32_t totalPixels = info.m_orig_width * info.m_orig_height;
                std::vector<std::uint8_t> rgba(static_cast<std::size_t>(totalPixels) * 4u);
                if (!transcoder.transcode_image_level(mip, 0, face, rgba.data(), totalPixels,
                                                      basisFmt)) {
                    if (outError != nullptr) {
                        *outError = "ktx2_transcoder::transcode_image_level (RGBA32) failed";
                    }
                    return nullptr;
                }
                texture->uploadMip(mip, face, rgba.data(), rgba.size());
            }
        }
    }

    return texture;
}

std::shared_ptr<rhi::ITexture> loadKtx2FromFile(rhi::IDevice& device,
                                                const std::filesystem::path& path,
                                                TextureColorSpace colorSpace,
                                                const std::string& debugName, std::string* outError)
{
    std::vector<std::uint8_t> bytes;
    if (!readFileBytes(path, bytes, outError)) {
        return nullptr;
    }
    return loadKtx2FromMemory(device, bytes.data(), bytes.size(), colorSpace, debugName, outError);
}

std::shared_ptr<rhi::ITexture>
loadImageTextureFromMemory(rhi::IDevice& device, const std::uint8_t* data, std::size_t byteSize,
                           bool srgb, bool generateMipmaps, const std::string& debugName,
                           std::string* outError)
{
    if (data == nullptr || byteSize == 0 || byteSize > 0x7FFFFFFFu) {
        if (outError != nullptr) {
            *outError = "empty image buffer";
        }
        return nullptr;
    }

    int w = 0;
    int h = 0;
    int comp = 0;
    stbi_uc* decoded =
        stbi_load_from_memory(data, static_cast<int>(byteSize), &w, &h, &comp, STBI_rgb_alpha);
    if (decoded == nullptr || w <= 0 || h <= 0) {
        if (outError != nullptr) {
            const char* reason = stbi_failure_reason();
            *outError = reason != nullptr ? reason : "stbi_load_from_memory failed";
        }
        if (decoded != nullptr) {
            stbi_image_free(decoded);
        }
        return nullptr;
    }

    const auto uw = static_cast<std::uint32_t>(w);
    const auto uh = static_cast<std::uint32_t>(h);
    const std::uint32_t mips = generateMipmaps ? computeMipCount(uw, uh) : 1u;

    rhi::TextureDesc desc;
    desc.dimension = rhi::TextureDimension::Tex2D;
    desc.format = srgb ? rhi::TextureFormat::SRGB8_ALPHA8 : rhi::TextureFormat::RGBA8_UNORM;
    desc.width = uw;
    desc.height = uh;
    desc.mipLevels = mips;
    desc.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::TransferDst;
    desc.debugName = debugName;

    std::shared_ptr<rhi::ITexture> tex;
    try {
        tex = device.createTexture(desc, decoded, static_cast<std::size_t>(uw) * uh * 4u);
        if (mips > 1u) {
            tex->generateMipmaps();
        }
    } catch (const std::exception& err) {
        stbi_image_free(decoded);
        if (outError != nullptr) {
            *outError = err.what();
        }
        return nullptr;
    }

    stbi_image_free(decoded);
    return tex;
}

std::shared_ptr<rhi::ITexture>
loadImageTextureFromFile(rhi::IDevice& device, const std::filesystem::path& path, bool srgb,
                         bool generateMipmaps, const std::string& debugName, std::string* outError)
{
    std::vector<std::uint8_t> bytes;
    if (!readFileBytes(path, bytes, outError)) {
        return nullptr;
    }
    return loadImageTextureFromMemory(device, bytes.data(), bytes.size(), srgb, generateMipmaps,
                                      debugName, outError);
}

std::vector<std::uint8_t> buildTestUastcKtx2(const std::uint8_t* rgbaPixels, std::uint32_t width,
                                             std::uint32_t height, bool srgb)
{
    const std::uint32_t mips = computeMipCount(width, height);
    std::vector<std::vector<std::uint8_t>> mipPayloads(mips);

    std::vector<std::uint8_t> curRgba(rgbaPixels,
                                      rgbaPixels + static_cast<std::size_t>(width) * height * 4u);
    std::uint32_t curW = width;
    std::uint32_t curH = height;

    for (std::uint32_t m = 0; m < mips; ++m) {
        const std::uint32_t bxCount = std::max(1u, (curW + 3u) / 4u);
        const std::uint32_t byCount = std::max(1u, (curH + 3u) / 4u);
        std::vector<std::uint8_t> blocks(static_cast<std::size_t>(bxCount) * byCount * 16u, 0u);

        for (std::uint32_t by = 0; by < byCount; ++by) {
            for (std::uint32_t bx = 0; bx < bxCount; ++bx) {
                std::uint32_t rSum = 0;
                std::uint32_t gSum = 0;
                std::uint32_t bSum = 0;
                std::uint32_t aSum = 0;
                for (std::uint32_t py = 0; py < 4; ++py) {
                    const std::uint32_t sy = std::min(curH - 1u, by * 4u + py);
                    for (std::uint32_t px = 0; px < 4; ++px) {
                        const std::uint32_t sx = std::min(curW - 1u, bx * 4u + px);
                        const std::uint8_t* p =
                            curRgba.data() + (static_cast<std::size_t>(sy) * curW + sx) * 4u;
                        rSum += p[0];
                        gSum += p[1];
                        bSum += p[2];
                        aSum += p[3];
                    }
                }
                // UASTC Mode 8 (SOLID_COLOR): 7-bit mode code 0b0011111 (0x1F) + R8 + G8 + B8 + A8
                BitWriter128 bw;
                bw.writeBits(0x1Fu, 7u);
                bw.writeBits((rSum + 8u) >> 4u, 8u);
                bw.writeBits((gSum + 8u) >> 4u, 8u);
                bw.writeBits((bSum + 8u) >> 4u, 8u);
                bw.writeBits((aSum + 8u) >> 4u, 8u);
                std::memcpy(blocks.data() + (static_cast<std::size_t>(by) * bxCount + bx) * 16u,
                            bw.bytes().data(), 16u);
            }
        }
        mipPayloads[m] = std::move(blocks);
        if (m + 1 < mips) {
            curRgba = boxDownsampleMip(curRgba.data(), curW, curH, srgb);
            curW = std::max(1u, curW >> 1u);
            curH = std::max(1u, curH >> 1u);
        }
    }

    const std::uint32_t headerBytes = 80u;
    const std::uint32_t levelIndexBytes = mips * 24u;
    const std::uint32_t dfdOffset = headerBytes + levelIndexBytes;
    const std::uint32_t dfdBytes = 44u;
    std::uint64_t dataCursor =
        ((static_cast<std::uint64_t>(dfdOffset) + dfdBytes + 15ull) / 16ull) * 16ull;

    struct RawLevelIndex {
        std::uint64_t byteOffset = 0;
        std::uint64_t byteLength = 0;
        std::uint64_t uncompressedByteLength = 0;
    };
    std::vector<RawLevelIndex> levelIndices(mips);
    for (int m = static_cast<int>(mips) - 1; m >= 0; --m) {
        const auto idx = static_cast<std::size_t>(m);
        const std::uint64_t len = mipPayloads[idx].size();
        levelIndices[idx] = RawLevelIndex{dataCursor, len, len};
        dataCursor = ((dataCursor + len + 15ull) / 16ull) * 16ull;
    }

    // 44-byte Khronos Basic DFD for UASTC LDR 4x4 RGBA
    std::array<std::uint32_t, 11> dfd{};
    dfd[0] = dfdBytes;
    dfd[1] = (0u << 16u) | 0u;  // vendorId=0, descriptorType=0
    dfd[2] = (40u << 16u) | 2u; // versionNumber=2, descriptorBlockSize=40
    const std::uint32_t transfer =
        srgb ? basist::KTX2_KHR_DF_TRANSFER_SRGB : basist::KTX2_KHR_DF_TRANSFER_LINEAR;
    dfd[3] = static_cast<std::uint32_t>(basist::KTX2_KDF_DF_MODEL_UASTC_LDR_4X4) |
             (static_cast<std::uint32_t>(basist::KTX2_DF_PRIMARIES_BT709) << 8u) |
             (transfer << 16u);
    dfd[4] = 3u | (3u << 8u); // 4x4 block (dim - 1 = 3)
    dfd[5] = 16u;             // bytesPlane0 = 16
    dfd[6] = 0u;
    dfd[7] =
        (127u << 16u) | (static_cast<std::uint32_t>(basist::KTX2_DF_CHANNEL_UASTC_RGBA) << 24u);
    dfd[8] = 0u;
    dfd[9] = 0u;
    dfd[10] = 0xFFFFFFFFu;

    const std::size_t outSize =
        std::max<std::size_t>(headerBytes + dfdBytes, static_cast<std::size_t>(dataCursor));
    std::vector<std::uint8_t> out(outSize, 0u);
    auto writeLe32 = [&](std::size_t off, std::uint32_t v) {
        out[off + 0] = static_cast<std::uint8_t>(v & 0xFFu);
        out[off + 1] = static_cast<std::uint8_t>((v >> 8u) & 0xFFu);
        out[off + 2] = static_cast<std::uint8_t>((v >> 16u) & 0xFFu);
        out[off + 3] = static_cast<std::uint8_t>((v >> 24u) & 0xFFu);
    };
    auto writeLe64 = [&](std::size_t off, std::uint64_t v) {
        writeLe32(off, static_cast<std::uint32_t>(v & 0xFFFFFFFFull));
        writeLe32(off + 4u, static_cast<std::uint32_t>(v >> 32u));
    };

    std::memcpy(out.data(), basist::g_ktx2_file_identifier, 12);
    writeLe32(12, basist::KTX2_VK_FORMAT_UNDEFINED);
    writeLe32(16, 1u);     // typeSize
    writeLe32(20, width);  // pixelWidth
    writeLe32(24, height); // pixelHeight
    writeLe32(28, 0u);     // pixelDepth
    writeLe32(32, 0u);     // layerCount
    writeLe32(36, 1u);     // faceCount
    writeLe32(40, mips);   // levelCount
    writeLe32(44, basist::KTX2_SS_NONE);
    writeLe32(48, dfdOffset);
    writeLe32(52, dfdBytes);
    writeLe32(56, 0u);   // kvdByteOffset
    writeLe32(60, 0u);   // kvdByteLength
    writeLe64(64, 0ull); // sgdByteOffset
    writeLe64(72, 0ull); // sgdByteLength

    for (std::size_t m = 0; m < mips; ++m) {
        const std::size_t idxOff = headerBytes + m * 24u;
        writeLe64(idxOff + 0u, levelIndices[m].byteOffset);
        writeLe64(idxOff + 8u, levelIndices[m].byteLength);
        writeLe64(idxOff + 16u, levelIndices[m].uncompressedByteLength);
    }

    std::memcpy(out.data() + dfdOffset, dfd.data(), dfdBytes);
    for (std::size_t m = 0; m < mips; ++m) {
        const std::uint64_t off = levelIndices[m].byteOffset;
        std::memcpy(out.data() + off, mipPayloads[m].data(), mipPayloads[m].size());
    }
    return out;
}
} // namespace ge::render
