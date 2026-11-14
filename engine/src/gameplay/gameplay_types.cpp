// engine/src/gameplay/gameplay_types.cpp
// Shared gameplay vocabulary (M5-08).
#include "gameplay/gameplay_types.h"

namespace ge::gameplay
{

bool areHostile(Team a, Team b) noexcept
{
    // Neutral never fights and is never a target.
    if (a == Team::None || b == Team::None) {
        return false;
    }
    return a != b;
}

std::vector<Hitbox> makeHumanoidHitboxes()
{
    // A 1.8 m character: head at the top, torso in the middle, legs at the
    // bottom. The offsets are from the entity's feet position.
    std::vector<Hitbox> hitboxes;

    Hitbox head;
    head.name = "head";
    head.offset = glm::vec3(0.0f, 1.65f, 0.0f);
    head.radius = 0.16f;
    head.halfHeight = 0.10f;
    head.capsule = true;
    head.damageMultiplier = 2.5f;
    hitboxes.push_back(head);

    Hitbox torso;
    torso.name = "torso";
    torso.offset = glm::vec3(0.0f, 1.15f, 0.0f);
    torso.radius = 0.28f;
    torso.halfHeight = 0.30f;
    torso.capsule = true;
    torso.damageMultiplier = 1.0f;
    hitboxes.push_back(torso);

    Hitbox legs;
    legs.name = "legs";
    legs.offset = glm::vec3(0.0f, 0.45f, 0.0f);
    legs.radius = 0.25f;
    legs.halfHeight = 0.35f;
    legs.capsule = true;
    legs.damageMultiplier = 0.75f;
    hitboxes.push_back(legs);

    return hitboxes;
}

const char* gameStateName(GameState state) noexcept
{
    switch (state) {
    case GameState::Loading:
        return "Loading";
    case GameState::Playing:
        return "Playing";
    case GameState::Paused:
        return "Paused";
    case GameState::GameOver:
        return "GameOver";
    case GameState::Victory:
        return "Victory";
    case GameState::Count:
    default:
        return "Unknown";
    }
}

const char* teamName(Team team) noexcept
{
    switch (team) {
    case Team::None:
        return "None";
    case Team::Player:
        return "Player";
    case Team::Enemy:
        return "Enemy";
    case Team::Count:
    default:
        return "Unknown";
    }
}

const char* pickupKindName(PickupKind kind) noexcept
{
    switch (kind) {
    case PickupKind::Health:
        return "Health";
    case PickupKind::Armor:
        return "Armor";
    case PickupKind::Ammo:
        return "Ammo";
    case PickupKind::Weapon:
        return "Weapon";
    case PickupKind::Count:
    default:
        return "Unknown";
    }
}

} // namespace ge::gameplay
