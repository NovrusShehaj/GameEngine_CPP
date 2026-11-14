// engine/src/gameplay/weapons.cpp
// Hitscan, projectile and melee weapons (M5-08).
#include "gameplay/weapons.h"

#include "core/log.h"
#include "gameplay/health.h"
#include "scene/components.h"

#include <algorithm>
#include <cmath>

namespace ge::gameplay
{
namespace
{

// Deterministic xorshift, so a replay fires the same spread pattern.
std::uint32_t nextRandom(std::uint32_t& state) noexcept
{
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

float randomFloat(std::uint32_t& state) noexcept
{
    return static_cast<float>(nextRandom(state) >> 8) / 16777216.0f;
}

// Perturbs `direction` inside a cone of `spread` radians.
glm::vec3 applySpread(const glm::vec3& direction, float spread, std::uint32_t& rngState) noexcept
{
    if (spread <= 0.0f) {
        return direction;
    }
    const glm::vec3 axis = glm::normalize(direction);
    const glm::vec3 helper =
        std::abs(axis.y) > 0.9f ? glm::vec3(1.0f, 0.0f, 0.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
    const glm::vec3 right = glm::normalize(glm::cross(axis, helper));
    const glm::vec3 up = glm::cross(right, axis);

    const float angle = spread * std::sqrt(randomFloat(rngState));
    const float azimuth = 6.2831853f * randomFloat(rngState);
    return glm::normalize(axis * std::cos(angle) +
                          (right * std::cos(azimuth) + up * std::sin(azimuth)) * std::sin(angle));
}

// Ray against a capsule (a hitbox). Returns the entry distance, or -1 on a miss.
float rayCapsule(const glm::dvec3& origin, const glm::vec3& direction, const glm::vec3& capsuleBase,
                 float radius, float halfHeight) noexcept
{
    // A capsule is a segment with a radius. Solve the ray against the segment,
    // then against the two end spheres.
    const glm::vec3 p0 = capsuleBase + glm::vec3(0.0f, -halfHeight, 0.0f);
    const glm::vec3 p1 = capsuleBase + glm::vec3(0.0f, halfHeight, 0.0f);
    const glm::vec3 segment = p1 - p0;
    const glm::vec3 toOrigin = glm::vec3(origin) - p0;

    // Closest approach between the ray and the segment.
    const float segmentLengthSq = glm::dot(segment, segment);
    const float dirDotSegment = glm::dot(direction, segment);
    const float dirDotToOrigin = glm::dot(direction, toOrigin);
    const float segmentDotToOrigin = glm::dot(segment, toOrigin);

    float best = -1.0f;
    auto consider = [&best](float t) {
        if (t >= 0.0f && (best < 0.0f || t < best)) {
            best = t;
        }
    };

    if (segmentLengthSq > 1.0e-8f) {
        const float denominator = segmentLengthSq - dirDotSegment * dirDotSegment;
        if (std::abs(denominator) > 1.0e-8f) {
            const float t =
                (segmentDotToOrigin - dirDotToOrigin * dirDotSegment) / denominator;
            const float s = glm::clamp(t, 0.0f, 1.0f);
            const glm::vec3 closestOnSegment = p0 + segment * s;
            const glm::vec3 closestOnRay =
                glm::vec3(origin) + direction * glm::dot(closestOnSegment - glm::vec3(origin), direction);
            const float distanceSq = glm::dot(closestOnSegment - closestOnRay,
                                              closestOnSegment - closestOnRay);
            if (distanceSq <= radius * radius) {
                // Inside the cylinder: find the entry point.
                const float alongRay = glm::dot(closestOnSegment - glm::vec3(origin), direction);
                const float offset = std::sqrt(std::max(radius * radius - distanceSq, 0.0f));
                consider(alongRay - offset);
            }
        }
    }

    // End caps.
    for (const glm::vec3& centre : {p0, p1}) {
        const glm::vec3 toCentre = glm::vec3(origin) - centre;
        const float b = glm::dot(toCentre, direction);
        const float c = glm::dot(toCentre, toCentre) - radius * radius;
        const float discriminant = b * b - c;
        if (discriminant >= 0.0f) {
            consider(-b - std::sqrt(discriminant));
        }
    }
    return best;
}

} // namespace

// ---------------------------------------------------------------------------
// Hitboxes
// ---------------------------------------------------------------------------
ShotResult raycastHitboxes(const ECSManager& ecs, Entity entity, const glm::dvec3& entityPosition,
                           const glm::dvec3& origin, const glm::vec3& direction, float maxDistance)
{
    ShotResult result;
    (void)ecs;
    // The hitbox set is the standard humanoid one; a game with non-humanoid
    // characters supplies its own through the same struct.
    static const std::vector<Hitbox> kHumanoid = makeHumanoidHitboxes();

    float best = -1.0f;
    const Hitbox* bestBox = nullptr;
    for (const Hitbox& box : kHumanoid) {
        const glm::vec3 centre = glm::vec3(entityPosition) + box.offset;
        const float distance = box.capsule
                                   ? rayCapsule(origin, direction, centre, box.radius, box.halfHeight)
                                   : rayCapsule(origin, direction, centre, box.radius, 0.0f);
        if (distance >= 0.0f && distance <= maxDistance && (best < 0.0f || distance < best)) {
            best = distance;
            bestBox = &box;
        }
    }
    if (bestBox == nullptr) {
        return result;
    }
    result.hit = true;
    result.hitEntity = entity;
    result.distance = best;
    result.hitPoint = glm::vec3(origin) + direction * best;
    result.hitNormal = -direction;
    result.headshot = bestBox->damageMultiplier > 1.5f;
    return result;
}

// ---------------------------------------------------------------------------
// Shot resolution
// ---------------------------------------------------------------------------
ShotResolver makePhysicsShotResolver(physics::PhysicsWorld& world, Scene& scene)
{
    return [&world, &scene](const glm::dvec3& origin, const glm::vec3& direction, float range,
                            float spread, Entity shooter) -> ShotResult {
        ShotResult result;
        // Spread is applied by the caller (fireShot), so the resolver receives a
        // final direction.
        (void)spread;

        // Hitboxes first: a character's capsule is for movement, and a headshot
        // must not be swallowed by the body collider.
        float bestHitboxDistance = -1.0f;
        ShotResult bestHitbox;
        const std::size_t capacity = scene.ecs().capacity();
        for (EntityIndex index = 0; index < capacity; ++index) {
            const Entity entity = scene.ecs().findEntity(index);
            if (!entity.isValid() || entity == shooter) {
                continue;
            }
            if (scene.ecs().tryGetComponent<HealthComponent>(entity) == nullptr) {
                continue;
            }
            const Transform* transform = scene.transform(entity);
            if (transform == nullptr) {
                continue;
            }
            const ShotResult hitbox = raycastHitboxes(scene.ecs(), entity, transform->worldPosition(),
                                                      origin, direction, range);
            if (hitbox.hit && (bestHitboxDistance < 0.0f || hitbox.distance < bestHitboxDistance)) {
                bestHitboxDistance = hitbox.distance;
                bestHitbox = hitbox;
            }
        }

        // Then the world. A wall in front of the character blocks the shot.
        physics::QueryFilter filter;
        filter.layers = physics::layerBit(physics::ObjectLayer::Static) |
                        physics::layerBit(physics::ObjectLayer::Dynamic);
        filter.ignoreSensors = true;
        if (shooter.isValid()) {
            filter.ignore(static_cast<std::uint64_t>(shooter.index()));
        }
        const physics::RayHit worldHit = world.rayCast(origin, direction, range, filter);

        if (bestHitboxDistance >= 0.0f &&
            (!worldHit.hit || bestHitboxDistance <= worldHit.fraction * range)) {
            return bestHitbox;
        }
        if (worldHit.hit) {
            result.hit = true;
            result.hitEntity = worldHit.entity;
            result.hitPoint = glm::vec3(worldHit.position);
            result.hitNormal = worldHit.normal;
            result.distance = worldHit.fraction * range;
            return result;
        }
        return result;
    };
}

// ---------------------------------------------------------------------------
// Weapon state
// ---------------------------------------------------------------------------
void updateWeapon(WeaponState& weapon, float deltaSeconds)
{
    const float dt = std::max(deltaSeconds, 0.0f);
    if (weapon.cooldownRemaining > 0.0f) {
        weapon.cooldownRemaining = std::max(0.0f, weapon.cooldownRemaining - dt);
    }
    if (weapon.reloading) {
        weapon.reloadRemaining = std::max(0.0f, weapon.reloadRemaining - dt);
        if (weapon.reloadRemaining <= 0.0f) {
            finishReload(weapon);
        }
    }
    if (weapon.burstRemaining > 0) {
        weapon.burstTimer = std::max(0.0f, weapon.burstTimer - dt);
    }
}

bool startReload(WeaponState& weapon)
{
    if (weapon.reloading) {
        return false;
    }
    if (weapon.ammoInMagazine >= weapon.desc.magazineSize) {
        return false;
    }
    if (weapon.ammoReserve <= 0) {
        return false;
    }
    weapon.reloading = true;
    weapon.reloadRemaining = std::max(weapon.desc.reloadSeconds, 0.05f);
    weapon.burstRemaining = 0;
    return true;
}

void finishReload(WeaponState& weapon)
{
    if (!weapon.reloading) {
        return;
    }
    const std::int32_t needed = weapon.desc.magazineSize - weapon.ammoInMagazine;
    const std::int32_t available = std::min(needed, weapon.ammoReserve);
    weapon.ammoInMagazine += available;
    weapon.ammoReserve -= available;
    weapon.reloading = false;
    weapon.reloadRemaining = 0.0f;
}

bool canFire(const WeaponState& weapon, bool triggerHeld, bool triggerPressed) noexcept
{
    // A weapon that cannot fire at all (empty, reloading, cooling down) never
    // fires, whatever the trigger state. The buffered-press path below only
    // applies once the weapon is otherwise ready.
    if (!weapon.canFire()) {
        return false;
    }
    switch (weapon.desc.fireMode) {
    case FireMode::Semi:
        // One shot per press: a held trigger does not repeat.
        return triggerPressed || weapon.triggerBuffered;
    case FireMode::Burst:
        // A burst continues while it has rounds left, and a new press starts
        // one.
        return weapon.burstRemaining > 0 || triggerPressed || weapon.triggerBuffered;
    case FireMode::Auto:
    default:
        return triggerHeld || triggerPressed || weapon.triggerBuffered;
    }
}

bool consumeShot(WeaponState& weapon)
{
    if (!weapon.canFire()) {
        return false;
    }
    --weapon.ammoInMagazine;
    const float rpm = std::max(weapon.desc.roundsPerMinute, 1.0f);
    weapon.cooldownRemaining = 60.0f / rpm;
    weapon.triggerBuffered = false;

    if (weapon.desc.fireMode == FireMode::Burst) {
        if (weapon.burstRemaining == 0) {
            weapon.burstRemaining = std::max(weapon.desc.burstCount, 1u) - 1;
            weapon.burstTimer = weapon.desc.burstInterval;
        } else {
            --weapon.burstRemaining;
            weapon.burstTimer = weapon.desc.burstInterval;
        }
    }
    return true;
}

float damageAtDistance(const WeaponDesc& desc, float distance) noexcept
{
    if (desc.range <= 0.0f) {
        return desc.damage;
    }
    const float t = glm::clamp(distance / desc.range, 0.0f, 1.0f);
    return desc.damage * glm::mix(1.0f, desc.damageAtMaxRange, t);
}

std::vector<ShotResult> fireShot(WeaponState& weapon, const glm::dvec3& origin,
                                 const glm::vec3& direction, Entity shooter,
                                 const ShotResolver& resolver, std::uint32_t& rngState)
{
    std::vector<ShotResult> results;
    if (!consumeShot(weapon)) {
        return results;
    }
    const std::uint32_t pellets = std::max(weapon.desc.pellets, 1u);
    results.reserve(pellets);
    for (std::uint32_t i = 0; i < pellets; ++i) {
        const glm::vec3 perturbed = applySpread(direction, weapon.desc.spreadRadians, rngState);
        ShotResult result = resolver(origin, perturbed, weapon.desc.range, 0.0f, shooter);
        if (result.hit) {
            // The damage is the weapon's, scaled by the hitbox multiplier and
            // the distance falloff.
            result.damage = damageAtDistance(weapon.desc, result.distance);
            if (result.headshot) {
                result.damage *= 2.5f;
            }
        }
        results.push_back(result);
    }
    return results;
}

// ---------------------------------------------------------------------------
// Default weapons
// ---------------------------------------------------------------------------
WeaponDesc makeRifle()
{
    WeaponDesc desc;
    desc.name = "Rifle";
    desc.kind = WeaponKind::Hitscan;
    desc.fireMode = FireMode::Auto;
    desc.roundsPerMinute = 600.0f;
    desc.magazineSize = 30;
    desc.maxReserve = 90;
    desc.damage = 25.0f;
    desc.damageAtMaxRange = 0.7f;
    desc.range = 120.0f;
    desc.spreadRadians = 0.008f;
    desc.recoilPitch = 0.010f;
    desc.recoilYaw = 0.003f;
    desc.reloadSeconds = 2.1f;
    desc.pellets = 1;
    desc.impactImpulse = 5.0f;
    return desc;
}

WeaponDesc makeShotgun()
{
    WeaponDesc desc;
    desc.name = "Shotgun";
    desc.kind = WeaponKind::Hitscan;
    desc.fireMode = FireMode::Semi;
    desc.roundsPerMinute = 75.0f;
    desc.magazineSize = 6;
    desc.maxReserve = 24;
    desc.damage = 12.0f;
    desc.damageAtMaxRange = 0.15f;
    desc.range = 25.0f;
    desc.spreadRadians = 0.09f;
    desc.recoilPitch = 0.045f;
    desc.recoilYaw = 0.01f;
    desc.reloadSeconds = 2.8f;
    desc.pellets = 8;
    desc.impactImpulse = 3.0f;
    return desc;
}

WeaponDesc makePistol()
{
    WeaponDesc desc;
    desc.name = "Pistol";
    desc.kind = WeaponKind::Hitscan;
    desc.fireMode = FireMode::Semi;
    desc.roundsPerMinute = 300.0f;
    desc.magazineSize = 12;
    desc.maxReserve = 48;
    desc.damage = 30.0f;
    desc.damageAtMaxRange = 0.6f;
    desc.range = 60.0f;
    desc.spreadRadians = 0.012f;
    desc.recoilPitch = 0.018f;
    desc.recoilYaw = 0.005f;
    desc.reloadSeconds = 1.6f;
    desc.pellets = 1;
    desc.impactImpulse = 4.0f;
    return desc;
}

// ---------------------------------------------------------------------------
// Projectiles
// ---------------------------------------------------------------------------
ProjectileStep stepProjectile(Projectile& projectile, physics::PhysicsWorld& world,
                              float deltaSeconds, const physics::QueryFilter& filter)
{
    ProjectileStep step;
    if (!projectile.active) {
        step.expired = true;
        return step;
    }
    const float dt = std::max(deltaSeconds, 0.0f);
    projectile.age += dt;
    if (projectile.age >= projectile.lifetime) {
        projectile.active = false;
        step.expired = true;
        return step;
    }

    // Sweep the segment the projectile travels this step, so a fast projectile
    // cannot tunnel through a thin wall.
    const glm::vec3 travel = projectile.velocity * dt;
    const float distance = glm::length(travel);
    if (distance > 1.0e-6f) {
        const glm::vec3 direction = travel / distance;
        const physics::RayHit hit = world.rayCast(glm::dvec3(projectile.position), direction, distance,
                                                  filter);
        if (hit.hit) {
            step.hit = true;
            step.position = glm::vec3(hit.position);
            step.normal = hit.normal;
            step.hitEntity = hit.entity;
            projectile.position = glm::vec3(hit.position);
            projectile.active = false;
            return step;
        }
    }

    projectile.position += travel;
    // Gravity, scaled by the projectile's factor.
    projectile.velocity.y += -9.81f * projectile.gravityScale * dt;
    step.position = projectile.position;
    return step;
}

} // namespace ge::gameplay
