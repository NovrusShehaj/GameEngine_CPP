// engine/src/assets/sha256.cpp
#include "assets/sha256.h"

#include <cstring>
#include <fstream>

namespace ge::assets
{

namespace
{

constexpr std::uint32_t kSha256K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u,
    0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu,
    0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu,
    0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau, 0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu,
    0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
    0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u, 0x19a4c116u,
    0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u,
    0xc67178f2u,
};

constexpr std::uint32_t rotr32(std::uint32_t x, unsigned int n) noexcept
{
    return (x >> n) | (x << (32u - n));
}

constexpr int hexNibble(char c) noexcept
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

} // namespace

std::string Sha256Digest::toHex() const
{
    static constexpr char kHexChars[] = "0123456789abcdef";
    std::string out(64, '0');
    for (std::size_t i = 0; i < 32; ++i) {
        out[i * 2] = kHexChars[(static_cast<unsigned int>(bytes[i]) >> 4u) & 0x0Fu];
        out[i * 2 + 1] = kHexChars[static_cast<unsigned int>(bytes[i]) & 0x0Fu];
    }
    return out;
}

bool Sha256Digest::fromHex(std::string_view hex, Sha256Digest& outDigest) noexcept
{
    if (hex.size() != 64) {
        return false;
    }
    Sha256Digest tmp{};
    for (std::size_t i = 0; i < 32; ++i) {
        const int hi = hexNibble(hex[i * 2]);
        const int lo = hexNibble(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) {
            return false;
        }
        tmp.bytes[i] = static_cast<std::uint8_t>((static_cast<unsigned int>(hi) << 4u) |
                                                 static_cast<unsigned int>(lo));
    }
    outDigest = tmp;
    return true;
}

Sha256Hasher::Sha256Hasher() noexcept
{
    reset();
}

void Sha256Hasher::reset() noexcept
{
    m_state[0] = 0x6a09e667u;
    m_state[1] = 0xbb67ae85u;
    m_state[2] = 0x3c6ef372u;
    m_state[3] = 0xa54ff53au;
    m_state[4] = 0x510e527fu;
    m_state[5] = 0x9b05688cu;
    m_state[6] = 0x1f83d9abu;
    m_state[7] = 0x5be0cd19u;
    m_bitCount = 0;
    m_bufferLen = 0;
    std::memset(m_buffer, 0, sizeof(m_buffer));
}

