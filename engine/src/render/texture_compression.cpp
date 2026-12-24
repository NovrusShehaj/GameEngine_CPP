// engine/src/render/texture_compression.cpp
// M3-03 BC7 (mode 6) / BC5 block encoders and compressed GPU texture creation.
// Split from the KTX2/image loader in M4-07: this file processes pixels the
// engine already has; decoding source image files lives in the importers library.
#include "render/texture_compression.h"

#include "core/log.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <utility>

namespace ge::render
{

namespace
{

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

void encodeSingleBC4Channel(const std::array<std::uint8_t, 16>& vals, std::uint8_t out8[8]) noexcept
{
    std::uint8_t minV = 255;
    std::uint8_t maxV = 0;
    for (const std::uint8_t v : vals) {
        minV = std::min(minV, v);
        maxV = std::max(maxV, v);
    }

    out8[0] = maxV;
    out8[1] = minV;

    std::uint64_t indexBits = 0;
    if (maxV > minV) {
        // BC4 palette index ordering: 0=maxV, 1=minV, 2..7=(6..1)*maxV + (1..6)*minV / 7
        static constexpr std::array<std::uint8_t, 8> kStepToBc4Index = {1, 7, 6, 5, 4, 3, 2, 0};
        const int span = static_cast<int>(maxV) - static_cast<int>(minV);
        for (std::size_t i = 0; i < 16; ++i) {
            const int halfSpan = span / 2;
            const int step =
                ((static_cast<int>(vals[i]) - static_cast<int>(minV)) * 7 + halfSpan) / span;
            const std::uint8_t bcIdx =
                kStepToBc4Index[static_cast<std::size_t>(std::clamp(step, 0, 7))];
            indexBits |= (static_cast<std::uint64_t>(bcIdx) << (i * 3u));
        }
    }

    for (std::size_t b = 0; b < 6; ++b) {
        out8[2 + b] = static_cast<std::uint8_t>((indexBits >> (b * 8u)) & 0xFFu);
    }
}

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

std::uint32_t computeMipCount(std::uint32_t width, std::uint32_t height) noexcept
{
    std::uint32_t mips = 1;
    std::uint32_t dim = std::max(width, height);
    while (dim > 1u) {
        dim >>= 1u;
        ++mips;
    }
    return mips;
}

std::vector<std::uint8_t> encodeBC5Unorm(const std::uint8_t* rgbaPixels, std::uint32_t width,
                                         std::uint32_t height)
{
    const std::uint32_t blocksX = std::max(1u, (width + 3u) / 4u);
    const std::uint32_t blocksY = std::max(1u, (height + 3u) / 4u);
    std::vector<std::uint8_t> out(static_cast<std::size_t>(blocksX) * blocksY * 16u, 0u);

    for (std::uint32_t by = 0; by < blocksY; ++by) {
        for (std::uint32_t bx = 0; bx < blocksX; ++bx) {
            std::array<std::uint8_t, 16> rVals{};
            std::array<std::uint8_t, 16> gVals{};
            for (std::uint32_t py = 0; py < 4; ++py) {
                const std::uint32_t sy = std::min(height - 1u, by * 4u + py);
                for (std::uint32_t px = 0; px < 4; ++px) {
                    const std::uint32_t sx = std::min(width - 1u, bx * 4u + px);
                    const std::uint8_t* p =
                        rgbaPixels + (static_cast<std::size_t>(sy) * width + sx) * 4u;
                    rVals[py * 4u + px] = p[0];
                    gVals[py * 4u + px] = p[1];
                }
            }
            std::uint8_t* dst = out.data() + (static_cast<std::size_t>(by) * blocksX + bx) * 16u;
            encodeSingleBC4Channel(rVals, dst);
            encodeSingleBC4Channel(gVals, dst + 8);
        }
    }
    return out;
}

std::vector<std::uint8_t> encodeBC7Mode6(const std::uint8_t* rgbaPixels, std::uint32_t width,
                                         std::uint32_t height)
{
    // Direct analytical 4D endpoint-line projection for BC7 Mode 6
    const std::uint32_t blocksX = std::max(1u, (width + 3u) / 4u);
    const std::uint32_t blocksY = std::max(1u, (height + 3u) / 4u);
    std::vector<std::uint8_t> out(static_cast<std::size_t>(blocksX) * blocksY * 16u, 0u);

    for (std::uint32_t by = 0; by < blocksY; ++by) {
        for (std::uint32_t bx = 0; bx < blocksX; ++bx) {
            std::array<std::array<int, 4>, 16> texels{};
            std::array<int, 4> e0 = {255, 255, 255, 255};
            std::array<int, 4> e1 = {0, 0, 0, 0};

            for (std::uint32_t py = 0; py < 4; ++py) {
                const std::uint32_t sy = std::min(height - 1u, by * 4u + py);
                for (std::uint32_t px = 0; px < 4; ++px) {
                    const std::uint32_t sx = std::min(width - 1u, bx * 4u + px);
                    const std::uint8_t* p =
                        rgbaPixels + (static_cast<std::size_t>(sy) * width + sx) * 4u;
                    const std::size_t idx = py * 4u + px;
                    for (std::size_t c = 0; c < 4; ++c) {
                        texels[idx][c] = p[c];
                        e0[c] = std::min(e0[c], static_cast<int>(p[c]));
                        e1[c] = std::max(e1[c], static_cast<int>(p[c]));
                    }
                }
            }

            const std::uint32_t p0 = static_cast<std::uint32_t>(
                ((e0[0] % 2) + (e0[1] % 2) + (e0[2] % 2) + (e0[3] % 2)) >= 2 ? 1 : 0);
            const std::uint32_t p1 = static_cast<std::uint32_t>(
                ((e1[0] % 2) + (e1[1] % 2) + (e1[2] % 2) + (e1[3] % 2)) >= 2 ? 1 : 0);

            std::array<int, 4> q0{};
            std::array<int, 4> q1{};
            for (std::size_t c = 0; c < 4; ++c) {
                const auto u0 = (static_cast<std::uint32_t>(e0[c]) >> 1u) << 1u;
                const auto u1 = (static_cast<std::uint32_t>(e1[c]) >> 1u) << 1u;
                q0[c] = static_cast<int>(u0 | p0);
                q1[c] = static_cast<int>(u1 | p1);
            }

            const int dx0 = q1[0] - q0[0];
            const int dx1 = q1[1] - q0[1];
            const int dx2 = q1[2] - q0[2];
            const int dx3 = q1[3] - q0[3];
            const int lenSq = dx0 * dx0 + dx1 * dx1 + dx2 * dx2 + dx3 * dx3;

            std::array<std::uint32_t, 16> indices{};
            if (lenSq > 0) {
                for (std::size_t t = 0; t < 16; ++t) {
                    const int dot = (texels[t][0] - q0[0]) * dx0 + (texels[t][1] - q0[1]) * dx1 +
                                    (texels[t][2] - q0[2]) * dx2 + (texels[t][3] - q0[3]) * dx3;
                    const int w = (dot * 15 + (lenSq / 2)) / lenSq;
                    indices[t] = static_cast<std::uint32_t>(std::clamp(w, 0, 15));
                }
            }

            // Anchor index 0 in BC7 Mode 6 has its MSB implicitly 0 (0..7).
            // Swap endpoints and invert 4-bit indices if indices[0] >= 8.
            std::uint32_t finalP0 = p0;
            std::uint32_t finalP1 = p1;
            if (indices[0] >= 8u) {
                std::swap(e0, e1);
                std::swap(finalP0, finalP1);
                for (std::uint32_t& idx : indices) {
                    idx = 15u - idx;
                }
            }

            BitWriter128 bw;
            bw.writeBits(1u << 6u, 7u); // Mode 6 header: 6 zeroes followed by 1
            for (std::size_t c = 0; c < 4; ++c) {
                bw.writeBits(static_cast<std::uint32_t>(e0[c]) >> 1u, 7u);
                bw.writeBits(static_cast<std::uint32_t>(e1[c]) >> 1u, 7u);
            }
            bw.writeBits(finalP0, 1u);
            bw.writeBits(finalP1, 1u);
            bw.writeBits(indices[0] & 0x7u, 3u); // 3-bit anchor index
            for (std::size_t t = 1; t < 16; ++t) {
                bw.writeBits(indices[t] & 0xFu, 4u);
            }

            std::memcpy(out.data() + (static_cast<std::size_t>(by) * blocksX + bx) * 16u,
                        bw.bytes().data(), 16u);
        }
    }
    return out;
}

std::shared_ptr<rhi::ITexture> createCompressedBC7Texture(rhi::IDevice& device,
                                                          const std::uint8_t* rgbaMip0,
                                                          std::uint32_t width, std::uint32_t height,
                                                          bool srgb, bool buildMipChain,
                                                          const std::string& debugName)
{
    const std::uint32_t mips = buildMipChain ? computeMipCount(width, height) : 1u;
    if (!device.capabilities().supportsBC7) {
        rhi::TextureDesc d;
        d.dimension = rhi::TextureDimension::Tex2D;
        d.format = srgb ? rhi::TextureFormat::SRGB8_ALPHA8 : rhi::TextureFormat::RGBA8_UNORM;
        d.width = width;
        d.height = height;
        d.mipLevels = mips;
        d.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::TransferDst;
        d.debugName = debugName;
        auto tex = device.createTexture(d, rgbaMip0, static_cast<std::size_t>(width) * height * 4u);
        if (mips > 1) {
            tex->generateMipmaps();
        }
        return tex;
    }

    rhi::TextureDesc desc;
    desc.dimension = rhi::TextureDimension::Tex2D;
    desc.format = srgb ? rhi::TextureFormat::BC7_SRGB : rhi::TextureFormat::BC7_UNORM;
    desc.width = width;
    desc.height = height;
    desc.mipLevels = mips;
    desc.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::TransferDst;
    desc.debugName = debugName;

    auto tex = device.createTexture(desc);
    std::vector<std::uint8_t> curMip(rgbaMip0,
                                     rgbaMip0 + static_cast<std::size_t>(width) * height * 4u);
    std::uint32_t curW = width;
    std::uint32_t curH = height;

    for (std::uint32_t level = 0; level < mips; ++level) {
        const auto blocks = encodeBC7Mode6(curMip.data(), curW, curH);
        tex->uploadCompressedMip(level, 0, blocks.data(), blocks.size());
        if (level + 1 < mips) {
            curMip = boxDownsampleMip(curMip.data(), curW, curH, srgb);
            curW = std::max(1u, curW >> 1u);
            curH = std::max(1u, curH >> 1u);
        }
    }
    return tex;
}

std::shared_ptr<rhi::ITexture>
createCompressedBC5NormalTexture(rhi::IDevice& device, const std::uint8_t* rgbaMip0,
                                 std::uint32_t width, std::uint32_t height, bool buildMipChain,
                                 const std::string& debugName)
{
    const std::uint32_t mips = buildMipChain ? computeMipCount(width, height) : 1u;
    if (!device.capabilities().supportsBC5) {
        rhi::TextureDesc d;
        d.dimension = rhi::TextureDimension::Tex2D;
        d.format = rhi::TextureFormat::RGBA8_UNORM;
        d.width = width;
        d.height = height;
        d.mipLevels = mips;
        d.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::TransferDst;
        d.debugName = debugName;
        auto tex = device.createTexture(d, rgbaMip0, static_cast<std::size_t>(width) * height * 4u);
        if (mips > 1) {
            tex->generateMipmaps();
        }
        return tex;
    }

    rhi::TextureDesc desc;
    desc.dimension = rhi::TextureDimension::Tex2D;
    desc.format = rhi::TextureFormat::BC5_UNORM;
    desc.width = width;
    desc.height = height;
    desc.mipLevels = mips;
    desc.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::TransferDst;
    desc.debugName = debugName;

    auto tex = device.createTexture(desc);
    std::vector<std::uint8_t> curMip(rgbaMip0,
                                     rgbaMip0 + static_cast<std::size_t>(width) * height * 4u);
    std::uint32_t curW = width;
    std::uint32_t curH = height;

    for (std::uint32_t level = 0; level < mips; ++level) {
        const auto blocks = encodeBC5Unorm(curMip.data(), curW, curH);
        tex->uploadCompressedMip(level, 0, blocks.data(), blocks.size());
        if (level + 1 < mips) {
            curMip = boxDownsampleMip(curMip.data(), curW, curH, false);
            curW = std::max(1u, curW >> 1u);
            curH = std::max(1u, curH >> 1u);
        }
    }
    return tex;
}
} // namespace ge::render
