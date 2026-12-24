// engine/src/gameplay/ai.cpp
// AI stub: a readable state machine (M5-08).
#include "gameplay/ai.h"

#include "core/log.h"
#include "gameplay/game_mode.h"
#include "gameplay/health.h"
#include "scene/components.h"

#include <algorithm>
#include <cmath>

namespace ge::gameplay
{
namespace
{

// The agent's eye height above its feet.
constexpr float kEyeHeight = 1.6f;
// The chest height on a target, which is what the agent aims at.
constexpr float kChestHeight = 1.2f;

glm::dvec3 entityPosition(Scene& scene, Entity entity)
{
    const Transform* transform = scene.transform(entity);
    return transform != nullptr ? transform->worldPosition() : glm::dvec3(0.0);
}

} // namespace

bool aiCanSee(const AiAgent& agent, Scene& scene, physics::PhysicsWorld& physics, Entity target)
{
    if (!agent.entity.isValid() || !target.isValid()) {
        return false;
    }
    const glm::dvec3 eye = entityPosition(scene, agent.entity) + glm::dvec3(0.0, kEyeHeight, 0.0);
    const glm::dvec3 chest = entityPosition(scene, target) + glm::dvec3(0.0, kChestHeight, 0.0);
    const glm::dvec3 delta = chest - eye;
    const float distance = static_cast<float>(glm::length(delta));
    if (distance < 1.0e-4f || distance > agent.sightRange) {
        return false;
    }
    physics::QueryFilter filter;
    filter.layers = physics::layerBit(physics::ObjectLayer::Static);
    filter.ignoreSensors = true;
    const physics::RayHit hit = physics.rayCast(eye, glm::vec3(delta), distance, filter);
    // A hit before the target means a wall is in the way.
    return !hit.hit || hit.fraction >= 0.999f;
}

glm::vec3 aiAimDirection(const AiAgent& agent, Scene& scene, Entity target)
{
    const glm::dvec3 eye = entityPosition(scene, agent.entity) + glm::dvec3(0.0, kEyeHeight, 0.0);
    const glm::dvec3 chest = entityPosition(scene, target) + glm::dvec3(0.0, kChestHeight, 0.0);
    const glm::dvec3 delta = chest - eye;
    const float length = static_cast<float>(glm::length(delta));
    return length > 1.0e-5f ? glm::vec3(delta / static_cast<double>(length))
                            : glm::vec3(0.0f, 0.0f, -1.0f);
}

void updateAiAgent(AiAgent& agent, Scene& scene, physics::PhysicsWorld& physics,
                   Entity playerEntity, const ShotResolver& resolver, float deltaSeconds,
                   std::uint32_t& rngState, std::uint32_t& outShotsFired,
                   std::vector<AiFireEvent>& fireEvents)
{
    updateAiAgent(agent, scene, physics, playerEntity, resolver, deltaSeconds, rngState,
                  outShotsFired, fireEvents, AiDamageFn{});
}

void updateAiAgent(AiAgent& agent, Scene& scene, physics::PhysicsWorld& physics,
                   Entity playerEntity, const ShotResolver& resolver, float deltaSeconds,
                   std::uint32_t& rngState, std::uint32_t& outShotsFired,
                   std::vector<AiFireEvent>& fireEvents, const AiDamageFn& applyDamage)
{
    (void)rngState;
    const float dt = std::max(deltaSeconds, 0.0f);
    agent.stateTime += dt;
    agent.attackCooldown = std::max(0.0f, agent.attackCooldown - dt);
    updateWeapon(agent.weapon, dt);

    if (agent.state == AiState::Dead) {
        return;
    }

    const HealthComponent* health = scene.ecs().tryGetComponent<HealthComponent>(agent.entity);
    if (health != nullptr && health->dead) {
        agent.state = AiState::Dead;
        return;
    }

    const bool canSee = playerEntity.isValid() && aiCanSee(agent, scene, physics, playerEntity);
    const glm::dvec3 agentPosition = entityPosition(scene, agent.entity);
    const glm::dvec3 playerPosition = entityPosition(scene, playerEntity);
    const float distanceToPlayer =
        playerEntity.isValid() ? static_cast<float>(glm::length(playerPosition - agentPosition))
                               : 1.0e9f;

    // --- State transitions ------------------------------------------------
    switch (agent.state) {
    case AiState::Idle:
        // Idle becomes patrol once it has a path, or chase the moment it sees
        // the player.
        if (canSee) {
            agent.state = AiState::Chase;
            agent.stateTime = 0.0f;
        } else if (!agent.patrolPath.empty()) {
            agent.state = AiState::Patrol;
            agent.stateTime = 0.0f;
        }
        break;

    case AiState::Patrol:
        if (canSee) {
            agent.state = AiState::Chase;
            agent.stateTime = 0.0f;
        }
        break;

    case AiState::Chase:
        if (canSee && distanceToPlayer <= agent.attackRange) {
            agent.state = AiState::Attack;
            agent.stateTime = 0.0f;
        } else if (!canSee && agent.stateTime > 3.0f) {
            // Lost the player for a while: go back to patrolling.
            agent.state = agent.patrolPath.empty() ? AiState::Idle : AiState::Patrol;
            agent.stateTime = 0.0f;
        }
        break;

    case AiState::Attack:
        if (!canSee || distanceToPlayer > agent.attackRange * 1.2f) {
            agent.state = AiState::Chase;
            agent.stateTime = 0.0f;
        }
        break;

    case AiState::Dead:
    case AiState::Count:
    default:
        return;
    }

    // --- State behaviour --------------------------------------------------
    const float moveStep = agent.moveSpeed * dt;
    switch (agent.state) {
    case AiState::Patrol: {
        if (agent.patrolPath.empty()) {
            break;
        }
        const glm::dvec3 waypoint = agent.patrolPath[agent.patrolIndex % agent.patrolPath.size()];
        const glm::dvec3 delta = waypoint - agentPosition;
        const float distance = static_cast<float>(glm::length(delta));
        if (distance < 0.3f) {
            agent.patrolIndex = (agent.patrolIndex + 1) % agent.patrolPath.size();
            break;
        }
        const glm::dvec3 step =
            delta / static_cast<double>(distance) * static_cast<double>(moveStep);
        // Move through the physics world so the agent cannot walk through a
        // wall: a shape cast finds the first blocker.
        const physics::ShapeCastHit cast = physics.shapeCast(
            physics::ShapeDesc::capsule(0.3f, 0.5f), agentPosition + glm::dvec3(0.0, 0.9, 0.0),
            glm::quat(1.0f, 0.0f, 0.0f, 0.0f), glm::vec3(step), moveStep);
        const glm::dvec3 allowed =
            cast.hit ? step * static_cast<double>(std::max(cast.fraction - 0.05f, 0.0f)) : step;
        if (Transform* transform = scene.transform(agent.entity)) {
            transform->setPosition(agentPosition + allowed);
        }
        break;
    }

    case AiState::Chase: {
        if (!playerEntity.isValid()) {
            break;
        }
        const glm::dvec3 delta = playerPosition - agentPosition;
        const float distance = static_cast<float>(glm::length(delta));
        if (distance < 1.0e-4f) {
            break;
        }
        const glm::dvec3 step =
            delta / static_cast<double>(distance) * static_cast<double>(moveStep);
        const physics::ShapeCastHit cast = physics.shapeCast(
            physics::ShapeDesc::capsule(0.3f, 0.5f), agentPosition + glm::dvec3(0.0, 0.9, 0.0),
            glm::quat(1.0f, 0.0f, 0.0f, 0.0f), glm::vec3(step), moveStep);
        const glm::dvec3 allowed =
            cast.hit ? step * static_cast<double>(std::max(cast.fraction - 0.05f, 0.0f)) : step;
        if (Transform* transform = scene.transform(agent.entity)) {
            transform->setPosition(agentPosition + allowed);
        }
        break;
    }

    case AiState::Attack: {
        if (!playerEntity.isValid()) {
            break;
        }
        // Face the player and fire on the interval.
        if (agent.attackCooldown <= 0.0f && agent.weapon.canFire()) {
            const glm::vec3 aim = aiAimDirection(agent, scene, playerEntity);
            const glm::dvec3 muzzle = agentPosition + glm::dvec3(0.0, kEyeHeight, 0.0);
            const std::vector<ShotResult> results =
                fireShot(agent.weapon, muzzle, aim, agent.entity, resolver, rngState);
            if (!results.empty()) {
                ++outShotsFired;
                agent.attackCooldown = agent.attackInterval;

                AiFireEvent event;
                event.origin = muzzle;
                event.direction = aim;
                event.weaponName = agent.weapon.desc.name;
                event.playerFired = false;
                fireEvents.push_back(event);

                for (const ShotResult& result : results) {
                    if (!result.hit || !result.hitEntity.isValid() || result.damage <= 0.0f) {
                        continue;
                    }
                    DamageInfo info;
                    info.amount = result.damage;
                    info.type = DamageType::Bullet;
                    info.instigator = agent.entity;
                    info.instigatorTeam = agent.team;
                    info.origin = glm::vec3(muzzle);
                    info.direction = aim;
                    info.hitPoint = result.hitPoint;
                    info.hitNormal = result.hitNormal;
                    if (applyDamage) {
                        applyDamage(result.hitEntity, info);
                    } else {
                        damageEntity(scene.ecs(), result.hitEntity, info);
                    }
                }
            }
        }
        break;
    }

    case AiState::Idle:
    case AiState::Dead:
    case AiState::Count:
    default:
        break;
    }
}

} // namespace ge::gameplay
