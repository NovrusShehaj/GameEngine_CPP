// engine/include/gameplay/health.h
// Health, armour and damage (M5-08).
//
// A `HealthComponent` is plain reflected data, so it saves and loads with the
// scene. `applyDamage` is the one place damage is resolved, so armour, death and
// the team check cannot diverge between a bullet and an explosion.
#pragma once

#include "ecs/ECSManager.h"
#include "gameplay/gameplay_types.h"

#include <cstdint>
#include <functional>
#include <vector>

namespace ge::gameplay
{

// Reflected health state. Attached to anything that can be damaged.
struct HealthComponent {
    float health = 100.0f;
    float maxHealth = 100.0f;
    // Armour absorbs a fraction of incoming damage before health.
    float armor = 0.0f;
    float maxArmor = 100.0f;
    // Fraction of damage armour absorbs while it lasts, in [0, 1].
    float armorAbsorption = 0.5f;
    Team team = Team::None;
    bool invulnerable = false;
    bool dead = false;
    // Set for a moment after a hit, so a HUD can flash.
    float timeSinceDamage = 1000.0f;
    // Who last damaged this entity, for kill attribution.
    Entity lastInstigator;
    DamageType lastDamageType = DamageType::Generic;
    glm::vec3 lastDamageDirection{0.0f, 0.0f, 1.0f};
};

// A callback invoked when an entity dies. The game mode uses it to award a kill
// and to spawn a death effect.
using DeathCallback = std::function<void(ECSManager&, Entity victim, const DamageInfo& info)>;

// Resolves one damage application against `health`. This is the single place
// armour, invulnerability and the team check are decided.
DamageResult applyDamage(HealthComponent& health, const DamageInfo& info);

// Applies damage to an entity that has a HealthComponent. Returns an ignored
// result when the entity has no health or is already dead. Calls `onDeath` when
// the damage kills it.
DamageResult damageEntity(ECSManager& ecs, Entity target, const DamageInfo& info,
                          const DeathCallback& onDeath = {});

// Restores health and armour, clamped to their maxima. Returns how much was
// actually restored.
float heal(HealthComponent& health, float amount);
float addArmor(HealthComponent& health, float amount);

// Ticks the per-entity damage timers. Call once per fixed step.
void updateHealthTimers(ECSManager& ecs, float deltaSeconds);

// The fraction of health remaining, in [0, 1].
float healthFraction(const HealthComponent& health) noexcept;

} // namespace ge::gameplay
