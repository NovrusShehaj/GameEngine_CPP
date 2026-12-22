// engine/include/gameplay/game_mode.h
// GameMode: game state, player pawn, scoring and the frame's gameplay step
// (M5-08).
//
// One GameMode owns the gameplay rules for a session: it spawns the player,
// routes input to the pawn, resolves shots into damage, runs pickups and
// triggers, ticks the AI, and decides when the game is over. A game module
// (D-11) derives from it to add rules; the base class is a complete
// single-player shooting-range game on its own, which is what Capstone 0 needs.
#pragma once

#include "core/Scene.h"
#include "gameplay/ai.h"
#include "gameplay/gameplay_types.h"
#include "gameplay/health.h"
#include "gameplay/weapons.h"
#include "physics/character_controller.h"
#include "physics/physics_world.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace ge::input
{
}
namespace ge
{
class InputMapping;
}

namespace ge::gameplay
{

// The player's pawn: a character controller plus weapons and a camera.
struct Pawn {
    Entity entity;
    std::unique_ptr<physics::CharacterController> controller;
    std::vector<WeaponState> weapons;
    std::int32_t activeWeapon = 0;
    // Look angles, radians.
    float yaw = 0.0f;
    float pitch = 0.0f;
    // Recoil accumulated from firing, applied to the view and decayed.
    float recoilPitch = 0.0f;
    float recoilYaw = 0.0f;
    // Camera-relative eye position, for the renderer (D-13).
    glm::vec3 eyeOffset{0.0f, 1.62f, 0.0f};
    // Seconds until the next footstep sound.
    float footstepTimer = 0.0f;
    // The shot spread is widened while moving, which is what makes a shooter
    // reward standing still.
    float movementSpreadMultiplier = 1.0f;

    WeaponState& weapon()
    {
        return weapons[static_cast<std::size_t>(activeWeapon)];
    }
    const WeaponState& weapon() const
    {
        return weapons[static_cast<std::size_t>(activeWeapon)];
    }
};

// A pickup in the world.
struct PickupInstance {
    Entity entity;
    PickupDesc desc;
    glm::dvec3 position{0.0};
    bool available = true;
    float respawnRemaining = 0.0f;
};

// A registered trigger volume.
struct TriggerInstance {
    Entity entity;
    glm::vec3 halfExtents{1.0f};
    std::string tag;
    // Entities currently inside, so Enter/Exit fire exactly once.
    std::vector<Entity> occupants;
    std::function<void(Entity, TriggerEvent)> callback;
};

// An AI agent driven by a simple state machine (M5-08's stub).
enum class AiState : std::uint8_t { Idle = 0, Patrol, Chase, Attack, Dead, Count };

struct AiAgent {
    Entity entity;
    Team team = Team::Enemy;
    AiState state = AiState::Idle;
    // The patrol path, in world space.
    std::vector<glm::dvec3> patrolPath;
    std::size_t patrolIndex = 0;
    // The current target.
    Entity target;
    // How far the agent can see.
    float sightRange = 30.0f;
    float attackRange = 20.0f;
    // Seconds between shots.
    float attackCooldown = 0.0f;
    float attackInterval = 0.8f;
    // Seconds spent in the current state, for the state machine's timers.
    float stateTime = 0.0f;
    // Movement speed.
    float moveSpeed = 3.0f;
    // The agent's own weapon.
    WeaponState weapon;
    std::uint32_t rngState = 0x12345678u;
};

// The result of one gameplay step, for the HUD and for tests.
struct GameplayStepResult {
    std::uint32_t shotsFired = 0;
    std::uint32_t hits = 0;
    std::uint32_t kills = 0;
    std::uint32_t pickupsCollected = 0;
    std::uint32_t triggerEvents = 0;
    std::uint32_t aiShotsFired = 0;
};

struct GameModeConfig {
    // The player's starting position, feet on the ground.
    glm::dvec3 playerSpawn{0.0, 0.1, 0.0};
    float playerYaw = 0.0f;
    // The player's starting health and armour, and the maximum health a pickup
    // can heal up to. They are separate because a test or a game mode may start
    // the player damaged.
    float playerHealth = 100.0f;
    float playerMaxHealth = 100.0f;
    float playerArmor = 0.0f;
    float playerMaxArmor = 100.0f;
    // How many enemies must die for the game to be won. 0 disables the win
    // condition (a shooting range with no end).
    std::int32_t killTarget = 0;
    // The weapons the player starts with.
    bool giveRifle = true;
    bool giveShotgun = true;
    bool givePistol = true;
    // Footstep interval at walk speed, seconds.
    float footstepInterval = 0.45f;
};

// The game mode. A game module derives from it (D-11).
class GameMode
{
public:
    GameMode(Scene& scene, physics::PhysicsWorld& physics, const GameModeConfig& config = {});
    virtual ~GameMode();

    GameMode(const GameMode&) = delete;
    GameMode& operator=(const GameMode&) = delete;
    GameMode(GameMode&&) = delete;
    GameMode& operator=(GameMode&&) = delete;

