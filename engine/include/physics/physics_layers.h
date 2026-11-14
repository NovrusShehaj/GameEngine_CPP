// engine/include/physics/physics_layers.h
// Collision layers and filter rules (M5-01).
//
// Bodies belong to exactly one *object layer*; queries and characters carry a
// *filter* that decides which object layers they interact with. Both are plain
// engine-owned bitmasks, so gameplay code never mentions a Jolt type and the
// headless server resolves the same rules as the client (D-10).
//
// 32 object layers are available (Jolt is configured with
// OBJECT_LAYER_BITS=32). The first eight are named because the capstone needs
// them; the rest are free for game modules.
#pragma once

#include <cstdint>

namespace ge::physics
{

// Object layer bit indices. A body is assigned one of these; a filter is a
// mask of them.
enum class ObjectLayer : std::uint8_t {
    Static = 0,     // level geometry, never moves
    Dynamic = 1,    // simulated rigid bodies
    Character = 2,  // character controller capsules
    Trigger = 3,    // trigger volumes: overlap only, no response
    Debris = 4,     // short-lived cosmetic bodies
    Projectile = 5, // bullets and thrown objects
    Sensor = 6,     // gameplay sensors that ignore each other
    Player = 7,     // the local player's own body
    // Free layers for game code.
    Custom0 = 8,
    Custom1 = 9,
    Custom2 = 10,
    Custom3 = 11,
};

// Number of layers the engine names; game code may use up to 32.
inline constexpr std::uint8_t kNamedObjectLayers = 8;

using LayerMask = std::uint32_t;

constexpr LayerMask layerBit(ObjectLayer layer) noexcept
{
    return LayerMask{1} << static_cast<std::uint8_t>(layer);
}

constexpr LayerMask layerBit(std::uint8_t layerIndex) noexcept
{
    return layerIndex < 32u ? (LayerMask{1} << layerIndex) : LayerMask{0};
}

// Every layer.
inline constexpr LayerMask kAllLayers = 0xFFFFFFFFu;
inline constexpr LayerMask kNoLayers = 0u;

// Default interaction matrix, applied by PhysicsWorld::createDefault().
//
// The interesting entries:
//  - Static collides with everything that can move, and nothing else.
//  - Trigger and Sensor never collide with each other (a trigger inside a
//    sensor would otherwise fire twice), and never push anything.
//  - Debris does not collide with other debris: a pile of shell casings is
//    cosmetic, and the O(n^2) pair count is not worth it.
//  - Projectile does not collide with Debris or other Projectiles.
LayerMask defaultCollisionMask(ObjectLayer layer) noexcept;

// True when a body on `layer` and a body on `other` should generate contacts,
// given each side's mask. Both directions must agree: Jolt evaluates the pair
// filter once, so this is the single source of truth for the rule.
bool layersCollide(ObjectLayer layer, LayerMask layerMask, ObjectLayer other,
                   LayerMask otherMask) noexcept;

// A query's filter: which object layers it may hit, plus an optional set of
// specific bodies to ignore (the shooter's own body, for instance).
struct QueryFilter {
    LayerMask layers = kAllLayers;
    // Bodies whose user data matches any of these are skipped. PhysicsWorld
    // stores the owning Entity's index in a body's user data, so this is how
    // "ignore the player" is expressed without a Jolt dependency at the call
    // site.
    std::uint64_t ignoreUserData[4] = {0, 0, 0, 0};
    std::uint8_t ignoreUserDataCount = 0;
    bool ignoreSensors = false;

    void ignore(std::uint64_t userData) noexcept
    {
        if (ignoreUserDataCount < 4) {
            ignoreUserData[ignoreUserDataCount++] = userData;
        }
    }

    bool shouldIgnore(std::uint64_t userData) const noexcept
    {
        for (std::uint8_t i = 0; i < ignoreUserDataCount; ++i) {
            if (ignoreUserData[i] == userData) {
                return true;
            }
        }
        return false;
    }
};

} // namespace ge::physics
