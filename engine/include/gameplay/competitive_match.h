// engine/include/gameplay/competitive_match.h
// Capstone A: the authoritative 5v5 round-based match (M6-05, M6-08).
//
// The match owns a Jolt world holding only the static map, one scratch
// CharacterController used to step every pawn (state lives in PawnState, not
// in the controller), the M5 health/armour resolution, the economy, the bomb
// objective, lag-compensated hit registration and the server bots.
//
// Determinism: the whole authoritative state is the plain-data MatchState.
// Given the same map, configuration, roster and the same commands applied in
// the same order, two matches reach bit-identical states (stateHash), which
// is what demo playback and the netcode regression tests check.
#pragma once

#include "gameplay/fps_bot.h"
#include "gameplay/fps_map.h"
#include "gameplay/fps_pawn.h"
#include "gameplay/health.h"
#include "gameplay/humanoid.h"
#include "net/lag_compensation.h"
#include "net/protocol.h"

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <string_view>
#include <vector>

namespace ge::physics
{
class PhysicsWorld;
class CharacterController;
} // namespace ge::physics

namespace ge::gameplay
{

enum class MatchPhase : std::uint32_t { Warmup = 0, Buy, Live, Planted, RoundEnd, Finished };
const char* matchPhaseName(MatchPhase phase) noexcept;

enum class RoundEndReason : std::uint8_t { None = 0, Elimination, Time, Detonation, Defuse };

inline constexpr std::uint8_t kAttackers = 1;
inline constexpr std::uint8_t kDefenders = 2;
inline constexpr std::size_t kMaxPlayers = 10;

struct MatchConfig {
    unsigned tickRate = 64;
    unsigned roundsToWin = 5;
    unsigned buyTicks = 64 * 6;
    unsigned buyWindowTicks = 64 * 10; // buying stays open this long into Live
    unsigned roundTicks = 64 * 105;
    unsigned bombTicks = 64 * 40;
    unsigned roundEndTicks = 64 * 5;
    unsigned plantTicks = 64 * 3;
    unsigned defuseTicks = 64 * 5;
    std::int32_t startMoney = 800;
    std::int32_t winReward = 3250;
    std::int32_t objectiveWinReward = 3500;
    std::int32_t lossReward = 1400;
    std::int32_t lossBonus = 500;
    std::int32_t plantReward = 300;
    double rewindSeconds = 0.2;

    // Competitive timings expressed in ticks at `tickRate`.
    static MatchConfig standard(unsigned tickRate);
    bool valid() const noexcept;
};

struct FpsPlayer {
    std::uint32_t id = 0;
    std::uint8_t team = 0;
    bool bot = false;
    PawnState pawn;
    HealthComponent health; // M5 health and armour; dead mirrors !pawn.alive
    std::int32_t money = 0;
    std::int32_t kills = 0;
    std::int32_t deaths = 0;
    // Incremented whenever the server overrides the pawn outside the command
    // stream (spawn, death, buy, freeze change). A client mismatch with an
    // unchanged epoch is a prediction error; with a changed one it is expected.
    std::uint32_t epoch = 0;
    std::uint32_t lastSequence = 0;
    std::uint32_t spawnSlot = 0;
};

struct BombState {
    bool planted = false;
    bool defused = false;
    glm::vec3 position{0.0f};
    std::uint32_t plantTick = 0;
    std::uint32_t actor = 0;    // the player planting or defusing
    std::uint32_t progress = 0; // commands held so far
    glm::vec3 actorStart{0.0f};
    std::uint32_t actorTick = 0; // the last tick the actor made progress
};

struct MatchEvent {
    enum class Kind : std::uint8_t { Kill, Hit, Plant, Defuse, Detonate, RoundEnd, MatchEnd, Buy };
    Kind kind = Kind::Kill;
    std::uint32_t tick = 0;
    std::uint32_t a = 0;     // killer / attacker / planter / winner team / buyer
    std::uint32_t b = 0;     // victim
    std::int32_t value = 0;  // weapon id / damage / item
    std::uint8_t detail = 0; // headshot / region / reason
};

struct MatchState {
    std::uint32_t tick = 0;
    std::uint32_t round = 0;
    std::uint32_t phaseTick = 0;
    MatchPhase phase = MatchPhase::Warmup;
    std::array<std::uint32_t, 3> score{};
    std::array<std::uint32_t, 3> lossStreak{};
    std::uint8_t lastWinner = 0;
    RoundEndReason lastReason = RoundEndReason::None;
    BombState bomb;
    std::map<std::uint32_t, FpsPlayer> players;
};

// Everything applied in one tick, in order: what a demo records and what
// playback re-applies. Bots contribute through collectBotInputs, so playback
// never runs a bot brain.
struct TickInputs {
    std::vector<std::pair<std::uint32_t, std::string>> purchases;
    std::vector<std::pair<std::uint32_t, net::InputCommand>> commands;
    // Players whose command stream the server overrode this tick (a lost
    // command it skipped): their epoch is bumped first.
    std::vector<std::uint32_t> overrides;
};

// A full rewindable checkpoint: the state plus the hitbox history a shot in
// the next few ticks would rewind into.
struct MatchCheckpoint {
    MatchState state;
    net::LagCompensationHistory history{64};
};

class CompetitiveMatch
{
public:
    CompetitiveMatch(std::shared_ptr<const MapData> map, MatchConfig config);
    ~CompetitiveMatch();
    CompetitiveMatch(const CompetitiveMatch&) = delete;
    CompetitiveMatch& operator=(const CompetitiveMatch&) = delete;
    CompetitiveMatch(CompetitiveMatch&&) = delete;
    CompetitiveMatch& operator=(CompetitiveMatch&&) = delete;