void Sha256Hasher::transformBlock(const std::uint8_t block[64]) noexcept
{
    std::uint32_t w[64]{};
    for (std::size_t i = 0; i < 16; ++i) {
        w[i] = (static_cast<std::uint32_t>(block[i * 4]) << 24u) |
               (static_cast<std::uint32_t>(block[i * 4 + 1]) << 16u) |
               (static_cast<std::uint32_t>(block[i * 4 + 2]) << 8u) |
               static_cast<std::uint32_t>(block[i * 4 + 3]);
    }
    for (std::size_t i = 16; i < 64; ++i) {
        const std::uint32_t s0 = rotr32(w[i - 15], 7u) ^ rotr32(w[i - 15], 18u) ^ (w[i - 15] >> 3u);
        const std::uint32_t s1 = rotr32(w[i - 2], 17u) ^ rotr32(w[i - 2], 19u) ^ (w[i - 2] >> 10u);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    std::uint32_t a = m_state[0];
    std::uint32_t b = m_state[1];
    std::uint32_t c = m_state[2];
    std::uint32_t d = m_state[3];
    std::uint32_t e = m_state[4];
    std::uint32_t f = m_state[5];
    std::uint32_t g = m_state[6];
    std::uint32_t h = m_state[7];

    for (std::size_t i = 0; i < 64; ++i) {
        const std::uint32_t s1 = rotr32(e, 6u) ^ rotr32(e, 11u) ^ rotr32(e, 25u);
        const std::uint32_t ch = (e & f) ^ ((~e) & g);
        const std::uint32_t temp1 = h + s1 + ch + kSha256K[i] + w[i];
        const std::uint32_t s0 = rotr32(a, 2u) ^ rotr32(a, 13u) ^ rotr32(a, 22u);
        const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        const std::uint32_t temp2 = s0 + maj;

        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = c;
        c = b;
        b = a;
        a = temp1 + temp2;
    }

    m_state[0] += a;
    m_state[1] += b;
    m_state[2] += c;
    m_state[3] += d;
    m_state[4] += e;
    m_state[5] += f;
    m_state[6] += g;
    m_state[7] += h;
}

void Sha256Hasher::update(const void* data, std::size_t len) noexcept
{
    if (data == nullptr || len == 0) {
        return;
    }
    const auto* bytes = static_cast<const std::uint8_t*>(data);
    m_bitCount += static_cast<std::uint64_t>(len) * 8u;

    std::size_t offset = 0;
    if (m_bufferLen > 0) {
        const std::size_t toCopy = std::min<std::size_t>(64u - m_bufferLen, len);
        std::memcpy(m_buffer + m_bufferLen, bytes, toCopy);
        m_bufferLen += toCopy;
        offset += toCopy;
        if (m_bufferLen == 64u) {
            transformBlock(m_buffer);
            m_bufferLen = 0;
        }
    }

    while (offset + 64u <= len) {
        transformBlock(bytes + offset);
        offset += 64u;
    }

    if (offset < len) {
        m_bufferLen = len - offset;
        std::memcpy(m_buffer, bytes + offset, m_bufferLen);
    }
}

void Sha256Hasher::update(std::span<const std::uint8_t> data) noexcept
{
    update(data.data(), data.size());
}

void Sha256Hasher::update(std::string_view text) noexcept
{
    update(text.data(), text.size());
}

void Sha256Hasher::updateUint8(std::uint8_t value) noexcept
{
    update(&value, 1u);
}

void Sha256Hasher::updateUint32LE(std::uint32_t value) noexcept
{
    const std::uint8_t buf[4] = {
        static_cast<std::uint8_t>(value & 0xFFu),
        static_cast<std::uint8_t>((value >> 8u) & 0xFFu),
        static_cast<std::uint8_t>((value >> 16u) & 0xFFu),
        static_cast<std::uint8_t>((value >> 24u) & 0xFFu),
    };
    update(buf, 4u);
}

void Sha256Hasher::updateUint64LE(std::uint64_t value) noexcept
{
    const std::uint8_t buf[8] = {
        static_cast<std::uint8_t>(value & 0xFFu),
        static_cast<std::uint8_t>((value >> 8u) & 0xFFu),
        static_cast<std::uint8_t>((value >> 16u) & 0xFFu),
        static_cast<std::uint8_t>((value >> 24u) & 0xFFu),
        static_cast<std::uint8_t>((value >> 32u) & 0xFFu),
        static_cast<std::uint8_t>((value >> 40u) & 0xFFu),
        static_cast<std::uint8_t>((value >> 48u) & 0xFFu),
        static_cast<std::uint8_t>((value >> 56u) & 0xFFu),
    };
    update(buf, 8u);
}

void Sha256Hasher::updateDigest(const Sha256Digest& digest) noexcept
{
    update(digest.bytes.data(), digest.bytes.size());
}

Sha256Digest Sha256Hasher::finalize() noexcept
{
    m_buffer[m_bufferLen++] = 0x80u;
    if (m_bufferLen > 56u) {
        while (m_bufferLen < 64u) {
            m_buffer[m_bufferLen++] = 0u;
        }
        transformBlock(m_buffer);
        m_bufferLen = 0;
    }
    while (m_bufferLen < 56u) {
        m_buffer[m_bufferLen++] = 0u;
    }

    for (int i = 0; i < 8; ++i) {
        m_buffer[56 + i] = static_cast<std::uint8_t>(
            (m_bitCount >> static_cast<unsigned int>((7 - i) * 8)) & 0xFFu);
    }
    transformBlock(m_buffer);

    Sha256Digest out{};
    for (std::size_t i = 0; i < 8; ++i) {
        out.bytes[i * 4] = static_cast<std::uint8_t>((m_state[i] >> 24u) & 0xFFu);
        out.bytes[i * 4 + 1] = static_cast<std::uint8_t>((m_state[i] >> 16u) & 0xFFu);
        out.bytes[i * 4 + 2] = static_cast<std::uint8_t>((m_state[i] >> 8u) & 0xFFu);
        out.bytes[i * 4 + 3] = static_cast<std::uint8_t>(m_state[i] & 0xFFu);
    }
    reset();
    return out;
}

Sha256Digest Sha256Hasher::hashBytes(const void* data, std::size_t len) noexcept
{
    Sha256Hasher hasher;
    hasher.update(data, len);
    return hasher.finalize();
}

Sha256Digest Sha256Hasher::hashBytes(std::span<const std::uint8_t> data) noexcept
{
    return hashBytes(data.data(), data.size());
}

Sha256Digest Sha256Hasher::hashString(std::string_view text) noexcept
{
    return hashBytes(text.data(), text.size());
}

bool Sha256Hasher::hashFile(const std::filesystem::path& path, Sha256Digest& outDigest,
                            std::string* outError)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        if (outError != nullptr) {
            *outError = "Cannot open file for SHA-256 hashing: " + path.string();
        }
        return false;
    }
    Sha256Hasher hasher;
    std::array<char, 65536> chunk{};
    while (file) {
        file.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
        const std::streamsize got = file.gcount();
        if (got > 0) {
            hasher.update(chunk.data(), static_cast<std::size_t>(got));
        }
    }
    if (file.bad()) {
        if (outError != nullptr) {
            *outError = "I/O error while hashing file: " + path.string();
        }
        return false;
    }
    outDigest = hasher.finalize();
    return true;
}

} // namespace ge::assets
