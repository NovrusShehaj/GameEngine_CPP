// engine/include/gameplay/gameplay_types.h
// Shared gameplay vocabulary (M5-08).
//
// These are plain data types with no engine system behind them, so the game mode,
// the weapons, the AI and the save system all agree on what a team is, what
// damage is, and what a hit result contains.
#pragma once

#include "ecs/Entity.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace ge::gameplay
{

// Team affiliation. Neutral objects (pickups, props) are Team::None.
enum class Team : std::uint8_t { None = 0, Player = 1, Enemy = 2, Count = 3 };

bool areHostile(Team a, Team b) noexcept;

// The kind of damage, which decides the hit feedback and the death handling.
enum class DamageType : std::uint8_t {
    Generic = 0,
    Bullet,
    Explosive,
    Fall,
    Melee,
    Environment,
    Count,
};

// One damage application.
struct DamageInfo {
    float amount = 0.0f;
    DamageType type = DamageType::Generic;
    // Who caused it. May be invalid (a world hazard).
    Entity instigator;
    Team instigatorTeam = Team::None;
    // Where it came from, for a directional damage indicator.
    glm::vec3 origin{0.0f};
    glm::vec3 direction{0.0f, 0.0f, 1.0f};
    // The surface point that was hit, for a decal or a blood effect.
    glm::vec3 hitPoint{0.0f};
    glm::vec3 hitNormal{0.0f, 1.0f, 0.0f};
    // Whether armour absorbs it. Explosions usually bypass armour.
    bool ignoreArmor = false;
    // How much force to apply to a physics body at the hit point.
    float impulse = 0.0f;
};

// What happened when damage was applied.
struct DamageResult {
    bool applied = false;
    // The damage actually taken after armour.
    float damageTaken = 0.0f;
    float armorAbsorbed = 0.0f;
    float healthRemaining = 0.0f;
    bool killed = false;
    // True when the target was already dead or invulnerable.
    bool ignored = false;
};

// A weapon's firing behaviour.
enum class WeaponKind : std::uint8_t {
    Hitscan = 0,  // instant ray, no travel time
    Projectile,   // a simulated body that travels
    Melee,        // a short shape cast
    Count,
};

// How a weapon is fired.
enum class FireMode : std::uint8_t {
    Semi = 0,   // one shot per trigger press
    Auto,       // repeats while held
    Burst,      // `burstCount` shots per press
    Count,
};

// A weapon's static definition. This is what a cooked weapon asset holds.
struct WeaponDesc {
    std::string name = "Weapon";
    WeaponKind kind = WeaponKind::Hitscan;
    FireMode fireMode = FireMode::Auto;
    // Rounds per minute.
    float roundsPerMinute = 600.0f;
    std::int32_t magazineSize = 30;
    std::int32_t maxReserve = 90;
    // Damage per shot, before falloff.
    float damage = 25.0f;
    // Damage multiplier at maxRange, linearly interpolated.
    float damageAtMaxRange = 0.5f;
    float range = 100.0f;
    // Hitscan spread, radians.
    float spreadRadians = 0.01f;
    // Recoil applied to the view per shot, radians.
    float recoilPitch = 0.012f;
    float recoilYaw = 0.004f;
    // Reload time, seconds.
    float reloadSeconds = 2.0f;
    // Projectile speed, for WeaponKind::Projectile.
    float projectileSpeed = 80.0f;
    float projectileGravityScale = 0.0f;
    std::uint32_t burstCount = 3;
    float burstInterval = 0.06f;
    // How many pellets per shot (a shotgun fires several).
    std::uint32_t pellets = 1;
    // Impulse applied to a physics body at the hit point.
    float impactImpulse = 6.0f;
};

// A weapon instance's runtime state.
struct WeaponState {
    WeaponDesc desc;
    std::int32_t ammoInMagazine = 0;
    std::int32_t ammoReserve = 0;
    // Seconds until the next shot is allowed.
    float cooldownRemaining = 0.0f;
    float reloadRemaining = 0.0f;
    bool reloading = false;
    // Burst bookkeeping.
    std::uint32_t burstRemaining = 0;
    float burstTimer = 0.0f;
    // Set when the trigger was pressed but the shot could not fire yet, so a
    // semi-auto weapon fires as soon as it can.
    bool triggerBuffered = false;

    bool canFire() const noexcept
    {
        return !reloading && cooldownRemaining <= 0.0f && ammoInMagazine > 0;
    }
    bool isEmpty() const noexcept
    {
        return ammoInMagazine <= 0;
    }
};

// The result of one hitscan shot.
struct ShotResult {
    bool hit = false;
    Entity hitEntity;
    glm::vec3 hitPoint{0.0f};
    glm::vec3 hitNormal{0.0f, 1.0f, 0.0f};
    float distance = 0.0f;
    float damage = 0.0f;
    // True when the hit was a headshot (a hitbox with a damage multiplier).
    bool headshot = false;
};

// A hitbox on a character: a capsule or sphere offset from the entity's origin,
// with a damage multiplier. This is what lag compensation will rewind in M6-05.
struct Hitbox {
    std::string name;
    // Offset from the entity's world position.
    glm::vec3 offset{0.0f};
    float radius = 0.3f;
    float halfHeight = 0.3f;
    bool capsule = true;
    float damageMultiplier = 1.0f;
};

// The standard humanoid hitbox set: head, torso, legs.
std::vector<Hitbox> makeHumanoidHitboxes();

// A pickup's effect.
enum class PickupKind : std::uint8_t {
    Health = 0,
    Armor,
    Ammo,
    Weapon,
    Count,
};

struct PickupDesc {
    PickupKind kind = PickupKind::Health;
    float amount = 25.0f;
    // For PickupKind::Weapon, the weapon to grant.
    std::string weaponName;
    // Seconds before it respawns; 0 means it does not.
    float respawnSeconds = 30.0f;
    // The radius within which a player can pick it up.
    float pickupRadius = 1.0f;
    bool requiresUse = false;
};

// A trigger volume's behaviour.
enum class TriggerEvent : std::uint8_t {
    Enter = 0,
    Exit,
    Stay,
    Count,
};

// The game's high-level state.
enum class GameState : std::uint8_t {
    Loading = 0,
    Playing,
    Paused,
    GameOver,
    Victory,
    Count,
};

const char* gameStateName(GameState state) noexcept;
const char* teamName(Team team) noexcept;
const char* pickupKindName(PickupKind kind) noexcept;

} // namespace ge::gameplay
