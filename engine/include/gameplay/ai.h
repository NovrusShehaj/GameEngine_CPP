// engine/include/gameplay/ai.h
// AI stub driven by simple state machines (M5-08).
//
// This is deliberately not a behaviour tree or a navmesh agent: M7-08 replaces
// it with Recast/Detour and real behaviour trees. What it must do now is make a
// shooting-range target that moves, notices the player, shoots back and can be
// killed, with a state machine a designer can read.
//
// States: Idle -> Patrol -> Chase -> Attack, and Dead.
//  - Idle: stands still until the player is within sight.
//  - Patrol: walks its path until it sees the player.
//  - Chase: moves toward the player until within attack range.
//  - Attack: faces the player and fires on an interval.
//  - Dead: does nothing.
#pragma once

#include "core/Scene.h"
#include "gameplay/gameplay_types.h"
#include "gameplay/weapons.h"
#include "physics/physics_world.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace ge::gameplay
{

// The AI agent struct lives in game_mode.h; forward-declared here so this
// header does not depend on it.
struct AiAgent;

// A weapon-fire event, for the audio and effects layers. Defined here rather
// than in game_mode.h so the AI can produce one without including the whole
// game mode.
struct AiFireEvent {
    glm::dvec3 origin{0.0};
    glm::vec3 direction{0.0f, 0.0f, 1.0f};
    std::string weaponName;
    bool playerFired = false;
};

// Applies one hit's damage. A game mode passes its own damage routing so that
// kills by AI count and a player killed by an AI dies like any other death.
using AiDamageFn = std::function<DamageResult(Entity target, const DamageInfo& info)>;

// One AI agent's step. `playerEntity` is the target to hunt; `fireEvents` is
// appended to when the agent shoots. Hits go through `applyDamage`, or straight
// to damageEntity() with no death handling when it is empty.
void updateAiAgent(AiAgent& agent, Scene& scene, physics::PhysicsWorld& physics,
                   Entity playerEntity, const ShotResolver& resolver, float deltaSeconds,
                   std::uint32_t& rngState, std::uint32_t& outShotsFired,
                   std::vector<AiFireEvent>& fireEvents, const AiDamageFn& applyDamage);
// The same step with hits applied straight through damageEntity(). An overload
// rather than a default argument, so the function keeps its exported symbol.
void updateAiAgent(AiAgent& agent, Scene& scene, physics::PhysicsWorld& physics,
                   Entity playerEntity, const ShotResolver& resolver, float deltaSeconds,
                   std::uint32_t& rngState, std::uint32_t& outShotsFired,
                   std::vector<AiFireEvent>& fireEvents);

// True when `agent` can see `target` (a ray from the agent's eye to the target's
// chest is unobstructed).
bool aiCanSee(const AiAgent& agent, Scene& scene, physics::PhysicsWorld& physics, Entity target);

// The direction from an agent's eye to a target's chest.
glm::vec3 aiAimDirection(const AiAgent& agent, Scene& scene, Entity target);

} // namespace ge::gameplay
