// engine/include/net/fps_replication.h
// The Capstone A replication schema and its binding to the match (M6-03).
//
// Five reflected components, each with an audience:
//   NetPawn   (everyone, line-of-sight gated) what a remote player renders
//   NetVitals (team)                          health, armour and money
//   NetOwner  (owner)                         the exact PawnState, for prediction
//   NetScore  (everyone, always relevant)     the scoreboard row
//   NetMatch  (everyone, always relevant)     round, phase, score, bomb
#pragma once

#include "gameplay/competitive_match.h"
#include "net/replication.h"

#include <optional>

namespace ge::net
{

struct NetPawn {
    glm::vec3 feet{0.0f};
    float yaw = 0.0f;
    float pitch = 0.0f;
    float speed = 0.0f;  // speedFraction
    float crouch = 0.0f; // crouchAmount
    float phase = 0.0f;  // locomotion phase
    std::int32_t weapon = 0;
    std::int32_t shots = 0; // fired since spawn (wraps at 2^31): drives remote effects
    bool alive = false;
};

struct NetVitals {
    std::int32_t health = 0;
    std::int32_t armor = 0;
    std::int32_t money = 0;
};

// The full PawnState, field for field, as raw bits.
struct NetOwner {
    glm::vec3 position{0.0f};
    glm::vec3 velocity{0.0f};
    glm::vec3 joltVelocity{0.0f};
    float verticalVelocity = 0.0f;
    float timeSinceGrounded = 0.0f;
    float jumpBuffer = 0.0f;
    float currentHeight = 0.0f;
    float eyeHeight = 0.0f;
    float motionYaw = 0.0f;
    bool onGround = false;
    bool onSteepSlope = false;
    bool crouching = false;
    bool jumping = false;
    bool sprinting = false;
    bool jumpHeld = false;
    float yaw = 0.0f;
    float pitch = 0.0f;
    float aimPunch = 0.0f;
    float animPhase = 0.0f;
    std::int32_t weapon0 = 0, magazine0 = 0, reserve0 = 0, burst0 = 0;
    float cooldown0 = 0.0f, reload0 = 0.0f, burstTimer0 = 0.0f;
    bool reloading0 = false, buffered0 = false;
    std::int32_t weapon1 = 0, magazine1 = 0, reserve1 = 0, burst1 = 0;
    float cooldown1 = 0.0f, reload1 = 0.0f, burstTimer1 = 0.0f;
    bool reloading1 = false, buffered1 = false;
    std::int32_t activeSlot = 1;
    std::int32_t lastButtons = 0;
    std::uint32_t shots = 0;
    std::uint32_t rng = 1;
    bool alive = false;
    bool frozen = false;
    std::uint32_t epoch = 0;
};

struct NetScore {
    std::int32_t team = 0;
    std::int32_t kills = 0;
    std::int32_t deaths = 0;
    bool alive = false;
    bool bot = false;
};

struct NetMatch {
    std::int32_t round = 0;
    std::int32_t phase = 0;
    std::int32_t phaseTicks = 0;
    std::int32_t attackers = 0;
    std::int32_t defenders = 0;
    std::int32_t lastWinner = 0;
    std::int32_t lastReason = 0;
    bool planted = false;
    bool defused = false;
    glm::vec3 bomb{0.0f};
    std::int32_t bombTicks = 0;
    std::int32_t progress = 0;
    std::int32_t actor = 0;
};

enum FpsComponent : std::size_t { kNetPawn = 0, kNetVitals, kNetOwner, kNetScore, kNetMatch };
inline constexpr std::uint32_t kScoreEntityBase = 1000;
inline constexpr std::uint32_t kMatchEntityId = 4000;

const ReplicationSchema& fpsReplicationSchema();

// The whole authoritative world as one snapshot (before per-viewer filtering).
WorldSnapshot captureMatch(const gameplay::CompetitiveMatch& match);

// Per-viewer world: relevance (line of sight) and audiences applied.
WorldSnapshot viewerSnapshot(const gameplay::CompetitiveMatch& match, const WorldSnapshot& world,
                             std::uint32_t viewer, bool spectator);

// Scheduling priority of an entity for `viewer`.
float fpsPriority(const gameplay::CompetitiveMatch& match, std::uint32_t viewer,
                  const NetEntity& entity);

// Decoding helpers for clients.
std::optional<NetPawn> netPawn(const NetEntity& entity);
std::optional<NetVitals> netVitals(const NetEntity& entity);
std::optional<NetOwner> netOwner(const NetEntity& entity);
std::optional<NetScore> netScore(const NetEntity& entity);
std::optional<NetMatch> netMatch(const WorldSnapshot& world);

NetOwner toNetOwner(const gameplay::PawnState& pawn, std::uint32_t epoch);
gameplay::PawnState fromNetOwner(const NetOwner& owner);

// Hash of a decoded world (the convergence check: the client's last world
// against what the server recorded as sent).
std::uint64_t worldHash(const WorldSnapshot& world);

// Interpolates remote pawns: positions linearly, angles the short way round,
// the locomotion phase forwards with wrap.
NetPawn lerpPawn(const NetPawn& a, const NetPawn& b, float t);

// A remote pawn's pose input for the humanoid rig.
gameplay::HumanoidPoseInput poseInput(const NetPawn& pawn);

} // namespace ge::net
