// engine/src/gameplay/health.cpp
// Health, armour and damage resolution (M5-08).
#include "gameplay/health.h"

#include "core/log.h"

#include <algorithm>
#include <cmath>

namespace ge::gameplay
{

DamageResult applyDamage(HealthComponent& health, const DamageInfo& info)
{
    DamageResult result;
    result.healthRemaining = health.health;

    // A dead or invulnerable target takes nothing. This is checked here rather
    // than at every call site, so a bullet and an explosion cannot disagree.
    if (health.dead || health.invulnerable) {
        result.ignored = true;
        return result;
    }
    if (!std::isfinite(info.amount) || info.amount <= 0.0f) {
        result.ignored = true;
        return result;
    }
    // A friendly hit does nothing: the team check lives here so a stray pellet
    // cannot damage a teammate.
    if (info.instigatorTeam != Team::None && health.team != Team::None &&
        !areHostile(info.instigatorTeam, health.team)) {
        result.ignored = true;
        return result;
    }

    float remaining = info.amount;

    // Armour absorbs a fraction of the damage until it runs out.
    if (!info.ignoreArmor && health.armor > 0.0f && health.armorAbsorption > 0.0f) {
        const float absorption = glm::clamp(health.armorAbsorption, 0.0f, 1.0f);
        const float wanted = remaining * absorption;
        const float absorbed = std::min(wanted, health.armor);
        health.armor -= absorbed;
        remaining -= absorbed;
        result.armorAbsorbed = absorbed;
    }

    health.health -= remaining;
    result.damageTaken = remaining;
    result.applied = true;
    health.timeSinceDamage = 0.0f;
    health.lastInstigator = info.instigator;
    health.lastDamageType = info.type;
    health.lastDamageDirection = info.direction;

    if (health.health <= 0.0f) {
        health.health = 0.0f;
        health.dead = true;
        result.killed = true;
    }
    result.healthRemaining = health.health;
    return result;
}

DamageResult damageEntity(ECSManager& ecs, Entity target, const DamageInfo& info,
                          const DeathCallback& onDeath)
{
    DamageResult result;
    HealthComponent* health = ecs.tryGetComponent<HealthComponent>(target);
    if (health == nullptr) {
        result.ignored = true;
        return result;
    }
    result = applyDamage(*health, info);
    if (result.killed && onDeath) {
        onDeath(ecs, target, info);
    }
    return result;
}

float heal(HealthComponent& health, float amount)
{
    if (health.dead || !std::isfinite(amount) || amount <= 0.0f) {
        return 0.0f;
    }
    const float before = health.health;
    health.health = std::min(health.health + amount, health.maxHealth);
    return health.health - before;
}

float addArmor(HealthComponent& health, float amount)
{
    if (health.dead || !std::isfinite(amount) || amount <= 0.0f) {
        return 0.0f;
    }
    const float before = health.armor;
    health.armor = std::min(health.armor + amount, health.maxArmor);
    return health.armor - before;
}

void updateHealthTimers(ECSManager& ecs, float deltaSeconds)
{
    if (!(deltaSeconds > 0.0f)) {
        return;
    }
    // Sweep every slot; the ECS reuses indices, so a stale slot is skipped.
    const std::size_t capacity = ecs.capacity();
    for (EntityIndex index = 0; index < capacity; ++index) {
        const Entity entity = ecs.findEntity(index);
        if (!entity.isValid()) {
            continue;
        }
        HealthComponent* health = ecs.tryGetComponent<HealthComponent>(entity);
        if (health != nullptr) {
            health->timeSinceDamage += deltaSeconds;
        }
    }
}

float healthFraction(const HealthComponent& health) noexcept
{
    if (health.maxHealth <= 0.0f) {
        return 0.0f;
    }
    return glm::clamp(health.health / health.maxHealth, 0.0f, 1.0f);
}

} // namespace ge::gameplay
