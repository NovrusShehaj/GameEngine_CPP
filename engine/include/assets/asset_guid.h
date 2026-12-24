// engine/include/assets/asset_guid.h
// M4-01 Stable 128-bit Asset GUIDs (RFC 4122 canonical UUID formatting,
// deterministic path-seeded generation, and random generation).
#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace ge::assets
{

struct AssetGuid {
    std::uint64_t hi = 0;
    std::uint64_t lo = 0;

    static constexpr AssetGuid nil() noexcept
    {
        return AssetGuid{0, 0};
    }

    constexpr bool valid() const noexcept
    {
        return hi != 0 || lo != 0;
    }

    // Derives a deterministic UUIDv5-style 128-bit GUID from a canonical
    // forward-slash asset-relative path so two clean checkouts scanning an
    // un-meta'd source file produce the exact same initial GUID.
    static AssetGuid fromPathDeterministic(std::string_view canonicalRelativePath) noexcept;

    // Generates a random RFC 4122 UUIDv4 GUID.
    static AssetGuid generateRandom() noexcept;

    // Parses canonical 36-char "xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx" or
    // 32-char compact hex strings. Returns AssetGuid::nil() on invalid text.
    static AssetGuid parse(std::string_view text) noexcept;

    // Returns canonical 36-char lowercase UUID string.
    std::string toString() const;

    auto operator<=>(const AssetGuid&) const = default;
    bool operator==(const AssetGuid&) const = default;
};

} // namespace ge::assets

namespace std
{
template <>
struct hash<ge::assets::AssetGuid> {
    std::size_t operator()(const ge::assets::AssetGuid& g) const noexcept
    {
        const std::size_t h1 = std::hash<std::uint64_t>{}(g.hi);
        const std::size_t h2 = std::hash<std::uint64_t>{}(g.lo);
        return h1 ^ (h2 + 0x9e3779b97f4a7c15ull + (h1 << 6u) + (h1 >> 2u));
    }
};
} // namespace std
