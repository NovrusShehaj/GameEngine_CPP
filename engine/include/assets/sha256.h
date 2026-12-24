// engine/include/assets/sha256.h
// M4-01 / M4-02 FIPS 180-4 SHA-256 content hashing for asset cook cache keys,
// dependency invalidation, and cooked binary payload integrity checks.
#pragma once

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>

namespace ge::assets
{

struct Sha256Digest {
    std::array<std::uint8_t, 32> bytes{};

    constexpr bool isZero() const noexcept
    {
        for (const std::uint8_t b : bytes) {
            if (b != 0) {
                return false;
            }
        }
        return true;
    }

    std::string toHex() const;
    static bool fromHex(std::string_view hex, Sha256Digest& outDigest) noexcept;

    auto operator<=>(const Sha256Digest&) const = default;
    bool operator==(const Sha256Digest&) const = default;
};

class Sha256Hasher
{
public:
    Sha256Hasher() noexcept;

    void reset() noexcept;
    void update(const void* data, std::size_t len) noexcept;
    void update(std::span<const std::uint8_t> data) noexcept;
    void update(std::string_view text) noexcept;
    void updateUint8(std::uint8_t value) noexcept;
    void updateUint32LE(std::uint32_t value) noexcept;
    void updateUint64LE(std::uint64_t value) noexcept;
    void updateDigest(const Sha256Digest& digest) noexcept;

    Sha256Digest finalize() noexcept;

    static Sha256Digest hashBytes(const void* data, std::size_t len) noexcept;
    static Sha256Digest hashBytes(std::span<const std::uint8_t> data) noexcept;
    static Sha256Digest hashString(std::string_view text) noexcept;
    static bool hashFile(const std::filesystem::path& path, Sha256Digest& outDigest,
                         std::string* outError = nullptr);

private:
    void transformBlock(const std::uint8_t block[64]) noexcept;

    std::uint32_t m_state[8]{};
    std::uint64_t m_bitCount = 0;
    std::uint8_t m_buffer[64]{};
    std::size_t m_bufferLen = 0;
};

} // namespace ge::assets
