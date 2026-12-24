// engine/src/assets/asset_guid.cpp
#include "assets/asset_guid.h"

#include "assets/sha256.h"

#include <random>

namespace ge::assets
{

namespace
{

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

std::string normalizeLogicalPath(std::string_view rawPath)
{
    std::string out;
    out.reserve(rawPath.size());
    for (const char c : rawPath) {
        const char norm = (c == '\\') ? '/' : c;
        if (norm == '/' && !out.empty() && out.back() == '/') {
            continue;
        }
        out.push_back(norm);
    }
    while (out.size() >= 2 && out[0] == '.' && out[1] == '/') {
        out.erase(0, 2);
    }
    return out;
}

} // namespace

AssetGuid AssetGuid::fromPathDeterministic(std::string_view canonicalRelativePath) noexcept
{
    const std::string norm = normalizeLogicalPath(canonicalRelativePath);
    if (norm.empty()) {
        return nil();
    }

    Sha256Hasher hasher;
    hasher.update("ge::assets::uuid_namespace::v1:");
    hasher.update(norm);
    Sha256Digest digest = hasher.finalize();

    // Set RFC 4122 version 5 (0101) and variant (10xx) bits in first 16 bytes
    digest.bytes[6] = static_cast<std::uint8_t>((digest.bytes[6] & 0x0Fu) | 0x50u);
    digest.bytes[8] = static_cast<std::uint8_t>((digest.bytes[8] & 0x3Fu) | 0x80u);

    std::uint64_t hi = 0;
    std::uint64_t lo = 0;
    for (std::size_t i = 0; i < 8u; ++i) {
        hi = (hi << 8u) | static_cast<std::uint64_t>(digest.bytes[i]);
        lo = (lo << 8u) | static_cast<std::uint64_t>(digest.bytes[i + 8u]);
    }
    return AssetGuid{hi, lo};
}

AssetGuid AssetGuid::generateRandom() noexcept
{
    std::random_device rd;
    std::mt19937_64 rng((static_cast<std::uint64_t>(rd()) << 32u) ^
                        static_cast<std::uint64_t>(rd()));
    std::uint64_t hi = rng();
    std::uint64_t lo = rng();

    // RFC 4122 UUIDv4 version (bits 12..15 of time_hi_and_version = 0100)
    hi = (hi & 0xFFFFFFFFFFFF0FFFull) | 0x0000000000004000ull;
    // RFC 4122 variant (bits 62..63 of clock_seq = 10)
    lo = (lo & 0x3FFFFFFFFFFFFFFFull) | 0x8000000000000000ull;
    return AssetGuid{hi, lo};
}

AssetGuid AssetGuid::parse(std::string_view text) noexcept
{
    // Trim leading/trailing whitespace
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t' || text.front() == '\r' ||
                             text.front() == '\n')) {
        text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r' ||
                             text.back() == '\n')) {
        text.remove_suffix(1);
    }

    if (text.size() != 36 && text.size() != 32) {
        return nil();
    }

    std::uint8_t raw[16]{};
    std::size_t byteIdx = 0;
    std::size_t i = 0;
    while (i < text.size()) {
        if (text.size() == 36 && (i == 8 || i == 13 || i == 18 || i == 23)) {
            if (text[i] != '-') {
                return nil();
            }
            ++i;
            continue;
        }
        if (i + 1 >= text.size() || byteIdx >= 16) {
            return nil();
        }
        const int hiNibble = hexNibble(text[i]);
        const int loNibble = hexNibble(text[i + 1]);
        if (hiNibble < 0 || loNibble < 0) {
            return nil();
        }
        raw[byteIdx++] = static_cast<std::uint8_t>((static_cast<unsigned int>(hiNibble) << 4u) |
                                                   static_cast<unsigned int>(loNibble));
        i += 2;
    }
    if (byteIdx != 16) {
        return nil();
    }

    std::uint64_t hi = 0;
    std::uint64_t lo = 0;
    for (int b = 0; b < 8; ++b) {
        hi = (hi << 8u) | static_cast<std::uint64_t>(raw[b]);
        lo = (lo << 8u) | static_cast<std::uint64_t>(raw[b + 8]);
    }
    return AssetGuid{hi, lo};
}

std::string AssetGuid::toString() const
{
    static constexpr char kHex[] = "0123456789abcdef";
    std::uint8_t raw[16]{};
    for (int b = 0; b < 8; ++b) {
        raw[b] = static_cast<std::uint8_t>((hi >> static_cast<unsigned int>((7 - b) * 8)) & 0xFFu);
        raw[b + 8] =
            static_cast<std::uint8_t>((lo >> static_cast<unsigned int>((7 - b) * 8)) & 0xFFu);
    }

    std::string out;
    out.reserve(36);
    for (int b = 0; b < 16; ++b) {
        if (b == 4 || b == 6 || b == 8 || b == 10) {
            out.push_back('-');
        }
        out.push_back(kHex[(static_cast<unsigned int>(raw[b]) >> 4u) & 0x0Fu]);
        out.push_back(kHex[static_cast<unsigned int>(raw[b]) & 0x0Fu]);
    }
    return out;
}

} // namespace ge::assets
