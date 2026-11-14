// engine/include/gameplay/fps_bot.h
// Capstone A bots (M6-08, M6-09).
//
// A bot sees only what a player would: its own pawn, the enemies its line of
// sight reaches, and the public match state. The same brain fills empty slots
// on the dedicated server and drives the scripted network clients used by the
// soak and load tests, so a "ten clients finish a match" run exercises real
// players' input paths, not a server-side shortcut.
#pragma once

#include "gameplay/fps_map.h"
#include "gameplay/fps_pawn.h"
#include "net/protocol.h"

#include <cstdint>
#include <string>
#include <vector>

namespace ge::physics
{
class PhysicsWorld;
}

namespace ge::gameplay
{

enum class MatchPhase : std::uint32_t;

struct BotPerception {
    std::uint32_t tick = 0;
    unsigned tickRate = 64;
    MatchPhase phase{};
    std::uint8_t team = 0;
    bool alive = false;
    glm::vec3 feet{0.0f};
    glm::vec3 eye{0.0f};
    float yaw = 0.0f;
    float pitch = 0.0f;
    WeaponId weapon = WeaponId::None;
    bool hasPrimary = false;
    std::int32_t ammo = 0;
    bool reloading = false;
    std::int32_t money = 0;
    bool planted = false;
    glm::vec3 bomb{0.0f};
    struct Enemy {
        std::uint32_t id = 0;
        glm::vec3 head{0.0f};
        glm::vec3 chest{0.0f};
    };
    std::vector<Enemy> enemies; // visible only
};

class BotBrain
{
public:
    explicit BotBrain(std::uint32_t seed = 1);

    // One command per tick. `sequence` is stamped into the command.
    net::InputCommand think(const BotPerception& p, const MapData& map,
                            const physics::PhysicsWorld& world, std::uint32_t sequence);
    // What to buy at the start of a round, in order ("rifle", "armor"...).
    std::vector<std::string> wantBuy(const BotPerception& p, bool hasArmor) const;
    // Forget the route (a new round, a respawn).
    void reset();

private:
    std::uint32_t random();
    void plan(const BotPerception& p, const MapData& map, const physics::PhysicsWorld& world);

    std::uint32_t m_rng;
    std::vector<std::uint16_t> m_path;
    std::size_t m_pathIndex = 0;
    int m_goal = -1;
    std::uint32_t m_target = 0;
    float m_reaction = 0.0f;    // seconds until the bot reacts to a new target
    glm::vec2 m_aimError{0.0f}; // radians, decays while tracking
    float m_stuckTimer = 0.0f;
    glm::vec3 m_lastFeet{0.0f};
    std::uint32_t m_holdTicks = 0; // a defender's hold position timer
    bool m_tap = false;
    bool m_sawPlant = false;
    // Each bot walks its route offset sideways by this much (metres), so bots
    // sharing a route do not walk inside one another (players do not collide).
    float m_laneOffset = 0.0f;
    std::uint32_t m_lastPlanTick = 0;
};

} // namespace ge::gameplay