    // --- Lifecycle --------------------------------------------------------
    // Spawns the player and builds physics bodies for the scene. Returns false
    // if the player could not be spawned.
    virtual bool start();
    // One fixed gameplay step. `input` may be null in a headless test.
    virtual void update(float deltaSeconds, const InputMapping* input);
    // Ends the session.
    virtual void stop();

    GameState state() const noexcept
    {
        return m_state;
    }
    void setState(GameState state);
    bool isPlaying() const noexcept
    {
        return m_state == GameState::Playing;
    }

    // --- Player -----------------------------------------------------------
    Pawn& player() noexcept
    {
        return m_pawn;
    }
    const Pawn& player() const noexcept
    {
        return m_pawn;
    }
    bool hasPlayer() const noexcept
    {
        return m_pawn.entity.isValid();
    }

    // --- Weapons ----------------------------------------------------------
    // Fires the player's active weapon along the aim direction. Returns the
    // shots' results.
    std::vector<ShotResult> playerFire();
    // Reloads the active weapon.
    bool playerReload();
    // Switches to a weapon by index. Returns false when the index is invalid.
    bool selectWeapon(std::int32_t index);
    // The aim direction from the player's yaw and pitch.
    glm::vec3 aimDirection() const;
    // The muzzle position, slightly forward of the eye.
    glm::dvec3 muzzlePosition() const;

    // --- Damage -----------------------------------------------------------
    // Applies damage to an entity, routing through the game mode so kills are
    // counted and the game-over condition is evaluated in one place.
    DamageResult applyDamageTo(Entity target, const DamageInfo& info);

    // --- Pickups ----------------------------------------------------------
    std::size_t addPickup(const PickupDesc& desc, const glm::dvec3& position);
    std::size_t pickupCount() const noexcept
    {
        return m_pickups.size();
    }
    const std::vector<PickupInstance>& pickups() const noexcept
    {
        return m_pickups;
    }

    // --- Triggers ---------------------------------------------------------
    std::size_t addTrigger(Entity entity, const glm::vec3& halfExtents, std::string tag,
                           std::function<void(Entity, TriggerEvent)> callback);
    std::size_t triggerCount() const noexcept
    {
        return m_triggers.size();
    }

    // --- AI ---------------------------------------------------------------
    // Registers an entity as an AI agent. The entity needs a HealthComponent
    // and a Transform.
    bool addAiAgent(Entity entity, Team team, const WeaponDesc& weapon);
    std::size_t aiAgentCount() const noexcept
    {
        return m_agents.size();
    }
    const std::vector<AiAgent>& aiAgents() const noexcept
    {
        return m_agents;
    }

    // --- Scoring ----------------------------------------------------------
    std::int32_t score() const noexcept
    {
        return m_score;
    }
    std::int32_t kills() const noexcept
    {
        return m_kills;
    }
    std::int32_t deaths() const noexcept
    {
        return m_deaths;
    }
    void addScore(std::int32_t amount);

    // --- Diagnostics ------------------------------------------------------
    const GameplayStepResult& lastStep() const noexcept
    {
        return m_lastStep;
    }
    // Footstep events fired this step, for the audio layer to play.
    const std::vector<glm::dvec3>& footsteps() const noexcept
    {
        return m_footsteps;
    }
    // Weapon fire events this step, for audio and effects.
    using FireEvent = AiFireEvent;
    const std::vector<FireEvent>& fireEvents() const noexcept
    {
        return m_fireEvents;
    }

protected:
    // Hooks a game module overrides. The base implementations do the obvious
    // thing, so a subclass only overrides what it changes.
    virtual void onPlayerSpawned();
    virtual void onEntityKilled(Entity victim, Entity killer, const DamageInfo& info);
    virtual void onPickupCollected(Entity collector, const PickupInstance& pickup);
    virtual void onPlayerDied();
    // Called at the end of update() so a module can add its own rules.
    virtual void onUpdate(float deltaSeconds);

    Scene& m_scene;
    physics::PhysicsWorld& m_physics;
    GameModeConfig m_config;
    GameState m_state = GameState::Loading;
    Pawn m_pawn;
    std::vector<PickupInstance> m_pickups;
    std::vector<TriggerInstance> m_triggers;
    std::vector<AiAgent> m_agents;
    std::int32_t m_score = 0;
    std::int32_t m_kills = 0;
    std::int32_t m_deaths = 0;
    GameplayStepResult m_lastStep;
    std::vector<glm::dvec3> m_footsteps;
    std::vector<FireEvent> m_fireEvents;
    std::uint32_t m_rngState = 0xC0FFEEu;
    // The shot resolver, bound to the scene and the physics world.
    ShotResolver m_resolver;

private:
    // Moves the player entity's Transform to the character controller, which
    // is what AI sight, AI aim and hitbox resolution read.
    void syncPlayerTransform();
    void updatePlayer(float deltaSeconds, const InputMapping* input);
    void updatePickups(float deltaSeconds);
    void updateTriggers();
    void updateAi(float deltaSeconds);
    void updateFootsteps(float deltaSeconds);
    void spawnPlayer();
    void checkWinCondition();
};

} // namespace ge::gameplay
