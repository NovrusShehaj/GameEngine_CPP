// engine/src/gameplay/game_mode.cpp
// GameMode: game state, player pawn, scoring, pickups, triggers and AI (M5-08).
#include "gameplay/game_mode.h"

#include "core/input_mapping.h"
#include "core/log.h"
#include "gameplay/ai.h"
#include "scene/components.h"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>

namespace ge::gameplay
{

GameMode::GameMode(Scene& scene, physics::PhysicsWorld& physics, const GameModeConfig& config)
    : m_scene(scene), m_physics(physics), m_config(config)
{
    m_resolver = makePhysicsShotResolver(m_physics, m_scene);
}

GameMode::~GameMode() = default;

// ---------------------------------------------------------------------------
// Lifecycle
// ---------------------------------------------------------------------------
bool GameMode::start()
{
    spawnPlayer();
    if (!m_pawn.entity.isValid()) {
        m_state = GameState::Loading;
        return false;
    }
    // Build physics bodies for every authored collider in the level.
    m_physics.buildFromScene(m_scene);
    m_state = GameState::Playing;
    onPlayerSpawned();
    return true;
}

void GameMode::stop()
{
    m_state = GameState::GameOver;
    m_pawn.controller.reset();
    m_pawn.entity = Entity{};
    m_pawn.weapons.clear();
}

void GameMode::setState(GameState state)
{
    m_state = state;
}

void GameMode::spawnPlayer()
{
    m_pawn.entity = m_scene.createEntity("Player");

    HealthComponent health;
    health.health = m_config.playerHealth;
    health.maxHealth = std::max(m_config.playerMaxHealth, m_config.playerHealth);
    health.armor = m_config.playerArmor;
    health.maxArmor = std::max(m_config.playerMaxArmor, m_config.playerArmor);
    health.team = Team::Player;
    m_scene.ecs().addComponent<HealthComponent>(m_pawn.entity, health);

    m_pawn.controller = std::make_unique<physics::CharacterController>(m_physics);
    if (!m_pawn.controller->spawn(m_config.playerSpawn, m_config.playerYaw)) {
        GE_LOG_ERROR("GameMode: failed to spawn the player controller");
        m_pawn.entity = Entity{};
        return;
    }
    m_pawn.yaw = m_config.playerYaw;
    m_pawn.pitch = 0.0f;
    m_pawn.eyeOffset = glm::vec3(0.0f, m_pawn.controller->config().standingEyeHeight, 0.0f);
    syncPlayerTransform();

    m_pawn.weapons.clear();
    if (m_config.giveRifle) {
        WeaponState rifle;
        rifle.desc = makeRifle();
        rifle.ammoInMagazine = rifle.desc.magazineSize;
        rifle.ammoReserve = rifle.desc.maxReserve;
        m_pawn.weapons.push_back(rifle);
    }
    if (m_config.giveShotgun) {
        WeaponState shotgun;
        shotgun.desc = makeShotgun();
        shotgun.ammoInMagazine = shotgun.desc.magazineSize;
        shotgun.ammoReserve = shotgun.desc.maxReserve;
        m_pawn.weapons.push_back(shotgun);
    }
    if (m_config.givePistol) {
        WeaponState pistol;
        pistol.desc = makePistol();
        pistol.ammoInMagazine = pistol.desc.magazineSize;
        pistol.ammoReserve = pistol.desc.maxReserve;
        m_pawn.weapons.push_back(pistol);
    }
    m_pawn.activeWeapon = 0;
}

// ---------------------------------------------------------------------------
// Aim
// ---------------------------------------------------------------------------
glm::vec3 GameMode::aimDirection() const
{
    // Yaw about +Y, pitch about the local right axis. -Z is forward, which is
    // the engine's convention.
    const float cosPitch = std::cos(m_pawn.pitch + m_pawn.recoilPitch);
    const float sinPitch = std::sin(m_pawn.pitch + m_pawn.recoilPitch);
    const float yaw = m_pawn.yaw + m_pawn.recoilYaw;
    return glm::normalize(
        glm::vec3(-std::sin(yaw) * cosPitch, sinPitch, -std::cos(yaw) * cosPitch));
}

glm::dvec3 GameMode::muzzlePosition() const
{
    if (!m_pawn.controller) {
        return glm::dvec3(0.0);
    }
    // A little forward and right of the eye, which is where a weapon model sits.
    const glm::vec3 forward = aimDirection();
    const glm::vec3 right = glm::normalize(glm::cross(forward, glm::vec3(0.0f, 1.0f, 0.0f)));
    return m_pawn.controller->eyePosition() + glm::dvec3(forward) * 0.35 + glm::dvec3(right) * 0.12;
}

// ---------------------------------------------------------------------------
// Weapons
// ---------------------------------------------------------------------------
std::vector<ShotResult> GameMode::playerFire()
{
    std::vector<ShotResult> allResults;
    if (m_pawn.weapons.empty() || !m_pawn.entity.isValid()) {
        return allResults;
    }
    WeaponState& weapon = m_pawn.weapon();
    if (!weapon.canFire()) {
        return allResults;
    }

    // Moving widens the spread; standing still is rewarded.
    const float speed = m_pawn.controller ? m_pawn.controller->state().horizontalSpeed : 0.0f;
    const float movementMultiplier = 1.0f + glm::clamp(speed / 8.0f, 0.0f, 1.0f) * 1.5f;
    const float baseSpread = weapon.desc.spreadRadians;
    weapon.desc.spreadRadians = baseSpread * movementMultiplier;

    const std::vector<ShotResult> results =
        fireShot(weapon, muzzlePosition(), aimDirection(), m_pawn.entity, m_resolver, m_rngState);
    weapon.desc.spreadRadians = baseSpread;

    if (!results.empty()) {
        ++m_lastStep.shotsFired;
        // Recoil kicks the view up and slightly sideways.
        m_pawn.recoilPitch += weapon.desc.recoilPitch;
        m_pawn.recoilYaw +=
            (static_cast<float>(m_rngState % 2001) / 1000.0f - 1.0f) * weapon.desc.recoilYaw;

        FireEvent event;
        event.origin = muzzlePosition();
        event.direction = aimDirection();
        event.weaponName = weapon.desc.name;
        event.playerFired = true;
        m_fireEvents.push_back(event);

        // Resolve damage for every pellet that hit.
        for (const ShotResult& result : results) {
            if (!result.hit || !result.hitEntity.isValid() || result.damage <= 0.0f) {
                continue;
            }
            ++m_lastStep.hits;
            DamageInfo info;
            info.amount = result.damage;
            info.type = DamageType::Bullet;
            info.instigator = m_pawn.entity;
            info.instigatorTeam = Team::Player;
            info.origin = glm::vec3(muzzlePosition());
            info.direction = aimDirection();
            info.hitPoint = result.hitPoint;
            info.hitNormal = result.hitNormal;
            info.impulse = weapon.desc.impactImpulse;
            applyDamageTo(result.hitEntity, info);
        }
    }
    allResults = results;
    return allResults;
}

bool GameMode::playerReload()
{
    if (m_pawn.weapons.empty()) {
        return false;
    }
    return startReload(m_pawn.weapon());
}

bool GameMode::selectWeapon(std::int32_t index)
{
    if (index < 0 || static_cast<std::size_t>(index) >= m_pawn.weapons.size()) {
        return false;
    }
    m_pawn.activeWeapon = index;
    return true;
}

// ---------------------------------------------------------------------------
// Damage
// ---------------------------------------------------------------------------
void GameMode::syncPlayerTransform()
{
    if (!m_pawn.controller || !m_pawn.entity.isValid()) {
        return;
    }
    Transform* transform = m_scene.transform(m_pawn.entity);
    if (transform == nullptr) {
        return;
    }
    // The entity sits at the character's feet (the controller tracks the
    // capsule centre), facing its yaw.
    const glm::dvec3 feet =
        m_pawn.controller->state().position -
        glm::dvec3(0.0, static_cast<double>(m_pawn.controller->capsuleHeight()) * 0.5, 0.0);
    transform->setPosition(feet);
    transform->setRotation(glm::angleAxis(m_pawn.yaw, glm::vec3(0.0f, 1.0f, 0.0f)));
    // AI reads world positions before the end-of-step transform update, so
    // refresh them now.
    m_scene.updateTransforms();
}

DamageResult GameMode::applyDamageTo(Entity target, const DamageInfo& info)
{
    const DamageResult result =
        damageEntity(m_scene.ecs(), target, info,
                     [this](ECSManager&, Entity victim, const DamageInfo& deathInfo) {
                         ++m_lastStep.kills;
                         // A kill by the player scores and counts.
                         if (deathInfo.instigator == m_pawn.entity) {
                             ++m_kills;
                             addScore(100);
                         }
                         onEntityKilled(victim, deathInfo.instigator, deathInfo);
                         // The player dying is a distinct event.
                         if (victim == m_pawn.entity) {
                             ++m_deaths;
                             onPlayerDied();
                         }
                     });
    return result;
}

// ---------------------------------------------------------------------------
// Pickups
// ---------------------------------------------------------------------------
std::size_t GameMode::addPickup(const PickupDesc& desc, const glm::dvec3& position)
{
    PickupInstance pickup;
    pickup.desc = desc;
    pickup.position = position;
    pickup.available = true;
    pickup.entity = m_scene.createEntity("Pickup:" + std::string(pickupKindName(desc.kind)));
    m_scene.transform(pickup.entity)->setPosition(position);
    m_pickups.push_back(std::move(pickup));
    return m_pickups.size() - 1;
}

// ---------------------------------------------------------------------------
// Triggers
// ---------------------------------------------------------------------------
std::size_t GameMode::addTrigger(Entity entity, const glm::vec3& halfExtents, std::string tag,
                                 std::function<void(Entity, TriggerEvent)> callback)
{
    TriggerInstance trigger;
    trigger.entity = entity;
    trigger.halfExtents = halfExtents;
    trigger.tag = std::move(tag);
    trigger.callback = std::move(callback);
    m_triggers.push_back(std::move(trigger));
    return m_triggers.size() - 1;
}

// ---------------------------------------------------------------------------
// AI
// ---------------------------------------------------------------------------
bool GameMode::addAiAgent(Entity entity, Team team, const WeaponDesc& weapon)
{
    if (!entity.isValid()) {
        return false;
    }
    if (m_scene.ecs().tryGetComponent<HealthComponent>(entity) == nullptr) {
        return false;
    }
    AiAgent agent;
    agent.entity = entity;
    agent.team = team;
    agent.weapon.desc = weapon;
    agent.weapon.ammoInMagazine = weapon.magazineSize;
    agent.weapon.ammoReserve = weapon.maxReserve;
    m_agents.push_back(std::move(agent));
    return true;
}

// ---------------------------------------------------------------------------
// Scoring
// ---------------------------------------------------------------------------
void GameMode::addScore(std::int32_t amount)
{
    m_score += amount;
}

// ---------------------------------------------------------------------------
// Update
// ---------------------------------------------------------------------------
void GameMode::update(float deltaSeconds, const InputMapping* input)
{
    const float dt = std::max(deltaSeconds, 0.0f);
    m_lastStep = GameplayStepResult{};
    m_footsteps.clear();
    m_fireEvents.clear();

    if (m_state != GameState::Playing) {
        return;
    }

    updatePlayer(dt, input);
    updateAi(dt);
    updatePickups(dt);
    updateTriggers();
    updateFootsteps(dt);

    // Recoil decays back to zero.
    m_pawn.recoilPitch = std::max(0.0f, m_pawn.recoilPitch - 0.12f * dt);
    m_pawn.recoilYaw *= std::max(0.0f, 1.0f - 8.0f * dt);

    updateHealthTimers(m_scene.ecs(), dt);
    m_physics.syncToScene(m_scene, 1.0f);
    m_scene.updateTransforms();

    checkWinCondition();
    onUpdate(dt);
}

void GameMode::updatePlayer(float deltaSeconds, const InputMapping* input)
{
    if (!m_pawn.controller) {
        return;
    }

    physics::CharacterInput characterInput;
    if (input != nullptr) {
        // Look.
        m_pawn.yaw -= input->lookDelta().x;
        m_pawn.pitch = glm::clamp(m_pawn.pitch - input->lookDelta().y, -1.55f, 1.55f);

        // Movement, in the camera's yaw frame.
        const float forward = input->axis("MoveForward");
        const float right = input->axis("MoveRight");
        const glm::vec3 forwardAxis(-std::sin(m_pawn.yaw), 0.0f, -std::cos(m_pawn.yaw));
        const glm::vec3 rightAxis(std::cos(m_pawn.yaw), 0.0f, -std::sin(m_pawn.yaw));
        characterInput.moveDirection = forwardAxis * forward + rightAxis * right;
        characterInput.sprint = input->action("Sprint").held;
        characterInput.crouch = input->action("Crouch").held;
        characterInput.jumpPressed = input->action("Jump").pressed;
        characterInput.jumpHeld = input->action("Jump").held;
        characterInput.yaw = m_pawn.yaw;
        characterInput.pitch = m_pawn.pitch;

        // Weapons. Every owned weapon's cooldown and reload keep running while
        // it is holstered; only the selected one takes input.
        for (WeaponState& owned : m_pawn.weapons) {
            updateWeapon(owned, deltaSeconds);
        }
        WeaponState& weapon = m_pawn.weapon();
        const bool triggerHeld = input->action("Fire").held;
        const bool triggerPressed = input->action("Fire").pressed;
        if (!weapon.reloading && weapon.isEmpty()) {
            // An empty magazine auto-reloads, which is what a modern shooter
            // does rather than leaving the player clicking.
            startReload(weapon);
        }
        if (triggerPressed) {
            weapon.triggerBuffered = true;
        }
        if (canFire(weapon, triggerHeld, triggerPressed)) {
            playerFire();
        }
        if (input->action("Reload").pressed) {
            playerReload();
        }
        if (input->action("Weapon1").pressed) {
            selectWeapon(0);
        }
        if (input->action("Weapon2").pressed) {
            selectWeapon(1);
        }
        if (input->action("Weapon3").pressed) {
            selectWeapon(2);
        }
    } else {
        // Headless: still advance the weapon timers.
        for (WeaponState& weapon : m_pawn.weapons) {
            updateWeapon(weapon, deltaSeconds);
        }
        characterInput.yaw = m_pawn.yaw;
    }

    m_pawn.controller->update(characterInput, deltaSeconds);
    syncPlayerTransform();
}

void GameMode::updateAi(float deltaSeconds)
{
    for (AiAgent& agent : m_agents) {
        if (!agent.entity.isValid() || !m_scene.isAlive(agent.entity)) {
            continue;
        }
        const HealthComponent* health =
            m_scene.ecs().tryGetComponent<HealthComponent>(agent.entity);
        if (health != nullptr && health->dead) {
            agent.state = AiState::Dead;
            continue;
        }
        // Hits go through applyDamageTo, so an AI kill is counted and a player
        // killed by an AI ends the game like any other death.
        updateAiAgent(
            agent, m_scene, m_physics, m_pawn.entity, m_resolver, deltaSeconds, m_rngState,
            m_lastStep.aiShotsFired, m_fireEvents,
            [this](Entity target, const DamageInfo& info) { return applyDamageTo(target, info); });
    }
}

void GameMode::updatePickups(float deltaSeconds)
{
    if (!m_pawn.entity.isValid() || !m_pawn.controller) {
        return;
    }
    const glm::dvec3 playerPosition = m_pawn.controller->state().position;

    for (PickupInstance& pickup : m_pickups) {
        if (!pickup.available) {
            pickup.respawnRemaining -= deltaSeconds;
            if (pickup.respawnRemaining <= 0.0f && pickup.desc.respawnSeconds > 0.0f) {
                pickup.available = true;
            }
            continue;
        }
        const float distance = static_cast<float>(glm::length(pickup.position - playerPosition));
        if (distance > pickup.desc.pickupRadius) {
            continue;
        }

        // Apply the effect.
        HealthComponent* health = m_scene.ecs().tryGetComponent<HealthComponent>(m_pawn.entity);
        if (health == nullptr) {
            continue;
        }
        bool collected = false;
        switch (pickup.desc.kind) {
        case PickupKind::Health:
            collected = heal(*health, pickup.desc.amount) > 0.0f;
            break;
        case PickupKind::Armor:
            collected = addArmor(*health, pickup.desc.amount) > 0.0f;
            break;
        case PickupKind::Ammo: {
            // Top up every weapon's reserve.
            for (WeaponState& weapon : m_pawn.weapons) {
                const std::int32_t before = weapon.ammoReserve;
                weapon.ammoReserve =
                    std::min(weapon.ammoReserve + static_cast<std::int32_t>(pickup.desc.amount),
                             weapon.desc.maxReserve);
                collected = collected || weapon.ammoReserve > before;
            }
            break;
        }
        case PickupKind::Weapon: {
            // Grant the weapon if the player does not already have it.
            bool hasIt = false;
            for (const WeaponState& weapon : m_pawn.weapons) {
                hasIt = hasIt || weapon.desc.name == pickup.desc.weaponName;
            }
            if (!hasIt && !pickup.desc.weaponName.empty()) {
                WeaponState granted;
                if (pickup.desc.weaponName == "Rifle") {
                    granted.desc = makeRifle();
                } else if (pickup.desc.weaponName == "Shotgun") {
                    granted.desc = makeShotgun();
                } else {
                    granted.desc = makePistol();
                }
                granted.ammoInMagazine = granted.desc.magazineSize;
                granted.ammoReserve = granted.desc.maxReserve;
                m_pawn.weapons.push_back(granted);
                collected = true;
            }
            break;
        }
        case PickupKind::Count:
        default:
            break;
        }

        if (!collected) {
            continue;
        }
        pickup.available = false;
        pickup.respawnRemaining = pickup.desc.respawnSeconds;
        ++m_lastStep.pickupsCollected;
        onPickupCollected(m_pawn.entity, pickup);
    }
}

void GameMode::updateTriggers()
{
    if (!m_pawn.controller) {
        return;
    }
    const glm::dvec3 playerPosition = m_pawn.controller->state().position;

    for (TriggerInstance& trigger : m_triggers) {
        const Transform* transform = m_scene.transform(trigger.entity);
        const glm::dvec3 centre =
            transform != nullptr ? transform->worldPosition() : glm::dvec3(0.0);
        const glm::dvec3 delta = playerPosition - centre;
        const bool inside = std::abs(delta.x) <= static_cast<double>(trigger.halfExtents.x) &&
                            std::abs(delta.y) <= static_cast<double>(trigger.halfExtents.y) &&
                            std::abs(delta.z) <= static_cast<double>(trigger.halfExtents.z);

        const auto occupant =
            std::find(trigger.occupants.begin(), trigger.occupants.end(), m_pawn.entity);
        const bool wasInside = occupant != trigger.occupants.end();

        if (inside && !wasInside) {
            trigger.occupants.push_back(m_pawn.entity);
            ++m_lastStep.triggerEvents;
            if (trigger.callback) {
                trigger.callback(m_pawn.entity, TriggerEvent::Enter);
            }
        } else if (!inside && wasInside) {
            trigger.occupants.erase(occupant);
            ++m_lastStep.triggerEvents;
            if (trigger.callback) {
                trigger.callback(m_pawn.entity, TriggerEvent::Exit);
            }
        } else if (inside && wasInside) {
            if (trigger.callback) {
                trigger.callback(m_pawn.entity, TriggerEvent::Stay);
            }
        }
    }
}

void GameMode::updateFootsteps(float deltaSeconds)
{
    if (!m_pawn.controller) {
        return;
    }
    const physics::CharacterState& state = m_pawn.controller->state();
    if (!state.onGround || state.horizontalSpeed < 0.5f) {
        m_pawn.footstepTimer = 0.0f;
        return;
    }
    m_pawn.footstepTimer -= deltaSeconds;
    if (m_pawn.footstepTimer > 0.0f) {
        return;
    }
    // Faster movement means faster footsteps.
    const float speedRatio = glm::clamp(state.horizontalSpeed / 5.6f, 0.5f, 2.0f);
    m_pawn.footstepTimer = m_config.footstepInterval / speedRatio;
    m_footsteps.push_back(state.position);
}

void GameMode::checkWinCondition()
{
    if (m_config.killTarget <= 0 || m_state != GameState::Playing) {
        return;
    }
    if (m_kills >= m_config.killTarget) {
        m_state = GameState::Victory;
    }
}

// ---------------------------------------------------------------------------
// Hooks
// ---------------------------------------------------------------------------
void GameMode::onPlayerSpawned() {}

void GameMode::onEntityKilled(Entity victim, Entity killer, const DamageInfo& info)
{
    (void)victim;
    (void)killer;
    (void)info;
}

void GameMode::onPickupCollected(Entity collector, const PickupInstance& pickup)
{
    (void)collector;
    (void)pickup;
}

void GameMode::onPlayerDied()
{
    m_state = GameState::GameOver;
}

void GameMode::onUpdate(float deltaSeconds)
{
    (void)deltaSeconds;
}

} // namespace ge::gameplay
