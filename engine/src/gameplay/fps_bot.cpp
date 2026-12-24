// engine/src/gameplay/fps_bot.cpp
// Capstone A bots: waypoint navigation, reaction-limited aim, objective play.
#include "gameplay/fps_bot.h"

#include "gameplay/competitive_match.h"
#include "physics/physics_world.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace ge::gameplay
{
namespace
{

constexpr float kPi = std::numbers::pi_v<float>;

float wrapAngle(float a)
{
    while (a > kPi) {
        a -= 2.0f * kPi;
    }
    while (a < -kPi) {
        a += 2.0f * kPi;
    }
    return a;
}

float turnToward(float current, float target, float maxStep)
{
    const float delta = wrapAngle(target - current);
    return current + std::clamp(delta, -maxStep, maxStep);
}

float yawTo(const glm::vec3& from, const glm::vec3& to)
{
    const glm::vec3 d = to - from;
    return std::atan2(-d.x, -d.z);
}

float pitchTo(const glm::vec3& from, const glm::vec3& to)
{
    const glm::vec3 d = to - from;
    return std::atan2(d.y, std::sqrt(d.x * d.x + d.z * d.z));
}

} // namespace

BotBrain::BotBrain(std::uint32_t seed) : m_rng(seed != 0 ? seed : 1)
{
    m_laneOffset = (static_cast<float>(random() % 1001u) / 1000.0f - 0.5f) * 1.0f; // +-0.5 m
}

std::uint32_t BotBrain::random()
{
    m_rng ^= m_rng << 13u;
    m_rng ^= m_rng >> 17u;
    m_rng ^= m_rng << 5u;
    return m_rng;
}

void BotBrain::reset()
{
    m_path.clear();
    m_pathIndex = 0;
    m_goal = -1;
    m_target = 0;
    m_reaction = 0.0f;
    m_aimError = glm::vec2(0.0f);
    m_stuckTimer = 0.0f;
    m_holdTicks = 0;
    m_sawPlant = false;
}

std::vector<std::string> BotBrain::wantBuy(const BotPerception& p, bool hasArmor) const
{
    std::vector<std::string> out;
    std::int32_t money = p.money;
    if (!p.hasPrimary) {
        if (money >= fpsWeapon(WeaponId::Rifle).price) {
            out.emplace_back("rifle");
            money -= fpsWeapon(WeaponId::Rifle).price;
        } else if (money >= fpsWeapon(WeaponId::Smg).price + kArmorPrice) {
            out.emplace_back("smg");
            money -= fpsWeapon(WeaponId::Smg).price;
        }
    }
    if (!hasArmor && money >= kArmorPrice) {
        out.emplace_back("armor");
    }
    return out;
}

void BotBrain::plan(const BotPerception& p, const MapData& map, const physics::PhysicsWorld& world)
{
    int goal = -1;
    if (p.planted) {
        goal = nearestWaypoint(map, p.bomb, &world);
    } else if (p.team == kAttackers) {
        goal = nearestWaypoint(map, map.siteCenter, &world);
    } else {
        // Defenders hold a waypoint near the site, chosen per bot.
        std::vector<int> holds;
        for (std::size_t i = 0; i < map.waypoints.size(); ++i) {
            if (glm::distance(map.waypoints[i].feet, map.siteCenter) < 14.0f) {
                holds.push_back(static_cast<int>(i));
            }
        }
        if (!holds.empty()) {
            if (m_goal >= 0 && std::find(holds.begin(), holds.end(), m_goal) != holds.end()) {
                goal = m_goal;
            } else {
                goal = holds[random() % holds.size()];
            }
        }
    }
    const int start = nearestWaypoint(map, p.feet, &world);
    m_goal = goal;
    m_path.clear();
    m_pathIndex = 0;
    if (start >= 0 && goal >= 0) {
        m_path = findPath(map, static_cast<std::uint16_t>(start), static_cast<std::uint16_t>(goal));
    }
    m_lastPlanTick = p.tick;
}

net::InputCommand BotBrain::think(const BotPerception& p, const MapData& map,
                                  const physics::PhysicsWorld& world, std::uint32_t sequence)
{
    net::InputCommand c;
    c.sequence = sequence;
    c.viewTick = p.tick;
    c.yaw = net::yawUnits(p.yaw);
    c.pitch = net::pitchUnits(p.pitch);
    if (!p.alive) {
        m_target = 0;
        return c;
    }
    const float dt = 1.0f / static_cast<float>(std::max(p.tickRate, 1u));
    const bool combat = p.phase == MatchPhase::Live || p.phase == MatchPhase::Planted ||
                        p.phase == MatchPhase::RoundEnd;

    // --- Target -----------------------------------------------------------
    const BotPerception::Enemy* target = nullptr;
    float best = 1.0e9f;
    for (const auto& e : p.enemies) {
        float d = glm::distance(p.eye, e.chest);
        if (e.id == m_target) {
            d *= 0.7f; // stickiness: keep tracking the current target
        }
        if (d < best) {
            best = d;
            target = &e;
        }
    }
    if (target != nullptr && target->id != m_target) {
        m_target = target->id;
        m_reaction = 0.20f + static_cast<float>(random() % 1000u) * 0.00025f;
        m_aimError = glm::vec2((static_cast<float>(random() % 2001u) - 1000.0f) * 0.00012f,
                               (static_cast<float>(random() % 2001u) - 1000.0f) * 0.00006f);
    }
    if (target == nullptr) {
        m_target = 0;
    }

    float yaw = p.yaw;
    float pitch = p.pitch;
    bool shoot = false;
    glm::vec3 moveTo = p.feet;
    bool moving = false;
    bool use = false;

    if (target != nullptr && combat) {
        const glm::vec3 aimPoint = (m_target % 3u == 0u) ? target->head : target->chest;
        const float wantYaw = yawTo(p.eye, aimPoint) + m_aimError.x;
        const float wantPitch = pitchTo(p.eye, aimPoint) + m_aimError.y;
        m_aimError *= 0.94f;
        yaw = turnToward(p.yaw, wantYaw, 9.0f * dt);
        pitch = turnToward(p.pitch, wantPitch, 6.0f * dt);
        m_reaction -= dt;
        const float distance = glm::distance(p.eye, aimPoint);
        const float tolerance = 0.012f + 0.35f / std::max(distance, 1.0f);
        shoot = m_reaction <= 0.0f && std::abs(wrapAngle(wantYaw - yaw)) < tolerance &&
                std::abs(wantPitch - pitch) < tolerance * 1.5f;
    } else if (combat || p.phase == MatchPhase::Buy) {
        const bool atSite = p.team == kAttackers && !p.planted && map.inSite(p.feet);
        const bool atBomb =
            p.team == kDefenders && p.planted && glm::distance(p.feet, p.bomb) < 1.2f;
        if ((p.phase == MatchPhase::Live && atSite) || (p.phase == MatchPhase::Planted && atBomb)) {
            use = true;
        } else if (p.phase != MatchPhase::Buy) {
            // A plant changes every bot's goal once; replan then, not by
            // re-searching the bomb's nearest waypoint every tick.
            const bool plantNews = p.planted && !m_sawPlant;
            m_sawPlant = p.planted;
            const bool replan = m_path.empty() || m_pathIndex >= m_path.size() ||
                                p.tick - m_lastPlanTick > p.tickRate * 3u || plantNews;
            if (replan) {
                plan(p, map, world);
            }
            if (m_pathIndex < m_path.size()) {
                const glm::vec3 node = map.waypoints[m_path[m_pathIndex]].feet;
                if (glm::distance(glm::vec2(node.x, node.z), glm::vec2(p.feet.x, p.feet.z)) <
                    0.9f) {
                    ++m_pathIndex;
                }
                if (m_pathIndex < m_path.size()) {
                    moveTo = map.waypoints[m_path[m_pathIndex]].feet;
                    // Walk a personal lane beside the route, tapering to the
                    // node itself so corners and doorways still line up.
                    const glm::vec2 seg(moveTo.x - p.feet.x, moveTo.z - p.feet.z);
                    const float segLength = glm::length(seg);
                    if (segLength > 1.5f) {
                        const glm::vec2 side = glm::vec2(-seg.y, seg.x) / segLength;
                        const float taper = std::min(1.0f, (segLength - 1.5f) / 3.0f);
                        moveTo += glm::vec3(side.x, 0.0f, side.y) * (m_laneOffset * taper);
                    }
                    moving = true;
                } else if (p.team == kAttackers && !p.planted) {
                    moveTo = map.siteCenter; // walk the last stretch into the site
                    moving = true;
                } else if (p.planted && p.team == kDefenders) {
                    moveTo = p.bomb;
                    moving = true;
                }
            }
            if (moving) {
                yaw = turnToward(p.yaw, yawTo(p.feet, moveTo), 6.0f * dt);
                pitch = turnToward(p.pitch, 0.0f, 3.0f * dt);
            }
        }
    }

    // --- Movement ---------------------------------------------------------
    if (moving && !shoot) {
        const glm::vec3 d = moveTo - p.feet;
        const glm::vec2 flat(d.x, d.z);
        const float len = glm::length(flat);
        if (len > 1.0e-3f) {
            const glm::vec2 dir = flat / len;
            const glm::vec2 fwd(-std::sin(yaw), -std::cos(yaw));
            const glm::vec2 right(std::cos(yaw), -std::sin(yaw));
            c.forward =
                static_cast<std::int8_t>(std::clamp(glm::dot(dir, fwd), -1.0f, 1.0f) * 127.0f);
            c.side =
                static_cast<std::int8_t>(std::clamp(glm::dot(dir, right), -1.0f, 1.0f) * 127.0f);
        }
        // Stuck: no progress for a second and a half means jump, then replan.
        if (glm::distance(p.feet, m_lastFeet) < 0.02f) {
            m_stuckTimer += dt;
        } else {
            m_stuckTimer = 0.0f;
        }
        if (m_stuckTimer > 1.0f) {
            c.buttons |= net::button::jump;
        }
        if (m_stuckTimer > 1.5f) {
            m_path.clear();
            m_stuckTimer = 0.0f;
        }
    } else {
        m_stuckTimer = 0.0f;
    }
    m_lastFeet = p.feet;

    // --- Weapons ----------------------------------------------------------
    if (p.hasPrimary && p.weapon != WeaponId::None && !fpsWeapon(p.weapon).primary) {
        c.buttons |= net::button::primary;
    }
    if (shoot && p.ammo > 0) {
        const bool automatic = fpsWeapon(p.weapon).desc.fireMode == FireMode::Auto;
        m_tap = !m_tap;
        if (automatic || m_tap) {
            c.buttons |= net::button::fire;
        }
    } else if (p.ammo == 0 && !p.reloading) {
        c.buttons |= net::button::reload;
    }
    if (use) {
        c.buttons |= net::button::use;
    }
    c.yaw = net::yawUnits(yaw);
    c.pitch = net::pitchUnits(pitch);
    return c;
}

} // namespace ge::gameplay
