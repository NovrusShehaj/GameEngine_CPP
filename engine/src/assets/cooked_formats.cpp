// engine/src/assets/cooked_formats.cpp
#include "assets/cooked_formats.h"

#include <meshoptimizer.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

namespace ge::assets
{

namespace
{

constexpr std::size_t kMaxStringLength = std::size_t{1024} * 1024u;
constexpr std::size_t kMaxShaderSourceLength = std::size_t{8} * 1024u * 1024u;
constexpr std::uint32_t kMaxLodCount = 16;
constexpr std::uint32_t kMaxSubMeshCount = 65536;
constexpr std::uint32_t kMaxVertexCount = 16 * 1024 * 1024;
constexpr std::uint32_t kMaxIndexCount = 64 * 1024 * 1024;
constexpr std::uint32_t kMaxMipCount = 32;
constexpr std::uint64_t kMaxMipByteSize = 256ull * 1024ull * 1024ull;
constexpr std::uint64_t kMaxAudioSamples = 128ull * 1024ull * 1024ull;
constexpr std::uint32_t kMaxSceneNodes = 262144;
constexpr std::uint32_t kMaxPermutations = 1024;

class BinaryWriter
{
public:
    void reserve(std::size_t cap)
    {
        m_bytes.reserve(cap);
    }

    void writeBytes(const void* data, std::size_t len)
    {
        if (len == 0) {
            return;
        }
        const auto* p = static_cast<const std::uint8_t*>(data);
        m_bytes.insert(m_bytes.end(), p, p + len);
    }

    void writeU8(std::uint8_t v)
    {
        m_bytes.push_back(v);
    }

    void writeU16(std::uint16_t v)
    {
        m_bytes.push_back(static_cast<std::uint8_t>(v & 0xFFu));
        m_bytes.push_back(static_cast<std::uint8_t>((static_cast<unsigned int>(v) >> 8u) & 0xFFu));
    }

    void writeU32(std::uint32_t v)
    {
        m_bytes.push_back(static_cast<std::uint8_t>(v & 0xFFu));
        m_bytes.push_back(static_cast<std::uint8_t>((v >> 8u) & 0xFFu));
        m_bytes.push_back(static_cast<std::uint8_t>((v >> 16u) & 0xFFu));
        m_bytes.push_back(static_cast<std::uint8_t>((v >> 24u) & 0xFFu));
    }

    void writeI32(std::int32_t v)
    {
        writeU32(static_cast<std::uint32_t>(v));
    }

    void writeU64(std::uint64_t v)
    {
        for (unsigned int shift = 0; shift < 64u; shift += 8u) {
            m_bytes.push_back(static_cast<std::uint8_t>((v >> shift) & 0xFFu));
        }
    }

    void writeF32(float v)
    {
        if (v == 0.0f) {
            v = 0.0f;
        }
        std::uint32_t bits = 0;
        std::memcpy(&bits, &v, sizeof(float));
        writeU32(bits);
    }

    void writeF64(double v)
    {
        if (v == 0.0) {
            v = 0.0;
        }
        std::uint64_t bits = 0;
        std::memcpy(&bits, &v, sizeof(double));
        writeU64(bits);
    }

    void writeVec2(const glm::vec2& v)
    {
        writeF32(v.x);
        writeF32(v.y);
    }

    void writeVec3(const glm::vec3& v)
    {
        writeF32(v.x);
        writeF32(v.y);
        writeF32(v.z);
    }

    void writeDVec3(const glm::dvec3& v)
    {
        writeF64(v.x);
        writeF64(v.y);
        writeF64(v.z);
    }

    void writeVec4(const glm::vec4& v)
    {
        writeF32(v.x);
        writeF32(v.y);
        writeF32(v.z);
        writeF32(v.w);
    }

    void writeQuat(const glm::quat& q)
    {
        writeF32(q.w);
        writeF32(q.x);
        writeF32(q.y);
        writeF32(q.z);
    }

    void writeGuid(const AssetGuid& g)
    {
        writeU64(g.hi);
        writeU64(g.lo);
    }

    void writeString(std::string_view sv)
    {
        writeU32(static_cast<std::uint32_t>(sv.size()));
        writeBytes(sv.data(), sv.size());
    }

    std::vector<std::uint8_t> take() noexcept
    {
        return std::move(m_bytes);
    }

private:
    std::vector<std::uint8_t> m_bytes;
};

class BinaryReader
{
public:
    explicit BinaryReader(std::span<const std::uint8_t> bytes) noexcept : m_bytes(bytes) {}

    std::size_t remaining() const noexcept
    {
        return m_offset <= m_bytes.size() ? (m_bytes.size() - m_offset) : 0;
    }

    bool readBytes(void* dst, std::size_t len) noexcept
    {
        if (remaining() < len) {
            return false;
        }
        if (len > 0) {
            std::memcpy(dst, m_bytes.data() + m_offset, len);
            m_offset += len;
        }
        return true;
    }

    bool readU8(std::uint8_t& out) noexcept
    {
        if (remaining() < 1) {
            return false;
        }
        out = m_bytes[m_offset++];
        return true;
    }

    bool readU16(std::uint16_t& out) noexcept
    {
        if (remaining() < 2) {
            return false;
        }
        out = static_cast<std::uint16_t>(m_bytes[m_offset]) |
              static_cast<std::uint16_t>(static_cast<std::uint16_t>(m_bytes[m_offset + 1]) << 8u);
        m_offset += 2;
        return true;
    }

    bool readU32(std::uint32_t& out) noexcept
    {
        if (remaining() < 4) {
            return false;
        }
        out = static_cast<std::uint32_t>(m_bytes[m_offset]) |
              (static_cast<std::uint32_t>(m_bytes[m_offset + 1]) << 8u) |
              (static_cast<std::uint32_t>(m_bytes[m_offset + 2]) << 16u) |
              (static_cast<std::uint32_t>(m_bytes[m_offset + 3]) << 24u);
        m_offset += 4;
        return true;
    }

    bool readI32(std::int32_t& out) noexcept
    {
        std::uint32_t u = 0;
        if (!readU32(u)) {
            return false;
        }
        out = static_cast<std::int32_t>(u);
        return true;
    }

    bool readU64(std::uint64_t& out) noexcept
    {
        if (remaining() < 8) {
            return false;
        }
        std::uint64_t v = 0;
        for (unsigned int i = 0; i < 8u; ++i) {
            v |= static_cast<std::uint64_t>(m_bytes[m_offset + i]) << (i * 8u);
        }
        m_offset += 8;
        out = v;
        return true;
    }

    bool readF32(float& out) noexcept
    {
        std::uint32_t bits = 0;
        if (!readU32(bits)) {
            return false;
        }
        std::memcpy(&out, &bits, sizeof(float));
        return std::isfinite(out);
    }

    bool readF64(double& out) noexcept
    {
        std::uint64_t bits = 0;
        if (!readU64(bits)) {
            return false;
        }
        std::memcpy(&out, &bits, sizeof(double));
        return std::isfinite(out);
    }

    bool readVec2(glm::vec2& out) noexcept
    {
        return readF32(out.x) && readF32(out.y);
    }

    bool readVec3(glm::vec3& out) noexcept
    {
        return readF32(out.x) && readF32(out.y) && readF32(out.z);
    }

    bool readDVec3(glm::dvec3& out) noexcept
    {
        return readF64(out.x) && readF64(out.y) && readF64(out.z);
    }

    bool readVec4(glm::vec4& out) noexcept
    {
        return readF32(out.x) && readF32(out.y) && readF32(out.z) && readF32(out.w);
    }

    bool readQuat(glm::quat& out) noexcept
    {
        return readF32(out.w) && readF32(out.x) && readF32(out.y) && readF32(out.z);
    }

    bool readGuid(AssetGuid& out) noexcept
    {
        return readU64(out.hi) && readU64(out.lo);
    }

    bool readString(std::string& out, std::size_t maxLen = kMaxStringLength)
    {
        std::uint32_t len = 0;
        if (!readU32(len) || len > maxLen || remaining() < len) {
            return false;
        }
        out.assign(reinterpret_cast<const char*>(m_bytes.data() + m_offset), len);
        m_offset += len;
        return true;
    }

