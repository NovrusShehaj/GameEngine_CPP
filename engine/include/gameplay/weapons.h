// engine/include/gameplay/weapons.h
// Weapons: hitscan, projectile and melee (M5-08).
//
// A weapon is data (`WeaponDesc`) plus runtime state (`WeaponState`). Firing
// resolves through the physics world's queries, so a shot cannot pass through a
// wall and the same code path works headless (D-10). Hitboxes are separate from
// physics colliders: a character's capsule is for movement, its hitboxes are for
// damage, and M6-05 will rewind the hitboxes for lag compensation.
#pragma once

#include "core/Scene.h"
#include "gameplay/gameplay_types.h"
#include "physics/physics_world.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace ge::gameplay
{

// Resolves a shot against the world. The weapon system calls this; gameplay
// supplies it so a game can decide what a hit means.
using ShotResolver = std::function<ShotResult(const glm::dvec3& origin, const glm::vec3& direction,
                                              float range, float spread, Entity shooter)>;

// The default resolver: a physics ray cast against the world, with hitboxes
// tested first so a headshot is not swallowed by the body capsule.
ShotResolver makePhysicsShotResolver(physics::PhysicsWorld& world, Scene& scene);

// Tests a ray against an entity's hitboxes. Returns the closest hitbox hit.
ShotResult raycastHitboxes(const ECSManager& ecs, Entity entity, const glm::dvec3& entityPosition,
                           const glm::dvec3& origin, const glm::vec3& direction, float maxDistance);

// Advances a weapon's timers by one fixed step.
void updateWeapon(WeaponState& weapon, float deltaSeconds);

// Starts a reload if it is possible. Returns false when it is not (already full,
// no reserve, already reloading).
bool startReload(WeaponState& weapon);

// Finishes a reload immediately (for tests and for a console command).
void finishReload(WeaponState& weapon);

// True when the weapon can fire this step, given the trigger state.
bool canFire(const WeaponState& weapon, bool triggerHeld, bool triggerPressed) noexcept;

// Consumes one round and starts the cooldown. Returns false when the weapon
// could not fire.
bool consumeShot(WeaponState& weapon);

// Fires one shot: consumes a round and resolves `pellets` rays. Returns every
// hit. `origin` is the muzzle position, `direction` the aim direction.
std::vector<ShotResult> fireShot(WeaponState& weapon, const glm::dvec3& origin,
                                 const glm::vec3& direction, Entity shooter,
                                 const ShotResolver& resolver, std::uint32_t& rngState);

// The damage a shot deals at `distance`, after falloff.
float damageAtDistance(const WeaponDesc& desc, float distance) noexcept;

// The default weapon set for the capstone: rifle, shotgun, pistol.
WeaponDesc makeRifle();
WeaponDesc makeShotgun();
WeaponDesc makePistol();

// A projectile in flight. The game mode simulates these; a hitscan weapon never
// creates one.
struct Projectile {
    Entity owner;
    Team ownerTeam;
    glm::vec3 position{0.0f};
    glm::vec3 velocity{0.0f};
    float damage = 0.0f;
    float radius = 0.05f;
    float lifetime = 5.0f;
    float age = 0.0f;
    float gravityScale = 0.0f;
    float impulse = 0.0f;
    bool active = true;
};

// Advances a projectile and reports whether it hit anything this step.
struct ProjectileStep {
    bool hit = false;
    glm::vec3 position{0.0f};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    Entity hitEntity;
    bool expired = false;
};

ProjectileStep stepProjectile(Projectile& projectile, physics::PhysicsWorld& world, float deltaSeconds,
                              const physics::QueryFilter& filter);

} // namespace ge::gameplay