    // --- Roster ---------------------------------------------------------
    // Team 0 auto-balances. A player joining mid-round waits dead until the
    // next round. Returns false when full, a duplicate, or the match is over.
    bool join(std::uint32_t id, bool bot, std::uint8_t team = 0);
    void leave(std::uint32_t id);
    // Adds bots with the lowest free ids until the match has kMaxPlayers.
    void fillBots();
    // Leaves warmup: round 1's buy time starts now.
    void start();

    // --- Simulation -----------------------------------------------------
    // Applies one command for `id`: movement, weapons, lag-compensated
    // shots and objective interaction. Commands for a dead or unknown player
    // only update its look direction.
    void applyCommand(std::uint32_t id, const net::InputCommand& command);
    // Ends the tick: round rules, then the hitbox history for the new tick.
    void step();
    // A purchase between ticks. Returns false when not allowed.
    bool buy(std::uint32_t id, std::string_view item);
    // One whole tick: purchases, then commands (stable by player id, each
    // player's in sequence order), then step().
    void applyTick(const TickInputs& inputs);
    // The bots' purchases (at the start of buy time) and commands for this
    // tick, from state at the start of the tick.
    TickInputs collectBotInputs();
    // The server bot's command for this tick (perception is line-of-sight
    // limited, like a player's).
    net::InputCommand botCommand(std::uint32_t id);
    // The server bot's purchases for this round.
    std::vector<std::string> botPurchases(std::uint32_t id);
    // Records that the server overrode a player's command stream (skipped a
    // command it never received): bumps the epoch so the client treats the
    // resulting correction as expected.
    void overridePawn(std::uint32_t id);

    // --- Queries --------------------------------------------------------
    const MatchState& state() const noexcept
    {
        return m_state;
    }
    MatchPhase phase() const noexcept
    {
        return m_state.phase;
    }
    std::uint32_t tick() const noexcept
    {
        return m_state.tick;
    }
    const MatchConfig& config() const noexcept
    {
        return m_config;
    }
    const MapData& map() const noexcept
    {
        return *m_map;
    }
    const std::shared_ptr<const MapData>& mapPtr() const noexcept
    {
        return m_map;
    }
    const physics::PhysicsWorld& world() const noexcept
    {
        return *m_world;
    }
    const FpsPlayer* player(std::uint32_t id) const;
    bool isBot(std::uint32_t id) const;
    // Replication relevance: is `target` potentially visible to `viewer`?
    // Teammates always are; enemies need line of sight from the viewer's eye
    // (or, for a dead viewer, from any living teammate's) to part of the
    // target's body now or a tenth of a second ahead.
    bool canSee(std::uint32_t viewer, std::uint32_t target) const;
    HumanoidPose pose(const FpsPlayer& player) const;
    BotPerception perceive(std::uint32_t id) const;
    std::uint64_t stateHash() const;
    const net::LagCompensationHistory& history() const noexcept
    {
        return m_history;
    }

    // Events since the last take (kills, hits, plant, round ends...).
    std::vector<MatchEvent> takeEvents();

    // --- Checkpoints ----------------------------------------------------
    MatchCheckpoint checkpoint() const;
    void restore(const MatchCheckpoint& checkpoint);

private:
    void startRound();
    void endRound(std::uint8_t winner, RoundEndReason reason);
    void resolveShot(FpsPlayer& shooter, const PawnShot& shot, double viewTick);
    void objective(FpsPlayer& player, const net::InputCommand& command);
    void kill(FpsPlayer& victim, FpsPlayer* killer, WeaponId weapon, bool headshot);
    void recordHistory();
    void setFrozen(bool frozen);
    bool visibleFrom(const glm::vec3& eye, const FpsPlayer& target) const;
    bool seenBy(const FpsPlayer& observer, const FpsPlayer& target) const;
    std::uint32_t aliveCount(std::uint8_t team) const;

    std::shared_ptr<const MapData> m_map;
    MatchConfig m_config;
    std::unique_ptr<physics::PhysicsWorld> m_world;
    std::unique_ptr<physics::CharacterController> m_controller;
    MatchState m_state;
    net::LagCompensationHistory m_history;
    std::map<std::uint32_t, BotBrain> m_bots;
    std::vector<MatchEvent> m_events;
    mutable std::map<std::uint64_t, bool> m_visibility; // (observer << 32 | target), this tick
    mutable std::uint32_t m_visibilityTick = 0xFFFFFFFFu;
};

} // namespace ge::gameplay