    bool readSubSpan(std::size_t len, std::span<const std::uint8_t>& outSpan) noexcept
    {
        if (remaining() < len) {
            return false;
        }
        outSpan = m_bytes.subspan(m_offset, len);
        m_offset += len;
        return true;
    }

private:
    std::span<const std::uint8_t> m_bytes;
    std::size_t m_offset = 0;
};

float srgbToLinearByte(std::uint8_t c) noexcept
{
    const float s = static_cast<float>(c) / 255.0f;
    return (s <= 0.04045f) ? (s / 12.92f) : std::pow((s + 0.055f) / 1.055f, 2.4f);
}

std::uint8_t linearToSrgbByte(float l) noexcept
{
    l = std::clamp(l, 0.0f, 1.0f);
    const float s = (l <= 0.0031308f) ? (l * 12.92f) : (1.055f * std::pow(l, 1.0f / 2.4f) - 0.055f);
    return static_cast<std::uint8_t>(std::lround(std::clamp(s * 255.0f, 0.0f, 255.0f)));
}

std::vector<std::uint8_t> downsampleRgbaMip(const std::uint8_t* src, std::uint32_t srcW,
                                            std::uint32_t srcH, std::uint32_t dstW,
                                            std::uint32_t dstH, std::uint8_t colorSpace)
{
    std::vector<std::uint8_t> dst(static_cast<std::size_t>(dstW) * dstH * 4u, 0u);
    for (std::uint32_t y = 0; y < dstH; ++y) {
        for (std::uint32_t x = 0; x < dstW; ++x) {
            const std::uint32_t x0 = std::min(x * 2u, srcW - 1u);
            const std::uint32_t x1 = std::min(x * 2u + 1u, srcW - 1u);
            const std::uint32_t y0 = std::min(y * 2u, srcH - 1u);
            const std::uint32_t y1 = std::min(y * 2u + 1u, srcH - 1u);

            const std::uint8_t* p00 = src + (static_cast<std::size_t>(y0) * srcW + x0) * 4u;
            const std::uint8_t* p10 = src + (static_cast<std::size_t>(y0) * srcW + x1) * 4u;
            const std::uint8_t* p01 = src + (static_cast<std::size_t>(y1) * srcW + x0) * 4u;
            const std::uint8_t* p11 = src + (static_cast<std::size_t>(y1) * srcW + x1) * 4u;

            std::uint8_t* out = dst.data() + (static_cast<std::size_t>(y) * dstW + x) * 4u;
            if (colorSpace == 2u) {
                glm::vec3 n(0.0f);
                const std::uint8_t* taps[4] = {p00, p10, p01, p11};
                for (const std::uint8_t* t : taps) {
                    const float nx = (static_cast<float>(t[0]) / 255.0f) * 2.0f - 1.0f;
                    const float ny = (static_cast<float>(t[1]) / 255.0f) * 2.0f - 1.0f;
                    const float nz = (static_cast<float>(t[2]) / 255.0f) * 2.0f - 1.0f;
                    n += glm::vec3(nx, ny, nz);
                }
                const float len = glm::length(n);
                if (len > 1e-5f) {
                    n /= len;
                } else {
                    n = glm::vec3(0.0f, 0.0f, 1.0f);
                }
                out[0] = static_cast<std::uint8_t>(
                    std::lround(std::clamp((n.x * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f)));
                out[1] = static_cast<std::uint8_t>(
                    std::lround(std::clamp((n.y * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f)));
                out[2] = static_cast<std::uint8_t>(
                    std::lround(std::clamp((n.z * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f)));
                out[3] = 255u;
            } else if (colorSpace == 0u) {
                for (int c = 0; c < 3; ++c) {
                    const float avgLin =
                        0.25f * (srgbToLinearByte(p00[c]) + srgbToLinearByte(p10[c]) +
                                 srgbToLinearByte(p01[c]) + srgbToLinearByte(p11[c]));
                    out[c] = linearToSrgbByte(avgLin);
                }
                out[3] = static_cast<std::uint8_t>(
                    (static_cast<unsigned int>(p00[3]) + p10[3] + p01[3] + p11[3] + 2u) >> 2u);
            } else {
                for (int c = 0; c < 4; ++c) {
                    out[c] = static_cast<std::uint8_t>(
                        (static_cast<unsigned int>(p00[c]) + p10[c] + p01[c] + p11[c] + 2u) >> 2u);
                }
            }
        }
    }
    return dst;
}

void encodeBC7BlockMode6(const std::uint8_t blockRgba[64], std::uint8_t outBlock[16]) noexcept
{
    std::uint8_t minC[4] = {255, 255, 255, 255};
    std::uint8_t maxC[4] = {0, 0, 0, 0};
    for (int i = 0; i < 16; ++i) {
        for (int c = 0; c < 4; ++c) {
            const std::uint8_t v = blockRgba[i * 4 + c];
            minC[c] = std::min(minC[c], v);
            maxC[c] = std::max(maxC[c], v);
        }
    }

    const int d[4] = {
        static_cast<int>(maxC[0]) - static_cast<int>(minC[0]),
        static_cast<int>(maxC[1]) - static_cast<int>(minC[1]),
        static_cast<int>(maxC[2]) - static_cast<int>(minC[2]),
        static_cast<int>(maxC[3]) - static_cast<int>(minC[3]),
    };
    const int lenSq = d[0] * d[0] + d[1] * d[1] + d[2] * d[2] + d[3] * d[3];

    std::uint8_t indices[16]{};
    if (lenSq > 0) {
        for (int i = 0; i < 16; ++i) {
            const int dot = (static_cast<int>(blockRgba[i * 4 + 0]) - minC[0]) * d[0] +
                            (static_cast<int>(blockRgba[i * 4 + 1]) - minC[1]) * d[1] +
                            (static_cast<int>(blockRgba[i * 4 + 2]) - minC[2]) * d[2] +
                            (static_cast<int>(blockRgba[i * 4 + 3]) - minC[3]) * d[3];
            const int idx = (dot * 15 + (lenSq / 2)) / lenSq;
            indices[i] = static_cast<std::uint8_t>(std::clamp(idx, 0, 15));
        }
    }

    if (indices[0] >= 8u) {
        for (int c = 0; c < 4; ++c) {
            std::swap(minC[c], maxC[c]);
        }
        for (int i = 0; i < 16; ++i) {
            indices[i] = static_cast<std::uint8_t>(15u - indices[i]);
        }
    }

    std::uint64_t lo = 0;
    std::uint64_t hi = 0;
    auto putBits = [&](std::uint32_t bitOffset, std::uint32_t bitCount, std::uint64_t val) {
        const std::uint64_t masked = val & ((1ull << bitCount) - 1ull);
        if (bitOffset < 64u) {
            lo |= (masked << bitOffset);
            if (bitOffset + bitCount > 64u) {
                hi |= (masked >> (64u - bitOffset));
            }
        } else {
            hi |= (masked << (bitOffset - 64u));
        }
    };

    putBits(0, 7, 1ull << 6u);
    std::uint32_t bitPos = 7;
    for (int c = 0; c < 4; ++c) {
        putBits(bitPos, 7, static_cast<unsigned int>(minC[c]) >> 1u);
        bitPos += 7;
        putBits(bitPos, 7, static_cast<unsigned int>(maxC[c]) >> 1u);
        bitPos += 7;
    }
    putBits(bitPos, 1, static_cast<unsigned int>(minC[3]) & 1u);
    bitPos += 1;
    putBits(bitPos, 1, static_cast<unsigned int>(maxC[3]) & 1u);
    bitPos += 1;
    putBits(bitPos, 3, static_cast<unsigned int>(indices[0]) & 0x7u);
    bitPos += 3;
    for (int i = 1; i < 16; ++i) {
        putBits(bitPos, 4, static_cast<unsigned int>(indices[i]) & 0xFu);
        bitPos += 4;
    }

    for (unsigned int b = 0; b < 8u; ++b) {
        outBlock[b] = static_cast<std::uint8_t>((lo >> (b * 8u)) & 0xFFu);
        outBlock[b + 8u] = static_cast<std::uint8_t>((hi >> (b * 8u)) & 0xFFu);
    }
}

void encodeBC4ChannelBlock(const std::uint8_t vals[16], std::uint8_t out8[8]) noexcept
{
    std::uint8_t minV = 255;
    std::uint8_t maxV = 0;
    for (int i = 0; i < 16; ++i) {
        minV = std::min(minV, vals[i]);
        maxV = std::max(maxV, vals[i]);
    }
    out8[0] = maxV;
    out8[1] = minV;

    std::uint64_t indexBits = 0;
    if (maxV > minV) {
        static constexpr std::uint8_t kStepToBc4Index[8] = {1, 7, 6, 5, 4, 3, 2, 0};
        const int span = static_cast<int>(maxV) - static_cast<int>(minV);
        for (unsigned int i = 0; i < 16u; ++i) {
            const int step =
                ((static_cast<int>(vals[i]) - static_cast<int>(minV)) * 7 + (span / 2)) / span;
            const std::uint8_t bcIdx =
                kStepToBc4Index[static_cast<std::size_t>(std::clamp(step, 0, 7))];
            indexBits |= (static_cast<std::uint64_t>(bcIdx) << (i * 3u));
        }
    }
    for (unsigned int b = 0; b < 6u; ++b) {
        out8[2u + b] = static_cast<std::uint8_t>((indexBits >> (b * 8u)) & 0xFFu);
    }
}

std::vector<std::uint8_t> compressRgbaToBC7(const std::uint8_t* rgba, std::uint32_t w,
                                            std::uint32_t h)
{
    const std::uint32_t blocksX = std::max(1u, (w + 3u) / 4u);
    const std::uint32_t blocksY = std::max(1u, (h + 3u) / 4u);
    std::vector<std::uint8_t> out(static_cast<std::size_t>(blocksX) * blocksY * 16u, 0u);

    for (std::uint32_t by = 0; by < blocksY; ++by) {
        for (std::uint32_t bx = 0; bx < blocksX; ++bx) {
            std::uint8_t block[64]{};
            for (std::uint32_t py = 0; py < 4u; ++py) {
                const std::uint32_t sy = std::min(by * 4u + py, h - 1u);
                for (std::uint32_t px = 0; px < 4u; ++px) {
                    const std::uint32_t sx = std::min(bx * 4u + px, w - 1u);
                    const std::uint8_t* src = rgba + (static_cast<std::size_t>(sy) * w + sx) * 4u;
                    std::uint8_t* dst = block + (static_cast<std::size_t>(py) * 4u + px) * 4u;
                    std::memcpy(dst, src, 4u);
                }
            }
            encodeBC7BlockMode6(block,
                                out.data() + (static_cast<std::size_t>(by) * blocksX + bx) * 16u);
        }
    }
    return out;
}

std::vector<std::uint8_t> compressRgbaToBC5(const std::uint8_t* rgba, std::uint32_t w,
                                            std::uint32_t h)
{
    const std::uint32_t blocksX = std::max(1u, (w + 3u) / 4u);
    const std::uint32_t blocksY = std::max(1u, (h + 3u) / 4u);
    std::vector<std::uint8_t> out(static_cast<std::size_t>(blocksX) * blocksY * 16u, 0u);

    for (std::uint32_t by = 0; by < blocksY; ++by) {
        for (std::uint32_t bx = 0; bx < blocksX; ++bx) {
            std::uint8_t rVals[16]{};
            std::uint8_t gVals[16]{};
            for (std::uint32_t py = 0; py < 4u; ++py) {
                const std::uint32_t sy = std::min(by * 4u + py, h - 1u);
                for (std::uint32_t px = 0; px < 4u; ++px) {
                    const std::uint32_t sx = std::min(bx * 4u + px, w - 1u);
                    const std::uint8_t* src = rgba + (static_cast<std::size_t>(sy) * w + sx) * 4u;
                    rVals[py * 4u + px] = src[0];
                    gVals[py * 4u + px] = src[1];
                }
            }
            std::uint8_t* dst = out.data() + (static_cast<std::size_t>(by) * blocksX + bx) * 16u;
            encodeBC4ChannelBlock(rVals, dst);
            encodeBC4ChannelBlock(gVals, dst + 8u);
        }
    }
    return out;
}

std::uint32_t calcMipCount(std::uint32_t w, std::uint32_t h) noexcept
{
    std::uint32_t levels = 1;
    std::uint32_t dim = std::max(w, h);
    while (dim > 1u) {
        dim >>= 1u;
        ++levels;
    }
    return levels;
}

std::size_t expectedTextureMipBytes(rhi::TextureFormat fmt, std::uint32_t w,
                                    std::uint32_t h) noexcept
{
    w = std::max(1u, w);
    h = std::max(1u, h);
    switch (fmt) {
    case rhi::TextureFormat::BC7_UNORM:
    case rhi::TextureFormat::BC7_SRGB:
    case rhi::TextureFormat::BC5_UNORM: {
        const std::size_t bx = std::max<std::size_t>(1u, (w + 3u) / 4u);
        const std::size_t by = std::max<std::size_t>(1u, (h + 3u) / 4u);
        return bx * by * 16u;
    }
    case rhi::TextureFormat::RGBA8_UNORM:
    case rhi::TextureFormat::SRGB8_ALPHA8:
        return static_cast<std::size_t>(w) * h * 4u;
    case rhi::TextureFormat::RGBA16F:
        return static_cast<std::size_t>(w) * h * 8u;
    case rhi::TextureFormat::RGBA32F:
        return static_cast<std::size_t>(w) * h * 16u;
    default:
        return 0;
    }
}

void computeBoundsForSubMesh(const std::vector<CookedVertex>& vertices,
                             const std::vector<std::uint32_t>& indices, CookedSubMesh& sm) noexcept
{
    if (sm.indexCount == 0 || vertices.empty()) {
        sm.boundsMin = glm::vec3(0.0f);
        sm.boundsMax = glm::vec3(0.0f);
        return;
    }
    glm::vec3 bmin(std::numeric_limits<float>::max());
    glm::vec3 bmax(std::numeric_limits<float>::lowest());
    bool any = false;
    for (std::uint32_t i = 0; i < sm.indexCount; ++i) {
        const std::size_t idxPos = static_cast<std::size_t>(sm.firstIndex) + i;
        if (idxPos >= indices.size()) {
            break;
        }
        const std::size_t vIdx =
            static_cast<std::size_t>(static_cast<std::int64_t>(indices[idxPos]) + sm.baseVertex);
        if (vIdx < vertices.size()) {
            bmin = glm::min(bmin, vertices[vIdx].position);
            bmax = glm::max(bmax, vertices[vIdx].position);
            any = true;
        }
    }
    if (any) {
        sm.boundsMin = bmin;
        sm.boundsMax = bmax;
    } else {
        sm.boundsMin = glm::vec3(0.0f);
        sm.boundsMax = glm::vec3(0.0f);
    }
}

void optimizeSingleLodInPlace(CookedMeshLod& lod, bool runOptimizers, float* outAcmrBefore,
                              float* outAcmrAfter)
{
    if (lod.vertices.empty() || lod.indices.empty()) {
        return;
    }

    // Bake non-zero baseVertex offsets into flat 32-bit indices so meshoptimizer
    // operates cleanly across the shared vertex buffer.
    if (lod.subMeshes.empty()) {
        CookedSubMesh whole{};
        whole.firstIndex = 0;
        whole.indexCount = static_cast<std::uint32_t>(lod.indices.size());
        whole.baseVertex = 0;
        whole.materialIndex = 0;
        computeBoundsForSubMesh(lod.vertices, lod.indices, whole);
        lod.subMeshes.push_back(whole);
    } else {
        for (CookedSubMesh& sm : lod.subMeshes) {
            if (sm.baseVertex != 0) {
                for (std::uint32_t i = 0; i < sm.indexCount; ++i) {
                    const std::size_t pos = static_cast<std::size_t>(sm.firstIndex) + i;
                    if (pos < lod.indices.size()) {
                        lod.indices[pos] = static_cast<std::uint32_t>(
                            static_cast<std::int64_t>(lod.indices[pos]) + sm.baseVertex);
                    }
                }
                sm.baseVertex = 0;
            }
        }
    }

    if (outAcmrBefore != nullptr) {
        const meshopt_VertexCacheStatistics statsBefore = meshopt_analyzeVertexCache(
            lod.indices.data(), lod.indices.size(), lod.vertices.size(), 16u, 0u, 0u);
        *outAcmrBefore = statsBefore.acmr;
    }

    if (!runOptimizers) {
        if (outAcmrAfter != nullptr && outAcmrBefore != nullptr) {
            *outAcmrAfter = *outAcmrBefore;
        }
        for (CookedSubMesh& sm : lod.subMeshes) {
            computeBoundsForSubMesh(lod.vertices, lod.indices, sm);
        }
        return;
    }

    // 1. Exact binary vertex deduplication via meshopt_generateVertexRemap
    std::vector<unsigned int> remap(lod.vertices.size());
    const std::size_t uniqueVertexCount =
        meshopt_generateVertexRemap(remap.data(), lod.indices.data(), lod.indices.size(),
                                    lod.vertices.data(), lod.vertices.size(), sizeof(CookedVertex));

    std::vector<std::uint32_t> remappedIndices(lod.indices.size());
    meshopt_remapIndexBuffer(remappedIndices.data(), lod.indices.data(), lod.indices.size(),
                             remap.data());

    std::vector<CookedVertex> remappedVertices(uniqueVertexCount);
    meshopt_remapVertexBuffer(remappedVertices.data(), lod.vertices.data(), lod.vertices.size(),
                              sizeof(CookedVertex), remap.data());

    lod.vertices = std::move(remappedVertices);
    lod.indices = std::move(remappedIndices);

    // 2. Per-SubMesh Forsyth/TomF vertex-cache optimization + overdraw optimization
    for (CookedSubMesh& sm : lod.subMeshes) {
        if (sm.indexCount < 3 ||
            static_cast<std::size_t>(sm.firstIndex) + sm.indexCount > lod.indices.size()) {
            continue;
        }
        std::uint32_t* subIdx = lod.indices.data() + sm.firstIndex;
        meshopt_optimizeVertexCache(subIdx, subIdx, sm.indexCount, lod.vertices.size());
        meshopt_optimizeOverdraw(subIdx, subIdx, sm.indexCount, &lod.vertices[0].position.x,
                                 lod.vertices.size(), sizeof(CookedVertex), 1.05f);
    }

    // 3. Global vertex-fetch linear memory reorder across all submeshes
    std::vector<CookedVertex> fetchVertices(lod.vertices.size());
    const std::size_t finalVertCount =
        meshopt_optimizeVertexFetch(fetchVertices.data(), lod.indices.data(), lod.indices.size(),
                                    lod.vertices.data(), lod.vertices.size(), sizeof(CookedVertex));
    fetchVertices.resize(finalVertCount);
    lod.vertices = std::move(fetchVertices);

    if (outAcmrAfter != nullptr) {
        const meshopt_VertexCacheStatistics statsAfter = meshopt_analyzeVertexCache(
            lod.indices.data(), lod.indices.size(), lod.vertices.size(), 16u, 0u, 0u);
        *outAcmrAfter = statsAfter.acmr;
    }

    for (CookedSubMesh& sm : lod.subMeshes) {
        computeBoundsForSubMesh(lod.vertices, lod.indices, sm);
    }
}

} // namespace

// ===========================================================================
// Universal 68-byte Envelope
// ===========================================================================

std::vector<std::uint8_t> packCookedBinaryEnvelope(AssetType type, std::uint32_t schemaVersion,
                                                   const AssetGuid& guid,
                                                   std::span<const std::uint8_t> payload,
                                                   Sha256Digest* outPayloadSha256)
{
    const Sha256Digest payloadDigest = Sha256Hasher::hashBytes(payload);
    if (outPayloadSha256 != nullptr) {
        *outPayloadSha256 = payloadDigest;
    }

    BinaryWriter w;
    w.reserve(kCookedBinaryHeaderSize + payload.size());
    w.writeU32(kCookedBinaryMagic);                         // 0..3   (4B)
    w.writeU16(kCookedContainerVersion);                    // 4..5   (2B)
    w.writeU8(static_cast<std::uint8_t>(type));             // 6      (1B)
    w.writeU8(0u);                                          // 7      (1B)
    w.writeU32(schemaVersion);                              // 8..11  (4B)
    w.writeGuid(guid);                                      // 12..27 (16B)
    w.writeU64(static_cast<std::uint64_t>(payload.size())); // 28..35 (8B)
    w.writeBytes(payloadDigest.bytes.data(), 32u);          // 36..67 (32B) -> 68B header
    w.writeBytes(payload.data(), payload.size());
    return w.take();
}

bool unpackCookedBinaryEnvelope(std::span<const std::uint8_t> fileBytes,
                                CookedBinaryHeader& outHeader,
                                std::span<const std::uint8_t>& outPayload, std::string* outError,
                                bool verifyPayloadHash)
{
    if (fileBytes.size() < kCookedBinaryHeaderSize) {
        if (outError != nullptr) {
            *outError = "Cooked binary truncated (smaller than 68-byte header)";
        }
        return false;
    }

    BinaryReader r(fileBytes);
    std::uint8_t rawType = 0;
    if (!r.readU32(outHeader.magic) || !r.readU16(outHeader.containerVersion) ||
        !r.readU8(rawType) || !r.readU8(outHeader.flags) || !r.readU32(outHeader.schemaVersion) ||
        !r.readGuid(outHeader.guid) || !r.readU64(outHeader.payloadByteSize) ||
        !r.readBytes(outHeader.payloadSha256.bytes.data(), 32u)) {
        if (outError != nullptr) {
            *outError = "Failed to decode cooked binary header";
        }
        return false;
    }

    if (outHeader.magic != kCookedBinaryMagic) {
        if (outError != nullptr) {
            *outError = "Invalid cooked binary magic (expected 'GECK')";
        }
        return false;
    }
    if (outHeader.containerVersion != kCookedContainerVersion) {
        if (outError != nullptr) {
            *outError = "Unsupported cooked container version " +
                        std::to_string(outHeader.containerVersion);
        }
        return false;
    }
    if (rawType < static_cast<std::uint8_t>(AssetType::Mesh) ||
        rawType > static_cast<std::uint8_t>(AssetType::Scene)) {
        if (outError != nullptr) {
            *outError = "Unknown AssetType in cooked binary header";
        }
        return false;
    }
    outHeader.assetType = static_cast<AssetType>(rawType);

    if (outHeader.payloadByteSize != fileBytes.size() - kCookedBinaryHeaderSize) {
        if (outError != nullptr) {
            *outError = "Cooked binary payload size mismatch";
        }
        return false;
    }

    outPayload = fileBytes.subspan(kCookedBinaryHeaderSize);
    if (verifyPayloadHash) {
        const Sha256Digest actualDigest = Sha256Hasher::hashBytes(outPayload);
        if (actualDigest != outHeader.payloadSha256) {
            if (outError != nullptr) {
                *outError = "Cooked binary SHA-256 integrity check failed (corrupted payload)";
            }
            return false;
        }
    }
    return true;
}

// ===========================================================================
// 1. Cooked Mesh (.gemesh) + meshoptimizer
// ===========================================================================

std::vector<std::uint8_t> CookedMeshData::serialize() const
{
    BinaryWriter w;
    w.writeString(name);
    w.writeVec3(boundsMin);
    w.writeVec3(boundsMax);
    w.writeF32(acmrBefore);
    w.writeF32(acmrAfter);
    w.writeU32(static_cast<std::uint32_t>(lods.size()));
    for (const CookedMeshLod& lod : lods) {
        w.writeF32(lod.maxDistance);
        w.writeU32(static_cast<std::uint32_t>(lod.vertices.size()));
        w.writeU32(static_cast<std::uint32_t>(lod.indices.size()));
        w.writeU32(static_cast<std::uint32_t>(lod.subMeshes.size()));

        for (const CookedSubMesh& sm : lod.subMeshes) {
            w.writeU32(sm.firstIndex);
            w.writeU32(sm.indexCount);
            w.writeI32(sm.baseVertex);
            w.writeU32(sm.materialIndex);
            w.writeVec3(sm.boundsMin);
            w.writeVec3(sm.boundsMax);
        }
        for (const CookedVertex& v : lod.vertices) {
            w.writeVec3(v.position);
            w.writeVec3(v.normal);
            w.writeVec4(v.tangent);
            w.writeVec2(v.uv0);
        }
        for (const std::uint32_t idx : lod.indices) {
            w.writeU32(idx);
        }
    }

    const std::vector<std::uint8_t> payload = w.take();
    return packCookedBinaryEnvelope(AssetType::Mesh, kCookedMeshSchemaVersion, guid, payload);
}

bool CookedMeshData::deserialize(std::span<const std::uint8_t> fileBytes, CookedMeshData& outData,
                                 std::string* outError, bool verifyPayloadHash)
{
    CookedBinaryHeader hdr{};
    std::span<const std::uint8_t> payload{};
    if (!unpackCookedBinaryEnvelope(fileBytes, hdr, payload, outError, verifyPayloadHash)) {
        return false;
    }
    if (hdr.assetType != AssetType::Mesh || hdr.schemaVersion != kCookedMeshSchemaVersion) {
        if (outError != nullptr) {
            *outError = "Incompatible Mesh asset type or schema version";
        }
        return false;
    }

    BinaryReader r(payload);
    CookedMeshData data{};
    data.guid = hdr.guid;
    std::uint32_t lodCount = 0;
    if (!r.readString(data.name) || !r.readVec3(data.boundsMin) || !r.readVec3(data.boundsMax) ||
        !r.readF32(data.acmrBefore) || !r.readF32(data.acmrAfter) || !r.readU32(lodCount) ||
        lodCount == 0 || lodCount > kMaxLodCount) {
        if (outError != nullptr) {
            *outError = "Malformed CookedMeshData header fields";
        }
        return false;
    }

    data.lods.resize(lodCount);
    for (std::uint32_t li = 0; li < lodCount; ++li) {
        CookedMeshLod& lod = data.lods[li];
        std::uint32_t vCount = 0;
        std::uint32_t iCount = 0;
        std::uint32_t smCount = 0;
        if (!r.readF32(lod.maxDistance) || !r.readU32(vCount) || !r.readU32(iCount) ||
            !r.readU32(smCount) || vCount == 0 || vCount > kMaxVertexCount || iCount == 0 ||
            iCount > kMaxIndexCount || smCount == 0 || smCount > kMaxSubMeshCount) {
            if (outError != nullptr) {
                *outError = "Invalid CookedMeshLod counts";
            }
            return false;
        }
        // Check byte budget before allocating large buffers
        const std::size_t minNeeded = static_cast<std::size_t>(smCount) * 40u +
                                      static_cast<std::size_t>(vCount) * 48u +
                                      static_cast<std::size_t>(iCount) * 4u;
        if (r.remaining() < minNeeded) {
            if (outError != nullptr) {
                *outError = "Truncated CookedMeshLod buffer data";
            }
            return false;
        }

        lod.subMeshes.resize(smCount);
        for (std::uint32_t si = 0; si < smCount; ++si) {
            CookedSubMesh& sm = lod.subMeshes[si];
            if (!r.readU32(sm.firstIndex) || !r.readU32(sm.indexCount) ||
                !r.readI32(sm.baseVertex) || !r.readU32(sm.materialIndex) ||
                !r.readVec3(sm.boundsMin) || !r.readVec3(sm.boundsMax)) {
                return false;
            }
            if (static_cast<std::uint64_t>(sm.firstIndex) + sm.indexCount > iCount) {
                if (outError != nullptr) {
                    *outError = "CookedSubMesh index range exceeds LOD index buffer";
                }
                return false;
            }
        }

        lod.vertices.resize(vCount);
        static_assert(sizeof(CookedVertex) == 48, "CookedVertex must be 48 bytes");
        if constexpr (std::endian::native == std::endian::little) {
            if (!r.readBytes(lod.vertices.data(),
                             static_cast<std::size_t>(vCount) * sizeof(CookedVertex))) {
                return false;
            }
            for (std::uint32_t vi = 0; vi < vCount; ++vi) {
                const CookedVertex& v = lod.vertices[vi];
                if (!std::isfinite(v.position.x) || !std::isfinite(v.position.y) ||
                    !std::isfinite(v.position.z) || !std::isfinite(v.normal.x) ||
                    !std::isfinite(v.normal.y) || !std::isfinite(v.normal.z) ||
                    !std::isfinite(v.tangent.x) || !std::isfinite(v.tangent.y) ||
                    !std::isfinite(v.tangent.z) || !std::isfinite(v.tangent.w) ||
                    !std::isfinite(v.uv0.x) || !std::isfinite(v.uv0.y)) {
                    return false;
                }
            }
            lod.indices.resize(iCount);
            if (!r.readBytes(lod.indices.data(),
                             static_cast<std::size_t>(iCount) * sizeof(std::uint32_t))) {
                return false;
            }
            for (std::uint32_t ii = 0; ii < iCount; ++ii) {
                if (lod.indices[ii] >= vCount) {
                    if (outError != nullptr) {
                        *outError = "Out-of-bounds vertex index in CookedMeshLod";
                    }
                    return false;
                }
            }
        } else {
            for (std::uint32_t vi = 0; vi < vCount; ++vi) {
                CookedVertex& v = lod.vertices[vi];
                if (!r.readVec3(v.position) || !r.readVec3(v.normal) || !r.readVec4(v.tangent) ||
                    !r.readVec2(v.uv0)) {
                    return false;
                }
            }
            lod.indices.resize(iCount);
            for (std::uint32_t ii = 0; ii < iCount; ++ii) {
                if (!r.readU32(lod.indices[ii]) || lod.indices[ii] >= vCount) {
                    if (outError != nullptr) {
                        *outError = "Out-of-bounds vertex index in CookedMeshLod";
                    }
                    return false;
                }
            }
        }
    }

    if (r.remaining() != 0) {
        if (outError != nullptr) {
            *outError = "Trailing unexpected bytes in CookedMeshData";
        }
        return false;
    }

    outData = std::move(data);
    return true;
}

CookedMeshData optimizeAndBuildCookedMesh(const AssetGuid& guid, std::string name,
                                          const CookedMeshLod& rawLod0, bool optimizeMesh,
                                          bool generateLods, std::uint32_t targetLodCount,
                                          float lodTargetError, float uniformScale,
                                          CookedMeshStats* outStats)
{
    CookedMeshData result{};
    result.guid = guid;
    result.name = std::move(name);

    CookedMeshLod lod0 = rawLod0;
    lod0.maxDistance = 0.0f;
    if (uniformScale != 1.0f && uniformScale > 0.0f) {
        for (CookedVertex& v : lod0.vertices) {
            v.position *= uniformScale;
        }
    }

    const std::uint32_t rawVertices = static_cast<std::uint32_t>(lod0.vertices.size());
    float acmrBefore = 0.0f;
    float acmrAfter = 0.0f;
    optimizeSingleLodInPlace(lod0, optimizeMesh, &acmrBefore, &acmrAfter);
    result.acmrBefore = acmrBefore;
    result.acmrAfter = acmrAfter;

    glm::vec3 bmin(std::numeric_limits<float>::max());
    glm::vec3 bmax(std::numeric_limits<float>::lowest());
    for (const CookedVertex& v : lod0.vertices) {
        bmin = glm::min(bmin, v.position);
        bmax = glm::max(bmax, v.position);
    }
    if (!lod0.vertices.empty()) {
        result.boundsMin = bmin;
        result.boundsMax = bmax;
    }
    const float radius = glm::length((result.boundsMax - result.boundsMin) * 0.5f);

    result.lods.push_back(lod0);

    if (generateLods && targetLodCount > 1 && lod0.indices.size() >= 36) {
        const std::uint32_t clampedLods = std::min<std::uint32_t>(targetLodCount, 6u);
        for (std::uint32_t level = 1; level < clampedLods; ++level) {
            const float ratio = std::pow(0.5f, static_cast<float>(level));
            const float allowedError =
                std::min(0.25f, lodTargetError * static_cast<float>(1u << (level - 1u)));

            CookedMeshLod simplified{};
            simplified.vertices = lod0.vertices;
            simplified.maxDistance =
                std::max(15.0f, radius * 25.0f * static_cast<float>(1u << (level - 1u)));

            for (const CookedSubMesh& srcSm : lod0.subMeshes) {
                if (srcSm.indexCount < 3) {
                    continue;
                }
                const std::size_t targetIdxCount = std::max<std::size_t>(
                    3u,
                    (static_cast<std::size_t>(static_cast<float>(srcSm.indexCount) * ratio) / 3u) *
                        3u);
                std::vector<std::uint32_t> dstSubIndices(srcSm.indexCount);
                float lodErr = 0.0f;
                std::size_t simplifiedCount = meshopt_simplify(
                    dstSubIndices.data(), lod0.indices.data() + srcSm.firstIndex, srcSm.indexCount,
                    &lod0.vertices[0].position.x, lod0.vertices.size(), sizeof(CookedVertex),
                    targetIdxCount, allowedError, 0u, &lodErr);

                // Fallback to sloppy simplifier if topology borders prevent reduction
                if (simplifiedCount >= srcSm.indexCount && srcSm.indexCount >= 24) {
                    simplifiedCount = meshopt_simplifySloppy(
                        dstSubIndices.data(), lod0.indices.data() + srcSm.firstIndex,
                        srcSm.indexCount, &lod0.vertices[0].position.x, lod0.vertices.size(),
                        sizeof(CookedVertex), targetIdxCount, allowedError * 2.5f, &lodErr);
                }

                if (simplifiedCount >= 3) {
                    CookedSubMesh dstSm{};
                    dstSm.firstIndex = static_cast<std::uint32_t>(simplified.indices.size());
                    dstSm.indexCount = static_cast<std::uint32_t>(simplifiedCount);
                    dstSm.baseVertex = 0;
                    dstSm.materialIndex = srcSm.materialIndex;
                    simplified.indices.insert(simplified.indices.end(), dstSubIndices.begin(),
                                              dstSubIndices.begin() +
                                                  static_cast<std::ptrdiff_t>(simplifiedCount));
                    simplified.subMeshes.push_back(dstSm);
                }
            }

            if (simplified.indices.empty() ||
                simplified.indices.size() >= result.lods.back().indices.size()) {
                break;
            }

            optimizeSingleLodInPlace(simplified, true, nullptr, nullptr);
            result.lods.push_back(std::move(simplified));
        }
    }

    if (outStats != nullptr) {
        outStats->rawVertexCount = rawVertices;
        outStats->optimizedVertexCount =
            result.lods.empty() ? 0u : static_cast<std::uint32_t>(result.lods[0].vertices.size());
        outStats->lodCount = static_cast<std::uint32_t>(result.lods.size());
        outStats->acmrBefore = result.acmrBefore;
        outStats->acmrAfter = result.acmrAfter;
    }

    return result;
}

// ===========================================================================
// 2. Cooked Texture (.getex)
// ===========================================================================

std::vector<std::uint8_t> CookedTextureData::serialize() const
{
    BinaryWriter w;
    w.writeString(name);
    w.writeU8(static_cast<std::uint8_t>(format));
    w.writeU8(colorSpace);
    w.writeU32(baseWidth);
    w.writeU32(baseHeight);
    w.writeU32(static_cast<std::uint32_t>(mips.size()));
    for (const CookedTextureMip& mip : mips) {
        w.writeU32(mip.width);
        w.writeU32(mip.height);
        w.writeU64(static_cast<std::uint64_t>(mip.bytes.size()));
        w.writeBytes(mip.bytes.data(), mip.bytes.size());
    }
    const std::vector<std::uint8_t> payload = w.take();
    return packCookedBinaryEnvelope(AssetType::Texture, kCookedTextureSchemaVersion, guid, payload);
}

bool CookedTextureData::deserialize(std::span<const std::uint8_t> fileBytes,
                                    CookedTextureData& outData, std::string* outError,
                                    bool verifyPayloadHash)
{
    CookedBinaryHeader hdr{};
    std::span<const std::uint8_t> payload{};
    if (!unpackCookedBinaryEnvelope(fileBytes, hdr, payload, outError, verifyPayloadHash)) {
        return false;
    }
    if (hdr.assetType != AssetType::Texture || hdr.schemaVersion != kCookedTextureSchemaVersion) {
        if (outError != nullptr) {
            *outError = "Incompatible Texture asset type or schema version";
        }
        return false;
    }

    BinaryReader r(payload);
    CookedTextureData data{};
    data.guid = hdr.guid;
    std::uint8_t rawFmt = 0;
    std::uint32_t mipCount = 0;
    if (!r.readString(data.name) || !r.readU8(rawFmt) || !r.readU8(data.colorSpace) ||
        !r.readU32(data.baseWidth) || !r.readU32(data.baseHeight) || !r.readU32(mipCount) ||
        data.baseWidth == 0 || data.baseHeight == 0 || mipCount == 0 || mipCount > kMaxMipCount ||
        rawFmt > static_cast<std::uint8_t>(rhi::TextureFormat::BC5_UNORM)) {
        if (outError != nullptr) {
            *outError = "Malformed CookedTextureData header fields";
        }
        return false;
    }
    data.format = static_cast<rhi::TextureFormat>(rawFmt);

    data.mips.resize(mipCount);
    for (std::uint32_t mi = 0; mi < mipCount; ++mi) {
        CookedTextureMip& mip = data.mips[mi];
        std::uint64_t byteLen = 0;
        if (!r.readU32(mip.width) || !r.readU32(mip.height) || !r.readU64(byteLen) ||
            mip.width == 0 || mip.height == 0 || byteLen == 0 || byteLen > kMaxMipByteSize ||
            r.remaining() < byteLen) {
            if (outError != nullptr) {
                *outError = "Invalid or truncated CookedTextureMip";
            }
            return false;
        }
        const std::size_t expected = expectedTextureMipBytes(data.format, mip.width, mip.height);
        if (expected == 0 || byteLen != expected) {
            if (outError != nullptr) {
                *outError = "CookedTextureMip byte count does not match format dimensions";
            }
            return false;
        }
        mip.bytes.resize(static_cast<std::size_t>(byteLen));
        if (!r.readBytes(mip.bytes.data(), static_cast<std::size_t>(byteLen))) {
            return false;
        }
    }

    if (r.remaining() != 0) {
        if (outError != nullptr) {
            *outError = "Trailing unexpected bytes in CookedTextureData";
        }
        return false;
    }

    outData = std::move(data);
    return true;
}

CookedTextureData buildCookedTextureFromRgba8(const AssetGuid& guid, std::string name,
                                              const std::uint8_t* rgbaPixels, std::uint32_t width,
                                              std::uint32_t height, std::uint8_t colorSpace,
                                              bool compressBC, bool generateMipmaps)
{
    CookedTextureData out{};
    out.guid = guid;
    out.name = std::move(name);
    out.colorSpace = colorSpace;
    out.baseWidth = std::max(1u, width);
    out.baseHeight = std::max(1u, height);

    if (compressBC) {
        if (colorSpace == 2u) {
            out.format = rhi::TextureFormat::BC5_UNORM;
        } else if (colorSpace == 0u) {
            out.format = rhi::TextureFormat::BC7_SRGB;
        } else {
            out.format = rhi::TextureFormat::BC7_UNORM;
        }
    } else {
        out.format =
            (colorSpace == 0u) ? rhi::TextureFormat::SRGB8_ALPHA8 : rhi::TextureFormat::RGBA8_UNORM;
    }

    const std::uint32_t mipCount =
        generateMipmaps ? calcMipCount(out.baseWidth, out.baseHeight) : 1u;
    out.mips.reserve(mipCount);

    std::vector<std::uint8_t> currentRgba(
        rgbaPixels, rgbaPixels + static_cast<std::size_t>(out.baseWidth) * out.baseHeight * 4u);
    std::uint32_t curW = out.baseWidth;
    std::uint32_t curH = out.baseHeight;

    for (std::uint32_t level = 0; level < mipCount; ++level) {
        CookedTextureMip mip{};
        mip.width = curW;
        mip.height = curH;
        if (compressBC) {
            mip.bytes = (colorSpace == 2u) ? compressRgbaToBC5(currentRgba.data(), curW, curH)
                                           : compressRgbaToBC7(currentRgba.data(), curW, curH);
        } else {
            mip.bytes = currentRgba;
        }
        out.mips.push_back(std::move(mip));

        if (level + 1u < mipCount) {
            const std::uint32_t nextW = std::max(1u, curW >> 1u);
            const std::uint32_t nextH = std::max(1u, curH >> 1u);
            currentRgba =
                downsampleRgbaMip(currentRgba.data(), curW, curH, nextW, nextH, colorSpace);
            curW = nextW;
            curH = nextH;
        }
    }

    return out;
}

// ===========================================================================
// 3. Cooked Material (.gemat)
// ===========================================================================

std::vector<std::uint8_t> CookedMaterialData::serialize() const
{
    BinaryWriter w;
    w.writeString(name);
    w.writeVec4(baseColorFactor);
    w.writeF32(metallicFactor);
    w.writeF32(roughnessFactor);
    w.writeF32(normalScale);
    w.writeF32(occlusionStrength);
    w.writeVec3(emissiveFactor);
    w.writeU8(alphaMode);
    w.writeF32(alphaCutoff);
    w.writeU8(doubleSided ? 1u : 0u);
    w.writeU8(unlit ? 1u : 0u);

    w.writeGuid(baseColorTexGuid);
    w.writeGuid(metallicRoughnessTexGuid);
    w.writeGuid(normalTexGuid);
    w.writeGuid(occlusionTexGuid);
    w.writeGuid(emissiveTexGuid);
    w.writeGuid(shaderGuid);

    w.writeString(baseColorTexPath);
    w.writeString(metallicRoughnessTexPath);
    w.writeString(normalTexPath);
    w.writeString(occlusionTexPath);
    w.writeString(emissiveTexPath);
    w.writeString(shaderPath);

    const std::vector<std::uint8_t> payload = w.take();
    return packCookedBinaryEnvelope(AssetType::Material, kCookedMaterialSchemaVersion, guid,
                                    payload);
}

bool CookedMaterialData::deserialize(std::span<const std::uint8_t> fileBytes,
                                     CookedMaterialData& outData, std::string* outError,
                                     bool verifyPayloadHash)
{
    CookedBinaryHeader hdr{};
    std::span<const std::uint8_t> payload{};
    if (!unpackCookedBinaryEnvelope(fileBytes, hdr, payload, outError, verifyPayloadHash)) {
        return false;
    }
    if (hdr.assetType != AssetType::Material || hdr.schemaVersion != kCookedMaterialSchemaVersion) {
        if (outError != nullptr) {
            *outError = "Incompatible Material asset type or schema version";
        }
        return false;
    }

    BinaryReader r(payload);
    CookedMaterialData data{};
    data.guid = hdr.guid;
    std::uint8_t ds = 0;
    std::uint8_t ul = 0;
    if (!r.readString(data.name) || !r.readVec4(data.baseColorFactor) ||
        !r.readF32(data.metallicFactor) || !r.readF32(data.roughnessFactor) ||
        !r.readF32(data.normalScale) || !r.readF32(data.occlusionStrength) ||
        !r.readVec3(data.emissiveFactor) || !r.readU8(data.alphaMode) ||
        !r.readF32(data.alphaCutoff) || !r.readU8(ds) || !r.readU8(ul) || data.alphaMode > 2u) {
        if (outError != nullptr) {
            *outError = "Malformed CookedMaterialData scalar fields";
        }
        return false;
    }
    data.doubleSided = (ds != 0u);
    data.unlit = (ul != 0u);

    if (!r.readGuid(data.baseColorTexGuid) || !r.readGuid(data.metallicRoughnessTexGuid) ||
        !r.readGuid(data.normalTexGuid) || !r.readGuid(data.occlusionTexGuid) ||
        !r.readGuid(data.emissiveTexGuid) || !r.readGuid(data.shaderGuid) ||
        !r.readString(data.baseColorTexPath) || !r.readString(data.metallicRoughnessTexPath) ||
        !r.readString(data.normalTexPath) || !r.readString(data.occlusionTexPath) ||
        !r.readString(data.emissiveTexPath) || !r.readString(data.shaderPath) ||
        r.remaining() != 0) {
        if (outError != nullptr) {
            *outError = "Malformed CookedMaterialData reference fields";
        }
        return false;
    }

    outData = std::move(data);
    return true;
}

// ===========================================================================
// 4. Cooked Shader (.geshader)
// ===========================================================================

const CookedShaderPermutation*
CookedShaderData::findPermutation(std::string_view key) const noexcept
{
    for (const CookedShaderPermutation& p : permutations) {
        if (p.permutationKey == key) {
            return &p;
        }
    }
    return permutations.empty() ? nullptr : &permutations.front();
}

std::vector<std::uint8_t> CookedShaderData::serialize() const
{
    BinaryWriter w;
    w.writeString(name);
    w.writeU8(isCompute ? 1u : 0u);
    w.writeU32(static_cast<std::uint32_t>(permutations.size()));
    for (const CookedShaderPermutation& p : permutations) {
        w.writeString(p.permutationKey);
        w.writeString(p.vertexSource);
        w.writeString(p.fragmentSource);
        w.writeString(p.computeSource);
        w.writeBytes(p.stageHash.bytes.data(), 32u);
    }

    const std::vector<std::uint8_t> payload = w.take();
    return packCookedBinaryEnvelope(AssetType::Shader, kCookedShaderSchemaVersion, guid, payload);
}

bool CookedShaderData::deserialize(std::span<const std::uint8_t> fileBytes,
                                   CookedShaderData& outData, std::string* outError,
                                   bool verifyPayloadHash)
{
    CookedBinaryHeader hdr{};
    std::span<const std::uint8_t> payload{};
    if (!unpackCookedBinaryEnvelope(fileBytes, hdr, payload, outError, verifyPayloadHash)) {
        return false;
    }
    if (hdr.assetType != AssetType::Shader || hdr.schemaVersion != kCookedShaderSchemaVersion) {
        if (outError != nullptr) {
            *outError = "Incompatible Shader asset type or schema version";
        }
        return false;
    }

    BinaryReader r(payload);
    CookedShaderData data{};
    data.guid = hdr.guid;
    std::uint8_t compFlag = 0;
    std::uint32_t permCount = 0;
    if (!r.readString(data.name) || !r.readU8(compFlag) || !r.readU32(permCount) ||
        permCount == 0 || permCount > kMaxPermutations) {
        if (outError != nullptr) {
            *outError = "Malformed CookedShaderData header";
        }
        return false;
    }
    data.isCompute = (compFlag != 0u);
    data.permutations.resize(permCount);
    for (std::uint32_t i = 0; i < permCount; ++i) {
        CookedShaderPermutation& p = data.permutations[i];
        if (!r.readString(p.permutationKey) ||
            !r.readString(p.vertexSource, kMaxShaderSourceLength) ||
            !r.readString(p.fragmentSource, kMaxShaderSourceLength) ||
            !r.readString(p.computeSource, kMaxShaderSourceLength) ||
            !r.readBytes(p.stageHash.bytes.data(), 32u)) {
            if (outError != nullptr) {
                *outError = "Malformed CookedShaderPermutation";
            }
            return false;
        }
    }

    if (r.remaining() != 0) {
        if (outError != nullptr) {
            *outError = "Trailing unexpected bytes in CookedShaderData";
        }
        return false;
    }

    outData = std::move(data);
    return true;
}

// ===========================================================================
// 5. Cooked Audio (.geaudio) + WAV RIFF Codec
// ===========================================================================

std::vector<std::uint8_t> CookedAudioData::serialize() const
{
    BinaryWriter w;
    w.writeString(name);
    w.writeU32(sampleRate);
    w.writeU16(channels);
    w.writeU16(bitsPerSample);
    w.writeU8(stream ? 1u : 0u);
    w.writeU8(loop ? 1u : 0u);
    w.writeF32(durationSeconds);
    w.writeF32(peakAmplitude);
    w.writeU64(static_cast<std::uint64_t>(samples.size()));
    for (const std::int16_t s : samples) {
        w.writeU16(static_cast<std::uint16_t>(s));
    }

    const std::vector<std::uint8_t> payload = w.take();
    return packCookedBinaryEnvelope(AssetType::Audio, kCookedAudioSchemaVersion, guid, payload);
}

bool CookedAudioData::deserialize(std::span<const std::uint8_t> fileBytes, CookedAudioData& outData,
                                  std::string* outError, bool verifyPayloadHash)
{
    CookedBinaryHeader hdr{};
    std::span<const std::uint8_t> payload{};
    if (!unpackCookedBinaryEnvelope(fileBytes, hdr, payload, outError, verifyPayloadHash)) {
        return false;
    }
    if (hdr.assetType != AssetType::Audio || hdr.schemaVersion != kCookedAudioSchemaVersion) {
        if (outError != nullptr) {
            *outError = "Incompatible Audio asset type or schema version";
        }
        return false;
    }

    BinaryReader r(payload);
    CookedAudioData data{};
    data.guid = hdr.guid;
    std::uint8_t streamFlag = 0;
    std::uint8_t loopFlag = 0;
    std::uint64_t sampleCount = 0;
    if (!r.readString(data.name) || !r.readU32(data.sampleRate) || !r.readU16(data.channels) ||
        !r.readU16(data.bitsPerSample) || !r.readU8(streamFlag) || !r.readU8(loopFlag) ||
        !r.readF32(data.durationSeconds) || !r.readF32(data.peakAmplitude) ||
        !r.readU64(sampleCount)) {
        if (outError != nullptr) {
            *outError = "Malformed CookedAudioData header";
        }
        return false;
    }

    if (data.sampleRate == 0 || data.channels == 0 || data.channels > 16 ||
        data.bitsPerSample != 16 || sampleCount > kMaxAudioSamples ||
        (sampleCount % data.channels) != 0 || r.remaining() != sampleCount * 2u) {
        if (outError != nullptr) {
            *outError = "Invalid CookedAudioData PCM sample parameters";
        }
        return false;
    }
    data.stream = (streamFlag != 0u);
    data.loop = (loopFlag != 0u);

    data.samples.resize(static_cast<std::size_t>(sampleCount));
    for (std::size_t i = 0; i < data.samples.size(); ++i) {
        std::uint16_t raw = 0;
        if (!r.readU16(raw)) {
            return false;
        }
        data.samples[i] = static_cast<std::int16_t>(raw);
    }

    outData = std::move(data);
    return true;
}

bool decodeWavToCookedAudio(std::span<const std::uint8_t> wavBytes, const AssetGuid& guid,
                            std::string name, bool stream, bool normalize, bool loop,
                            CookedAudioData& outAudio, std::string* outError)
{
    if (wavBytes.size() < 44) {
        if (outError != nullptr) {
            *outError = "WAV file truncated (< 44 bytes)";
        }
        return false;
    }

    BinaryReader r(wavBytes);
    char riff[4]{};
    std::uint32_t riffSize = 0;
    char wave[4]{};
    if (!r.readBytes(riff, 4) || !r.readU32(riffSize) || !r.readBytes(wave, 4) ||
        std::memcmp(riff, "RIFF", 4) != 0 || std::memcmp(wave, "WAVE", 4) != 0) {
        if (outError != nullptr) {
            *outError = "Invalid RIFF/WAVE header";
        }
        return false;
    }
    (void)riffSize;

    bool hasFmt = false;
    bool hasData = false;
    std::uint16_t audioFormat = 0;
    std::uint16_t numChannels = 0;
    std::uint32_t sampleRate = 0;
    std::uint16_t bitsPerSample = 0;
    std::span<const std::uint8_t> dataChunk{};

    while (r.remaining() >= 8) {
        char chunkId[4]{};
        std::uint32_t chunkSize = 0;
        if (!r.readBytes(chunkId, 4) || !r.readU32(chunkSize)) {
            break;
        }
        if (r.remaining() < chunkSize) {
            if (outError != nullptr) {
                *outError = "Truncated RIFF chunk in WAV";
            }
            return false;
        }
        std::span<const std::uint8_t> chunkBytes{};
        r.readSubSpan(chunkSize, chunkBytes);
        if ((chunkSize & 1u) != 0u && r.remaining() >= 1u) {
            std::uint8_t pad = 0;
            r.readU8(pad);
        }

        if (std::memcmp(chunkId, "fmt ", 4) == 0) {
            if (chunkBytes.size() < 16) {
                if (outError != nullptr) {
                    *outError = "WAV fmt chunk smaller than 16 bytes";
                }
                return false;
            }
            BinaryReader fr(chunkBytes);
            std::uint32_t byteRate = 0;
            std::uint16_t blockAlign = 0;
            fr.readU16(audioFormat);
            fr.readU16(numChannels);
            fr.readU32(sampleRate);
            fr.readU32(byteRate);
            fr.readU16(blockAlign);
            fr.readU16(bitsPerSample);
            (void)byteRate;
            (void)blockAlign;
            hasFmt = true;
        } else if (std::memcmp(chunkId, "data", 4) == 0) {
            dataChunk = chunkBytes;
            hasData = true;
        }
    }

    if (!hasFmt || !hasData || numChannels == 0 || numChannels > 16 || sampleRate == 0) {
        if (outError != nullptr) {
            *outError = "Missing valid fmt or data chunk in WAV";
        }
        return false;
    }

    std::vector<float> floatSamples;
    if (audioFormat == 1u) {
        // PCM integer
        if (bitsPerSample == 8u) {
            floatSamples.resize(dataChunk.size());
            for (std::size_t i = 0; i < dataChunk.size(); ++i) {
                floatSamples[i] = (static_cast<float>(dataChunk[i]) - 128.0f) / 128.0f;
            }
        } else if (bitsPerSample == 16u) {
            if ((dataChunk.size() % 2u) != 0u) {
                if (outError != nullptr) {
                    *outError = "Unaligned 16-bit WAV data chunk";
                }
                return false;
            }
            const std::size_t count = dataChunk.size() / 2u;
            floatSamples.resize(count);
            for (std::size_t i = 0; i < count; ++i) {
                const auto u = static_cast<std::uint16_t>(
                    static_cast<std::uint16_t>(dataChunk[i * 2]) |
                    static_cast<std::uint16_t>(static_cast<std::uint16_t>(dataChunk[i * 2 + 1])
                                               << 8u));
                const auto s = static_cast<std::int16_t>(u);
                floatSamples[i] = static_cast<float>(s) / 32768.0f;
            }
        } else if (bitsPerSample == 24u) {
            if ((dataChunk.size() % 3u) != 0u) {
                if (outError != nullptr) {
                    *outError = "Unaligned 24-bit WAV data chunk";
                }
                return false;
            }
            const std::size_t count = dataChunk.size() / 3u;
            floatSamples.resize(count);
            for (std::size_t i = 0; i < count; ++i) {
                std::uint32_t u = static_cast<std::uint32_t>(dataChunk[i * 3]) |
                                  (static_cast<std::uint32_t>(dataChunk[i * 3 + 1]) << 8u) |
                                  (static_cast<std::uint32_t>(dataChunk[i * 3 + 2]) << 16u);
                if ((u & 0x800000u) != 0u) {
                    u |= 0xFF000000u;
                }
                const auto v = static_cast<std::int32_t>(u);
                floatSamples[i] = static_cast<float>(v) / 8388608.0f;
            }
        } else if (bitsPerSample == 32u) {
            if ((dataChunk.size() % 4u) != 0u) {
                return false;
            }
            const std::size_t count = dataChunk.size() / 4u;
            floatSamples.resize(count);
            BinaryReader dr(dataChunk);
            for (std::size_t i = 0; i < count; ++i) {
                std::int32_t s = 0;
                dr.readI32(s);
                floatSamples[i] = static_cast<float>(static_cast<double>(s) / 2147483648.0);
            }
        } else {
            if (outError != nullptr) {
                *outError = "Unsupported PCM bit depth in WAV: " + std::to_string(bitsPerSample);
            }
            return false;
        }
    } else if (audioFormat == 3u && bitsPerSample == 32u) {
        // IEEE 32-bit float
        if ((dataChunk.size() % 4u) != 0u) {
            return false;
        }
        const std::size_t count = dataChunk.size() / 4u;
        floatSamples.resize(count);
        BinaryReader dr(dataChunk);
        for (std::size_t i = 0; i < count; ++i) {
            float f = 0.0f;
            if (!dr.readF32(f)) {
                if (outError != nullptr) {
                    *outError = "Non-finite float sample in WAV";
                }
                return false;
            }
            floatSamples[i] = std::clamp(f, -1.0f, 1.0f);
        }
    } else {
        if (outError != nullptr) {
            *outError = "Unsupported WAV format tag " + std::to_string(audioFormat);
        }
        return false;
    }

    if ((floatSamples.size() % numChannels) != 0u) {
        if (outError != nullptr) {
            *outError = "WAV sample count is not a multiple of channel count";
        }
        return false;
    }

    float peak = 0.0f;
    for (const float s : floatSamples) {
        peak = std::max(peak, std::abs(s));
    }

    const float gain = (normalize && peak > 1e-5f) ? (0.98f / peak) : 1.0f;
    if (normalize && peak > 1e-5f) {
        peak = std::min(1.0f, peak * gain);
    }

    CookedAudioData cooked{};
    cooked.guid = guid;
    cooked.name = std::move(name);
    cooked.sampleRate = sampleRate;
    cooked.channels = numChannels;
    cooked.bitsPerSample = 16;
    cooked.stream = stream;
    cooked.loop = loop;
    cooked.peakAmplitude = peak;
    cooked.samples.resize(floatSamples.size());
    for (std::size_t i = 0; i < floatSamples.size(); ++i) {
        const float scaled = std::clamp(floatSamples[i] * gain, -1.0f, 1.0f);
        const long quantized = std::lround(scaled * 32767.0f);
        cooked.samples[i] = static_cast<std::int16_t>(std::clamp<long>(quantized, -32768L, 32767L));
    }
    const double frames = static_cast<double>(cooked.frameCount());
    cooked.durationSeconds = static_cast<float>(frames / static_cast<double>(sampleRate));

    outAudio = std::move(cooked);
    return true;
}

std::vector<std::uint8_t> encodePcm16ToWav(std::uint32_t sampleRate, std::uint16_t channels,
                                           std::span<const std::int16_t> pcmSamples,
                                           std::string_view optionalListTag)
{
    const std::uint32_t dataBytes = static_cast<std::uint32_t>(pcmSamples.size() * 2u);
    const std::uint32_t listPayloadBytes =
        optionalListTag.empty() ? 0u : static_cast<std::uint32_t>(optionalListTag.size());
    const std::uint32_t listPadded = listPayloadBytes + (listPayloadBytes & 1u);
    const std::uint32_t listChunkTotal = optionalListTag.empty() ? 0u : (8u + listPadded);
    const std::uint32_t riffChunkSize = 4u + (8u + 16u) + listChunkTotal + (8u + dataBytes);

    BinaryWriter w;
    w.reserve(8u + riffChunkSize);
    w.writeBytes("RIFF", 4);
    w.writeU32(riffChunkSize);
    w.writeBytes("WAVE", 4);

    w.writeBytes("fmt ", 4);
    w.writeU32(16u);
    w.writeU16(1u); // PCM
    w.writeU16(channels);
    w.writeU32(sampleRate);
    w.writeU32(sampleRate * channels * 2u);
    w.writeU16(static_cast<std::uint16_t>(channels * 2u));
    w.writeU16(16u);

    if (!optionalListTag.empty()) {
        w.writeBytes("JUNK", 4);
        w.writeU32(listPayloadBytes);
        w.writeBytes(optionalListTag.data(), optionalListTag.size());
        if ((listPayloadBytes & 1u) != 0u) {
            w.writeU8(0u);
        }
    }

    w.writeBytes("data", 4);
    w.writeU32(dataBytes);
    for (const std::int16_t s : pcmSamples) {
        w.writeU16(static_cast<std::uint16_t>(s));
    }
    return w.take();
}

// ===========================================================================
// 6. Cooked Scene (.gescene)
// ===========================================================================

std::vector<std::uint8_t> CookedSceneData::serialize() const
{
    BinaryWriter w;
    w.writeString(name);
    w.writeVec3(boundsMin);
    w.writeVec3(boundsMax);

    w.writeU32(static_cast<std::uint32_t>(embeddedTextures.size()));
    for (const CookedTextureData& tex : embeddedTextures) {
        const std::vector<std::uint8_t> blob = tex.serialize();
        w.writeU64(static_cast<std::uint64_t>(blob.size()));
        w.writeBytes(blob.data(), blob.size());
    }

    w.writeU32(static_cast<std::uint32_t>(embeddedMaterials.size()));
    for (const CookedMaterialData& mat : embeddedMaterials) {
        const std::vector<std::uint8_t> blob = mat.serialize();
        w.writeU64(static_cast<std::uint64_t>(blob.size()));
        w.writeBytes(blob.data(), blob.size());
    }

    w.writeU32(static_cast<std::uint32_t>(embeddedMeshes.size()));
    for (const CookedMeshData& mesh : embeddedMeshes) {
        const std::vector<std::uint8_t> blob = mesh.serialize();
        w.writeU64(static_cast<std::uint64_t>(blob.size()));
        w.writeBytes(blob.data(), blob.size());
    }

    w.writeU32(static_cast<std::uint32_t>(lights.size()));
    for (const CookedSceneLight& l : lights) {
        w.writeU8(l.type);
        w.writeVec3(l.color);
        w.writeF32(l.intensity);
        w.writeF32(l.range);
        w.writeF32(l.innerConeRadians);
        w.writeF32(l.outerConeRadians);
        w.writeVec3(l.direction);
        w.writeU8(l.castsShadows ? 1u : 0u);
    }

    w.writeU32(static_cast<std::uint32_t>(nodes.size()));
    for (const CookedSceneNode& n : nodes) {
        w.writeString(n.name);
        w.writeI32(n.parentIndex);
        w.writeDVec3(n.translation);
        w.writeQuat(n.rotation);
        w.writeVec3(n.scale);
        w.writeI32(n.embeddedMeshIndex);
        w.writeGuid(n.externalMeshGuid);

        w.writeU32(static_cast<std::uint32_t>(n.embeddedMaterialIndices.size()));
        for (const std::uint32_t mi : n.embeddedMaterialIndices) {
            w.writeU32(mi);
        }

        w.writeU32(static_cast<std::uint32_t>(n.externalMaterialGuids.size()));
        for (const AssetGuid& mg : n.externalMaterialGuids) {
            w.writeGuid(mg);
        }

        w.writeI32(n.lightIndex);
        w.writeGuid(n.audioGuid);
        w.writeU8(n.castsShadows ? 1u : 0u);
        w.writeU8(n.visible ? 1u : 0u);
    }

    const std::vector<std::uint8_t> payload = w.take();
    return packCookedBinaryEnvelope(AssetType::Scene, kCookedSceneSchemaVersion, guid, payload);
}

bool CookedSceneData::deserialize(std::span<const std::uint8_t> fileBytes, CookedSceneData& outData,
                                  std::string* outError, bool verifyPayloadHash)
{
    CookedBinaryHeader hdr{};
    std::span<const std::uint8_t> payload{};
    if (!unpackCookedBinaryEnvelope(fileBytes, hdr, payload, outError, verifyPayloadHash)) {
        return false;
    }
    if (hdr.assetType != AssetType::Scene || hdr.schemaVersion != kCookedSceneSchemaVersion) {
        if (outError != nullptr) {
            *outError = "Incompatible Scene asset type or schema version";
        }
        return false;
    }

    BinaryReader r(payload);
    CookedSceneData data{};
    data.guid = hdr.guid;
    if (!r.readString(data.name) || !r.readVec3(data.boundsMin) || !r.readVec3(data.boundsMax)) {
        if (outError != nullptr) {
            *outError = "Malformed CookedSceneData header";
        }
        return false;
    }

    std::uint32_t texCount = 0;
    if (!r.readU32(texCount) || texCount > 16384u) {
        return false;
    }
    data.embeddedTextures.resize(texCount);
    for (std::uint32_t i = 0; i < texCount; ++i) {
        std::uint64_t blobSize = 0;
        std::span<const std::uint8_t> blob{};
        if (!r.readU64(blobSize) || !r.readSubSpan(static_cast<std::size_t>(blobSize), blob) ||
            !CookedTextureData::deserialize(blob, data.embeddedTextures[i], outError, false)) {
            return false;
        }
    }

    std::uint32_t matCount = 0;
    if (!r.readU32(matCount) || matCount > 16384u) {
        return false;
    }
    data.embeddedMaterials.resize(matCount);
    for (std::uint32_t i = 0; i < matCount; ++i) {
        std::uint64_t blobSize = 0;
        std::span<const std::uint8_t> blob{};
        if (!r.readU64(blobSize) || !r.readSubSpan(static_cast<std::size_t>(blobSize), blob) ||
            !CookedMaterialData::deserialize(blob, data.embeddedMaterials[i], outError, false)) {
            return false;
        }
    }

    std::uint32_t meshCount = 0;
    if (!r.readU32(meshCount) || meshCount > 65536u) {
        return false;
    }
    data.embeddedMeshes.resize(meshCount);
    for (std::uint32_t i = 0; i < meshCount; ++i) {
        std::uint64_t blobSize = 0;
        std::span<const std::uint8_t> blob{};
        if (!r.readU64(blobSize) || !r.readSubSpan(static_cast<std::size_t>(blobSize), blob) ||
            !CookedMeshData::deserialize(blob, data.embeddedMeshes[i], outError, false)) {
            return false;
        }
    }

    std::uint32_t lightCount = 0;
    if (!r.readU32(lightCount) || lightCount > 65536u) {
        return false;
    }
    data.lights.resize(lightCount);
    for (std::uint32_t i = 0; i < lightCount; ++i) {
        CookedSceneLight& l = data.lights[i];
        std::uint8_t cs = 0;
        if (!r.readU8(l.type) || !r.readVec3(l.color) || !r.readF32(l.intensity) ||
            !r.readF32(l.range) || !r.readF32(l.innerConeRadians) ||
            !r.readF32(l.outerConeRadians) || !r.readVec3(l.direction) || !r.readU8(cs) ||
            l.type > 2u) {
            return false;
        }
        l.castsShadows = (cs != 0u);
    }

    std::uint32_t nodeCount = 0;
    if (!r.readU32(nodeCount) || nodeCount > kMaxSceneNodes) {
        return false;
    }
    data.nodes.resize(nodeCount);
    for (std::uint32_t i = 0; i < nodeCount; ++i) {
        CookedSceneNode& n = data.nodes[i];
        std::uint32_t embMatCount = 0;
        std::uint32_t extMatCount = 0;
        std::uint8_t cs = 0;
        std::uint8_t vis = 0;
        if (!r.readString(n.name) || !r.readI32(n.parentIndex) || !r.readDVec3(n.translation) ||
            !r.readQuat(n.rotation) || !r.readVec3(n.scale) || !r.readI32(n.embeddedMeshIndex) ||
            !r.readGuid(n.externalMeshGuid) || !r.readU32(embMatCount) || embMatCount > 4096u) {
            return false;
        }
        if (n.parentIndex >= static_cast<std::int32_t>(nodeCount) || n.parentIndex < -1) {
            if (outError != nullptr) {
                *outError = "Out-of-bounds parentIndex in CookedSceneNode";
            }
            return false;
        }
        n.embeddedMaterialIndices.resize(embMatCount);
        for (std::uint32_t mi = 0; mi < embMatCount; ++mi) {
            if (!r.readU32(n.embeddedMaterialIndices[mi])) {
                return false;
            }
        }
        if (!r.readU32(extMatCount) || extMatCount > 4096u) {
            return false;
        }
        n.externalMaterialGuids.resize(extMatCount);
        for (std::uint32_t mi = 0; mi < extMatCount; ++mi) {
            if (!r.readGuid(n.externalMaterialGuids[mi])) {
                return false;
            }
        }
        if (!r.readI32(n.lightIndex) || !r.readGuid(n.audioGuid) || !r.readU8(cs) ||
            !r.readU8(vis)) {
            return false;
        }
        n.castsShadows = (cs != 0u);
        n.visible = (vis != 0u);
    }

    if (r.remaining() != 0) {
        if (outError != nullptr) {
            *outError = "Trailing unexpected bytes in CookedSceneData";
        }
        return false;
    }

    outData = std::move(data);
    return true;
}

// ===========================================================================
// Runtime RHI / Scene Hydration Helpers (non-headless)
// ===========================================================================
#if !defined(GE_HEADLESS) || GE_HEADLESS == 0

std::shared_ptr<render::Mesh> createRuntimeMeshFromCooked(rhi::IDevice& device,
                                                          const CookedMeshData& cooked)
{
    if (cooked.lods.empty()) {
        return nullptr;
    }
    std::vector<render::MeshLodData> lodChain;
    lodChain.reserve(cooked.lods.size());
    for (const CookedMeshLod& srcLod : cooked.lods) {
        render::MeshLodData dstLod{};
        dstLod.maxDistance = srcLod.maxDistance;
        dstLod.vertices.resize(srcLod.vertices.size());
        for (std::size_t i = 0; i < srcLod.vertices.size(); ++i) {
            dstLod.vertices[i].position = srcLod.vertices[i].position;
            dstLod.vertices[i].normal = srcLod.vertices[i].normal;
            dstLod.vertices[i].tangent = srcLod.vertices[i].tangent;
            dstLod.vertices[i].uv0 = srcLod.vertices[i].uv0;
        }
        dstLod.indices = srcLod.indices;
        dstLod.subMeshes.resize(srcLod.subMeshes.size());
        for (std::size_t i = 0; i < srcLod.subMeshes.size(); ++i) {
            dstLod.subMeshes[i].firstIndex = srcLod.subMeshes[i].firstIndex;
            dstLod.subMeshes[i].indexCount = srcLod.subMeshes[i].indexCount;
            dstLod.subMeshes[i].baseVertex = srcLod.subMeshes[i].baseVertex;
            dstLod.subMeshes[i].materialIndex = srcLod.subMeshes[i].materialIndex;
            dstLod.subMeshes[i].localBounds.min = srcLod.subMeshes[i].boundsMin;
            dstLod.subMeshes[i].localBounds.max = srcLod.subMeshes[i].boundsMax;
        }
        lodChain.push_back(std::move(dstLod));
    }
    return std::make_shared<render::Mesh>(device, lodChain,
                                          cooked.name.empty() ? "CookedMesh" : cooked.name);
}

std::shared_ptr<rhi::ITexture> createRuntimeTextureFromCooked(rhi::IDevice& device,
                                                              const CookedTextureData& cooked)
{
    if (cooked.mips.empty()) {
        return nullptr;
    }

    rhi::TextureFormat fmt = cooked.format;
    // Fallback if target device does not support BC7/BC5 (e.g. restricted context)
    const auto& caps = device.capabilities();
    if ((fmt == rhi::TextureFormat::BC7_SRGB || fmt == rhi::TextureFormat::BC7_UNORM) &&
        !caps.supportsBC7) {
        return nullptr;
    }
    if (fmt == rhi::TextureFormat::BC5_UNORM && !caps.supportsBC5) {
        return nullptr;
    }

    rhi::TextureDesc desc{};
    desc.dimension = rhi::TextureDimension::Tex2D;
    desc.format = fmt;
    desc.width = cooked.baseWidth;
    desc.height = cooked.baseHeight;
    desc.mipLevels = static_cast<std::uint32_t>(cooked.mips.size());
    desc.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::TransferDst;
    desc.debugName = cooked.name.empty() ? "CookedTex" : cooked.name;

    auto tex = device.createTexture(desc);
    if (!tex) {
        return nullptr;
    }
    const bool compressed = rhi::isCompressedFormat(fmt);
    for (std::uint32_t level = 0; level < static_cast<std::uint32_t>(cooked.mips.size()); ++level) {
        const CookedTextureMip& mip = cooked.mips[level];
        if (compressed) {
            tex->uploadCompressedMip(level, 0, mip.bytes.data(), mip.bytes.size());
        } else {
            tex->uploadMip(level, 0, mip.bytes.data(), mip.bytes.size());
        }
    }
    return tex;
}

std::shared_ptr<render::Material>
createRuntimeMaterialFromCooked(const CookedMaterialData& cooked,
                                const TextureResolveFn& resolveTexture)
{
    auto mat = std::make_shared<render::Material>(cooked.name.empty() ? "CookedMat" : cooked.name);
    mat->baseColorFactor = cooked.baseColorFactor;
    mat->metallicFactor = cooked.metallicFactor;
    mat->roughnessFactor = cooked.roughnessFactor;
    mat->normalScale = cooked.normalScale;
    mat->occlusionStrength = cooked.occlusionStrength;
    mat->emissiveFactor = cooked.emissiveFactor;
    mat->alphaMode = static_cast<render::AlphaMode>(std::min<std::uint8_t>(cooked.alphaMode, 2u));
    mat->alphaCutoff = cooked.alphaCutoff;
    mat->doubleSided = cooked.doubleSided;
    mat->unlit = cooked.unlit;

    if (resolveTexture) {
        if (cooked.baseColorTexGuid.valid() || !cooked.baseColorTexPath.empty()) {
            mat->baseColorTexture = resolveTexture(cooked.baseColorTexGuid, cooked.baseColorTexPath,
                                                   render::TextureColorSpace::SrgbColor);
        }
        if (cooked.metallicRoughnessTexGuid.valid() || !cooked.metallicRoughnessTexPath.empty()) {
            mat->metallicRoughnessTexture =
                resolveTexture(cooked.metallicRoughnessTexGuid, cooked.metallicRoughnessTexPath,
                               render::TextureColorSpace::LinearData);
        }
        if (cooked.normalTexGuid.valid() || !cooked.normalTexPath.empty()) {
            mat->normalTexture = resolveTexture(cooked.normalTexGuid, cooked.normalTexPath,
                                                render::TextureColorSpace::LinearNormalMap);
        }
        if (cooked.occlusionTexGuid.valid() || !cooked.occlusionTexPath.empty()) {
            mat->occlusionTexture = resolveTexture(cooked.occlusionTexGuid, cooked.occlusionTexPath,
                                                   render::TextureColorSpace::LinearData);
        }
        if (cooked.emissiveTexGuid.valid() || !cooked.emissiveTexPath.empty()) {
            mat->emissiveTexture = resolveTexture(cooked.emissiveTexGuid, cooked.emissiveTexPath,
                                                  render::TextureColorSpace::SrgbColor);
        }
    }
    return mat;
}

std::shared_ptr<render::ShaderVariant>
createRuntimeShaderFromCooked(rhi::IDevice& device, const CookedShaderData& cooked,
                              std::string_view permutationKey)
{
    const CookedShaderPermutation* perm = cooked.findPermutation(permutationKey);
    if (perm == nullptr) {
        return nullptr;
    }

    rhi::ShaderProgramDesc desc{};
    desc.debugName = cooked.name.empty() ? "CookedShader" : cooked.name;
    if (cooked.isCompute) {
        desc.computeSource = perm->computeSource;
    } else {
        desc.vertexSource = perm->vertexSource;
        desc.fragmentSource = perm->fragmentSource;
    }
    auto prog = device.createShaderProgram(desc);
    if (!prog) {
        return nullptr;
    }
    return std::make_shared<render::ShaderVariant>(std::move(prog), desc.debugName);
}

std::shared_ptr<render::GltfSceneAsset>
createRuntimeSceneAssetFromCooked(rhi::IDevice& device, const CookedSceneData& cooked,
                                  const TextureResolveFn& resolveExternalTexture)
{
    auto asset = std::make_shared<render::GltfSceneAsset>();
    asset->sceneBounds.min = cooked.boundsMin;
    asset->sceneBounds.max = cooked.boundsMax;

    std::unordered_map<AssetGuid, std::shared_ptr<rhi::ITexture>> embeddedTexMap;
    asset->textures.reserve(cooked.embeddedTextures.size());
    for (const CookedTextureData& ct : cooked.embeddedTextures) {
        auto tex = createRuntimeTextureFromCooked(device, ct);
        if (tex && ct.guid.valid()) {
            embeddedTexMap[ct.guid] = tex;
        }
        asset->textures.push_back(std::move(tex));
    }

    auto combinedResolver = [&](const AssetGuid& guid, std::string_view path,
                                render::TextureColorSpace cs) -> std::shared_ptr<rhi::ITexture> {
        if (guid.valid()) {
            if (const auto it = embeddedTexMap.find(guid); it != embeddedTexMap.end()) {
                return it->second;
            }
        }
        if (resolveExternalTexture) {
            return resolveExternalTexture(guid, path, cs);
        }
        return nullptr;
    };

    asset->materials.reserve(cooked.embeddedMaterials.size());
    for (const CookedMaterialData& cm : cooked.embeddedMaterials) {
        asset->materials.push_back(createRuntimeMaterialFromCooked(cm, combinedResolver));
    }

    auto fallbackMat = std::make_shared<render::Material>("CookedSceneDefault");

    asset->meshes.reserve(cooked.embeddedMeshes.size());
    asset->meshMaterialBindings.resize(cooked.embeddedMeshes.size());
    for (std::size_t mi = 0; mi < cooked.embeddedMeshes.size(); ++mi) {
        auto runtimeMesh = createRuntimeMeshFromCooked(device, cooked.embeddedMeshes[mi]);
        if (runtimeMesh && runtimeMesh->lodCount() > 0) {
            for (const auto& sm : runtimeMesh->lod(0).subMeshes) {
                if (sm.materialIndex >= asset->meshMaterialBindings[mi].size()) {
                    asset->meshMaterialBindings[mi].resize(sm.materialIndex + 1u, fallbackMat);
                }
                if (sm.materialIndex < asset->materials.size() &&
                    asset->materials[sm.materialIndex]) {
                    asset->meshMaterialBindings[mi][sm.materialIndex] =
                        asset->materials[sm.materialIndex];
                }
            }
        }
        asset->meshes.push_back(std::move(runtimeMesh));
    }

    asset->lights.reserve(cooked.lights.size());
    for (const CookedSceneLight& cl : cooked.lights) {
        render::LightComponent lc{};
        lc.type = static_cast<render::LightType>(std::min<std::uint8_t>(cl.type, 2u));
        lc.color = cl.color;
        lc.intensity = cl.intensity;
        lc.range = cl.range;
        lc.innerConeRadians = cl.innerConeRadians;
        lc.outerConeRadians = cl.outerConeRadians;
        lc.direction = cl.direction;
        lc.castsShadows = cl.castsShadows;
        asset->lights.push_back(lc);
    }

    asset->nodes.reserve(cooked.nodes.size());
    for (const CookedSceneNode& cn : cooked.nodes) {
        render::GltfNodeTemplate nt{};
        nt.name = cn.name;
        nt.parentIndex = cn.parentIndex;
        nt.translation = cn.translation;
        nt.rotation = cn.rotation;
        nt.scale = cn.scale;
        nt.meshIndex = cn.embeddedMeshIndex;
        nt.lightIndex = cn.lightIndex;
        asset->nodes.push_back(std::move(nt));
    }

    return asset;
}

#endif

} // namespace ge::assets
