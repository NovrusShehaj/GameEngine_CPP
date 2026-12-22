// engine/src/gameplay/competitive_match.cpp
// Capstone A: the authoritative 5v5 match (M6-05, M6-08).
#include "gameplay/competitive_match.h"

#include "physics/character_controller.h"
#include "physics/physics_world.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <stdexcept>

namespace ge::gameplay
{
namespace
{

Team healthTeam(std::uint8_t team)
{
    return team == kAttackers ? Team::Player : team == kDefenders ? Team::Enemy : Team::None;
}

struct Hash {
    std::uint64_t h = 1469598103934665603ULL;
    void byte(std::uint8_t b)
    {
        h ^= b;
        h *= 1099511628211ULL;
    }
    void u32(std::uint32_t v)
    {
        for (unsigned i = 0; i < 4; ++i) {
            byte(static_cast<std::uint8_t>(v >> (i * 8)));
        }
    }
    void i32(std::int32_t v)
    {
        u32(static_cast<std::uint32_t>(v));
    }
    void f(float v)
    {
        u32(std::bit_cast<std::uint32_t>(v));
    }
    void v3(const glm::vec3& v)
    {
        f(v.x);
        f(v.y);
        f(v.z);
    }
    void b(bool v)
    {
        byte(v ? 1 : 0);
    }
    void weapon(const WeaponSlot& s)
    {
        byte(static_cast<std::uint8_t>(s.id));
        i32(s.state.ammoInMagazine);
        i32(s.state.ammoReserve);
        f(s.state.cooldownRemaining);
        f(s.state.reloadRemaining);
        b(s.state.reloading);
        u32(s.state.burstRemaining);
        f(s.state.burstTimer);
        b(s.state.triggerBuffered);
    }
    void pawn(const PawnState& p)
    {
        const physics::CharacterMotion& m = p.motion;
        v3(m.position);
        v3(m.velocity);
        v3(m.joltVelocity);
        f(m.verticalVelocity);
        f(m.timeSinceGrounded);
        f(m.jumpBufferRemaining);
        f(m.currentHeight);
        f(m.eyeHeight);
        f(m.yaw);
        b(m.onGround);
        b(m.onSteepSlope);
        b(m.crouching);
        b(m.jumping);
        b(m.sprinting);
        b(m.jumpHeldLastStep);
        f(p.yaw);
        f(p.pitch);
        f(p.aimPunch);
        f(p.animPhase);
        weapon(p.slots[0]);
        weapon(p.slots[1]);
        byte(p.activeSlot);
        u32(p.lastButtons);
        u32(p.shots);
        u32(p.rng);
        b(p.alive);
        b(p.frozen);
    }
};

physics::PhysicsWorldConfig worldConfig(unsigned tickRate)
{
    physics::PhysicsWorldConfig c;
    c.fixedStep = 1.0 / static_cast<double>(tickRate);
    c.maxBodies = 4096;
    c.maxBodyPairs = 4096;
    c.maxContactConstraints = 1024;
    c.tempAllocatorBytes = 1u << 20u;
    // The map world never steps (it is all static); a worker pool would only
    // cost threads, and the dedicated server may host several matches.
    c.workerThreads = 1;
    return c;
}

} // namespace

const char* matchPhaseName(MatchPhase phase) noexcept
{
    switch (phase) {
    case MatchPhase::Warmup:
        return "warmup";
    case MatchPhase::Buy:
        return "buy";
    case MatchPhase::Live:
        return "live";
    case MatchPhase::Planted:
        return "planted";
    case MatchPhase::RoundEnd:
        return "round_end";
    case MatchPhase::Finished:
        return "finished";
    }
    return "unknown";
}

MatchConfig MatchConfig::standard(unsigned tickRate)
{
    MatchConfig c;
    c.tickRate = tickRate;
    c.buyTicks = tickRate * 6;
    c.buyWindowTicks = tickRate * 10;
    c.roundTicks = tickRate * 105;
    c.bombTicks = tickRate * 40;
    c.roundEndTicks = tickRate * 5;
    c.plantTicks = tickRate * 3;
    c.defuseTicks = tickRate * 5;
    return c;
}

bool MatchConfig::valid() const noexcept
{
    return (tickRate == 64 || tickRate == 128) && roundsToWin >= 1 && roundsToWin <= 30 &&
           buyTicks > 0 && roundTicks > 0 && bombTicks > 0 && roundEndTicks > 0 && plantTicks > 0 &&
           defuseTicks > 0 && buyWindowTicks <= roundTicks && startMoney >= 0 &&
           startMoney <= kMaxMoney && std::isfinite(rewindSeconds) && rewindSeconds > 0.0 &&
           rewindSeconds <= 0.25;
}

CompetitiveMatch::CompetitiveMatch(std::shared_ptr<const MapData> map, MatchConfig config)
    : m_map(std::move(map)), m_config(config),
      m_history(config.tickRate == 0 ? 64 : config.tickRate, config.rewindSeconds)
{
    if (!m_map || !m_config.valid()) {
        throw std::invalid_argument("invalid match configuration");
    }
    m_world = std::make_unique<physics::PhysicsWorld>(worldConfig(m_config.tickRate));
    if (buildMapPhysics(*m_map, *m_world) != m_map->solids.size()) {
        throw std::runtime_error("map physics could not be built");
    }
    m_controller = std::make_unique<physics::CharacterController>(*m_world, fpsCharacterConfig());
    const MapSpawn& anchor = m_map->spawns[kAttackers].front();
    if (!m_controller->spawn(glm::dvec3(anchor.feet), anchor.yaw)) {
        throw std::runtime_error("character controller could not be created");
    }
}

CompetitiveMatch::~CompetitiveMatch() = default;

const FpsPlayer* CompetitiveMatch::player(std::uint32_t id) const
{
    const auto it = m_state.players.find(id);
    return it == m_state.players.end() ? nullptr : &it->second;
}

bool CompetitiveMatch::isBot(std::uint32_t id) const
{
    const FpsPlayer* p = player(id);
    return p != nullptr && p->bot;
}

bool CompetitiveMatch::join(std::uint32_t id, bool bot, std::uint8_t team)
{
    if (id == 0 || m_state.players.size() >= kMaxPlayers || m_state.players.contains(id) ||
        m_state.phase == MatchPhase::Finished || team > 2) {
        return false;
    }
    std::array<unsigned, 3> counts{};
    for (const auto& [pid, p] : m_state.players) {
        (void)pid;
        ++counts[p.team];
    }
    if (team == 0) {
        team = counts[kAttackers] <= counts[kDefenders] ? kAttackers : kDefenders;
    }
    if (counts[team] >= kMaxPlayers / 2) {
        return false;
    }
    FpsPlayer p;
    p.id = id;
    p.team = team;
    p.bot = bot;
    p.money = m_config.startMoney;
    p.health.team = healthTeam(team);
    p.pawn.slots[1] = makeWeaponSlot(WeaponId::Pistol);
    p.pawn.rng = 0x9E3779B9u ^ (id * 2654435761u);
    // The lowest spawn slot no teammate holds.
    for (std::uint32_t slot = 0;; ++slot) {
        const bool taken =
            std::any_of(m_state.players.begin(), m_state.players.end(), [&](const auto& e) {
                return e.second.team == team && e.second.spawnSlot == slot;
            });
        if (!taken) {
            p.spawnSlot = slot;
            break;
        }
    }
    if (m_state.phase == MatchPhase::Warmup || m_state.phase == MatchPhase::Buy) {
        const auto& spawns = m_map->spawns[team];
        const MapSpawn& s = spawns[p.spawnSlot % spawns.size()];
        spawnPawn(p.pawn, *m_controller, s.feet, s.yaw);
        // Warmup and buy time hold everyone in place.
        p.pawn.frozen = true;
    } else {
        p.pawn.alive = false;
        p.health.dead = true;
        p.health.health = 0.0f;
    }
    ++p.epoch;
    m_state.players.emplace(id, std::move(p));
    if (bot) {
        m_bots.insert_or_assign(id, BotBrain(0xB0700000u + id));
    }
    return true;
}

void CompetitiveMatch::leave(std::uint32_t id)
{
    m_state.players.erase(id);
    m_bots.erase(id);
    if (m_state.bomb.actor == id) {
        m_state.bomb.actor = 0;
        m_state.bomb.progress = 0;
    }
}

void CompetitiveMatch::fillBots()
{
    for (std::uint32_t id = 1; m_state.players.size() < kMaxPlayers && id < 1000; ++id) {
        if (!m_state.players.contains(id)) {
            join(id, true);
        }
    }
}

void CompetitiveMatch::start()
{
    if (m_state.phase != MatchPhase::Warmup) {
        return;
    }
    startRound();
    recordHistory();
}

void CompetitiveMatch::setFrozen(bool frozen)
{
    for (auto& [id, p] : m_state.players) {
        (void)id;
        if (p.pawn.frozen != frozen) {
            p.pawn.frozen = frozen;
            ++p.epoch;
        }
    }
}

void CompetitiveMatch::startRound()
{
    ++m_state.round;
    m_state.phase = MatchPhase::Buy;
    m_state.phaseTick = m_state.tick;
    m_state.bomb = BombState{};
    for (auto& [id, p] : m_state.players) {
        (void)id;
        const bool survived = p.pawn.alive && m_state.round > 1;
        if (!survived) {
            p.pawn.slots[0] = WeaponSlot{};
            p.pawn.slots[1] = makeWeaponSlot(WeaponId::Pistol);
            p.health.armor = 0.0f;
        }
        p.health.health = p.health.maxHealth;
        p.health.dead = false;
        const auto& spawns = m_map->spawns[p.team];
        const MapSpawn& s = spawns[p.spawnSlot % spawns.size()];
        spawnPawn(p.pawn, *m_controller, s.feet, s.yaw);
        p.pawn.frozen = true;
        ++p.epoch;
    }
    for (auto& [id, brain] : m_bots) {
        (void)id;
        brain.reset();
    }
    m_history.clear();
}

std::uint32_t CompetitiveMatch::aliveCount(std::uint8_t team) const
{
    std::uint32_t n = 0;
    for (const auto& [id, p] : m_state.players) {
        (void)id;
        if (p.team == team && p.pawn.alive) {
            ++n;
        }
    }
    return n;
}

void CompetitiveMatch::endRound(std::uint8_t winner, RoundEndReason reason)
{
    const std::uint8_t loser = winner == kAttackers ? kDefenders : kAttackers;
    ++m_state.score[winner];
    m_state.lossStreak[winner] = 0;
    ++m_state.lossStreak[loser];
    const bool objectiveWin =
        reason == RoundEndReason::Detonation || reason == RoundEndReason::Defuse;
    const std::int32_t win = objectiveWin ? m_config.objectiveWinReward : m_config.winReward;
    const std::int32_t streak = static_cast<std::int32_t>(std::min<std::uint32_t>(
        m_state.lossStreak[loser] > 0 ? m_state.lossStreak[loser] - 1 : 0, 4));
    const std::int32_t loss = m_config.lossReward + m_config.lossBonus * streak;
    for (auto& [id, p] : m_state.players) {
        (void)id;
        p.money = std::min(kMaxMoney, p.money + (p.team == winner ? win : loss));
    }
    m_state.phase = MatchPhase::RoundEnd;
    m_state.phaseTick = m_state.tick;
    m_state.lastWinner = winner;
    m_state.lastReason = reason;
    m_state.bomb.actor = 0;
    m_state.bomb.progress = 0;
    m_events.push_back({MatchEvent::Kind::RoundEnd, m_state.tick, winner, 0,
                        static_cast<std::int32_t>(m_state.round),
                        static_cast<std::uint8_t>(reason)});
}

void CompetitiveMatch::kill(FpsPlayer& victim, FpsPlayer* killer, WeaponId weapon, bool headshot)
{
    if (!victim.pawn.alive) {
        return;
    }
    victim.pawn.alive = false;
    victim.health.dead = true;
    victim.health.health = 0.0f;
    ++victim.deaths;
    ++victim.epoch;
    if (m_state.bomb.actor == victim.id) {
        m_state.bomb.actor = 0;
        m_state.bomb.progress = 0;
    }
    std::uint32_t killerId = 0;
    if (killer != nullptr && killer->id != victim.id && killer->team != victim.team) {
        ++killer->kills;
        killer->money = std::min(kMaxMoney, killer->money + fpsWeapon(weapon).killReward);
        killerId = killer->id;
    }
    m_events.push_back({MatchEvent::Kind::Kill, m_state.tick, killerId, victim.id,
                        static_cast<std::int32_t>(weapon), static_cast<std::uint8_t>(headshot)});
}

void CompetitiveMatch::resolveShot(FpsPlayer& shooter, const PawnShot& shot, double viewTick)
{
    const double now = static_cast<double>(m_state.tick);
    const double oldest = std::max(0.0, now - static_cast<double>(m_history.windowTicks()));
    const double view = std::isfinite(viewTick) ? std::clamp(viewTick, oldest, now) : now;
    const std::uint8_t team = shooter.team;
    const auto occluder = [this](const glm::vec3& origin, const glm::vec3& dir, float limit) {
        physics::QueryFilter filter;
        filter.layers = physics::layerBit(physics::ObjectLayer::Static);
        filter.ignoreSensors = true;
        const physics::RayHit hit = m_world->rayCast(glm::dvec3(origin), dir, limit, filter);
        return hit.hit ? hit.fraction * limit : limit;
    };
    const auto hit = m_history.trace(
        view, m_state.tick, shot.origin, shot.direction, shot.range, shooter.id,
        [team](const net::RecordedHitboxes& r) { return r.team == team; }, occluder);
    if (!hit) {
        return;
    }
    const auto it = m_state.players.find(hit->player);
    if (it == m_state.players.end() || !it->second.pawn.alive) {
        return;
    }
    FpsPlayer& victim = it->second;
    const WeaponDesc& desc = fpsWeapon(shot.weapon).desc;
    DamageInfo info;
    info.amount = damageAtDistance(desc, hit->distance) * hitRegionMultiplier(hit->region);
    info.type = DamageType::Bullet;
    info.instigatorTeam = healthTeam(shooter.team);
    info.origin = shot.origin;
    info.direction = shot.direction;
    info.hitPoint = hit->point;
    const DamageResult result = applyDamage(victim.health, info);
    if (!result.applied) {
        return;
    }
    m_events.push_back({MatchEvent::Kind::Hit, m_state.tick, shooter.id, victim.id,
                        static_cast<std::int32_t>(std::lround(result.damageTaken)),
                        static_cast<std::uint8_t>(hit->region)});
    if (result.killed || victim.health.health <= 0.0f) {
        kill(victim, &shooter, shot.weapon, hit->region == HitRegion::Head);
    }
}

void CompetitiveMatch::objective(FpsPlayer& p, const net::InputCommand& command)
{
    BombState& bomb = m_state.bomb;
    const bool use = (command.buttons & net::button::use) != 0;
    const glm::vec3 feet = pawnFeet(p.pawn);
    const auto release = [&] {
        if (bomb.actor == p.id) {
            bomb.actor = 0;
            bomb.progress = 0;
        }
    };
    if (!p.pawn.alive || !use || !p.pawn.motion.onGround) {
        release();
        return;
    }
    const auto engage = [&]() -> std::uint32_t {
        // Whoever is already planting or defusing keeps the objective while
        // they hold use: a teammate holding use too waits instead of
        // restarting their progress, which left neither able to finish. An
        // actor that made no progress last tick (released, or no command
        // arrived) gives it up.
        if (bomb.actor != 0 && bomb.actor != p.id && bomb.actorTick + 1 >= m_state.tick) {
            return 0;
        }
        if (bomb.actor != p.id || glm::distance(feet, bomb.actorStart) > 0.35f) {
            bomb.actor = p.id;
            bomb.progress = 0;
            bomb.actorStart = feet;
        }
        bomb.actorTick = m_state.tick;
        return ++bomb.progress;
    };
    if (m_state.phase == MatchPhase::Live && p.team == kAttackers && m_map->inSite(feet)) {
        if (engage() >= m_config.plantTicks) {
            bomb.planted = true;
            bomb.position = feet;
            bomb.plantTick = m_state.tick;
            bomb.actor = 0;
            bomb.progress = 0;
            m_state.phase = MatchPhase::Planted;
            m_state.phaseTick = m_state.tick;
            p.money = std::min(kMaxMoney, p.money + m_config.plantReward);
            m_events.push_back({MatchEvent::Kind::Plant, m_state.tick, p.id, 0, 0, 0});
        }
    } else if (m_state.phase == MatchPhase::Planted && p.team == kDefenders &&
               glm::distance(feet, bomb.position) < 1.6f && !bomb.defused) {
        if (engage() >= m_config.defuseTicks) {
            bomb.defused = true;
            bomb.actor = 0;
            bomb.progress = 0;
            m_events.push_back({MatchEvent::Kind::Defuse, m_state.tick, p.id, 0, 0, 0});
        }
    } else {
        release();
    }
}

void CompetitiveMatch::applyCommand(std::uint32_t id, const net::InputCommand& command)
{
    const auto it = m_state.players.find(id);
    // Every phase consumes the command: in warmup and after the match the pawn
    // is frozen (it can only look), so the client's prediction of the same
    // command stays exact.
    if (it == m_state.players.end() || !net::validInput(command)) {
        return;
    }
    FpsPlayer& p = it->second;
    p.lastSequence = command.sequence;
    const float dt = 1.0f / static_cast<float>(m_config.tickRate);
    const PawnStepResult r = stepPawn(p.pawn, command, *m_controller, dt);
    if (m_state.phase == MatchPhase::Warmup || m_state.phase == MatchPhase::Finished) {
        return;
    }
    if (p.pawn.alive && !m_map->inBounds(pawnFeet(p.pawn))) {
        kill(p, nullptr, WeaponId::None, false);
        return;
    }
    const double viewTick =
        static_cast<double>(command.viewTick) + static_cast<double>(command.viewFraction) / 256.0;
    for (const PawnShot& shot : r.shots) {
        resolveShot(p, shot, viewTick);
    }
    objective(p, command);
}

void CompetitiveMatch::recordHistory()
{
    std::vector<net::RecordedHitboxes> frame;
    frame.reserve(m_state.players.size());
    for (const auto& [id, p] : m_state.players) {
        if (p.pawn.alive) {
            frame.push_back({id, p.team, pose(p).hitboxes});
        }
    }
    m_history.record(m_state.tick, std::move(frame));
}

void CompetitiveMatch::step()
{
    if (m_state.phase == MatchPhase::Finished || m_state.phase == MatchPhase::Warmup) {
        return;
    }
    ++m_state.tick;
    const std::uint32_t inPhase = m_state.tick - m_state.phaseTick;
    switch (m_state.phase) {
    case MatchPhase::Buy:
        if (inPhase >= m_config.buyTicks) {
            m_state.phase = MatchPhase::Live;
            m_state.phaseTick = m_state.tick;
            setFrozen(false);
        }
        break;
    case MatchPhase::Live:
        if (aliveCount(kAttackers) == 0) {
            endRound(kDefenders, RoundEndReason::Elimination);
        } else if (aliveCount(kDefenders) == 0) {
            endRound(kAttackers, RoundEndReason::Elimination);
        } else if (inPhase >= m_config.roundTicks) {
            endRound(kDefenders, RoundEndReason::Time);
        }
        break;
    case MatchPhase::Planted:
        if (m_state.bomb.defused) {
            endRound(kDefenders, RoundEndReason::Defuse);
        } else if (m_state.tick - m_state.bomb.plantTick >= m_config.bombTicks) {
            m_events.push_back({MatchEvent::Kind::Detonate, m_state.tick, 0, 0, 0, 0});
            endRound(kAttackers, RoundEndReason::Detonation);
        } else if (aliveCount(kDefenders) == 0) {
            endRound(kAttackers, RoundEndReason::Elimination);
        }
        break;
    case MatchPhase::RoundEnd:
        if (inPhase >= m_config.roundEndTicks) {
            if (std::max(m_state.score[kAttackers], m_state.score[kDefenders]) >=
                m_config.roundsToWin) {
                m_state.phase = MatchPhase::Finished;
                m_state.phaseTick = m_state.tick;
                setFrozen(true);
                m_events.push_back({MatchEvent::Kind::MatchEnd, m_state.tick,
                                    m_state.score[kAttackers] > m_state.score[kDefenders]
                                        ? kAttackers
                                        : kDefenders,
                                    0, 0, 0});
            } else {
                startRound();
            }
        }
        break;
    case MatchPhase::Warmup:
    case MatchPhase::Finished:
        break;
    }
    recordHistory();
}

bool CompetitiveMatch::buy(std::uint32_t id, std::string_view item)
{
    const auto it = m_state.players.find(id);
    if (it == m_state.players.end()) {
        return false;
    }
    FpsPlayer& p = it->second;
    const bool window = m_state.phase == MatchPhase::Buy ||
                        (m_state.phase == MatchPhase::Live &&
                         m_state.tick - m_state.phaseTick < m_config.buyWindowTicks);
    if (!window || !p.pawn.alive) {
        return false;
    }
    if (item == "armor") {
        if (p.health.armor >= p.health.maxArmor || p.money < kArmorPrice) {
            return false;
        }
        p.money -= kArmorPrice;
        p.health.armor = p.health.maxArmor;
        m_events.push_back({MatchEvent::Kind::Buy, m_state.tick, id, 0, -1, 0});
        return true;
    }
    const WeaponId w = weaponFromName(item);
    if (w == WeaponId::None) {
        return false;
    }
    const FpsWeaponInfo& info = fpsWeapon(w);
    const std::uint8_t slot = info.primary ? 0 : 1;
    if (p.pawn.slots[slot].id == w || p.money < info.price) {
        return false;
    }
    p.money -= info.price;
    p.pawn.slots[slot] = makeWeaponSlot(w);
    p.pawn.activeSlot = slot;
    ++p.epoch;
    m_events.push_back(
        {MatchEvent::Kind::Buy, m_state.tick, id, 0, static_cast<std::int32_t>(w), 0});
    return true;
}

void CompetitiveMatch::applyTick(const TickInputs& inputs)
{
    for (std::uint32_t id : inputs.overrides) {
        overridePawn(id);
    }
    for (const auto& [id, item] : inputs.purchases) {
        buy(id, item);
    }
    std::vector<std::pair<std::uint32_t, net::InputCommand>> ordered = inputs.commands;
    std::stable_sort(ordered.begin(), ordered.end(),
                     [](const auto& a, const auto& b) { return a.first < b.first; });
    for (const auto& [id, command] : ordered) {
        applyCommand(id, command);
    }
    step();
}

TickInputs CompetitiveMatch::collectBotInputs()
{
    TickInputs t;
    if (m_state.phase == MatchPhase::Warmup || m_state.phase == MatchPhase::Finished) {
        return t;
    }
    for (const auto& [id, brain] : m_bots) {
        (void)brain;
        if (m_state.phase == MatchPhase::Buy && m_state.tick == m_state.phaseTick) {
            for (std::string& item : botPurchases(id)) {
                t.purchases.emplace_back(id, std::move(item));
            }
        }
        t.commands.emplace_back(id, botCommand(id));
    }
    return t;
}

HumanoidPose CompetitiveMatch::pose(const FpsPlayer& p) const
{
    HumanoidPoseInput in;
    in.feet = pawnFeet(p.pawn);
    in.yaw = p.pawn.yaw;
    in.pitch = p.pawn.pitch;
    in.speedFraction = speedFraction(p.pawn);
    in.crouchAmount = crouchAmount(p.pawn);
    in.phase = p.pawn.animPhase;
    return poseHumanoid(in);
}

bool CompetitiveMatch::visibleFrom(const glm::vec3& eye, const FpsPlayer& target) const
{
    const glm::vec3 feet = pawnFeet(target.pawn);
    if (glm::distance(eye, feet) < 3.0f) {
        return true;
    }
    const HumanoidPose body = pose(target);
    const glm::vec3 lead = target.pawn.motion.velocity * 0.1f;
    const glm::vec3 head = humanoidHeadCenter(body);
    const glm::vec3 chest = (body.hitboxes[1].a + body.hitboxes[1].b) * 0.5f;
    const glm::vec3 pelvis = body.hitboxes[2].a;
    const glm::vec3 knee = (body.hitboxes[7].b + body.hitboxes[9].b) * 0.5f;
    for (const glm::vec3& point : {chest, head, pelvis, knee, chest + lead, head + lead}) {
        if (lineOfSight(*m_world, eye, point)) {
            return true;
        }
    }
    return false;
}

bool CompetitiveMatch::seenBy(const FpsPlayer& observer, const FpsPlayer& target) const
{
    if (m_visibilityTick != m_state.tick) {
        m_visibility.clear();
        m_visibilityTick = m_state.tick;
    }
    // Keyed by the observing (living) player, so a dead viewer that borrows a
    // teammate's eyes reuses the teammate's traces instead of repeating them.
    const std::uint64_t key = (static_cast<std::uint64_t>(observer.id) << 32u) | target.id;
    if (const auto it = m_visibility.find(key); it != m_visibility.end()) {
        return it->second;
    }
    const bool seen = visibleFrom(pawnEye(observer.pawn), target);
    m_visibility.emplace(key, seen);
    return seen;
}

bool CompetitiveMatch::canSee(std::uint32_t viewer, std::uint32_t target) const
{
    if (viewer == target) {
        return true;
    }
    const FpsPlayer* v = player(viewer);
    const FpsPlayer* t = player(target);
    if (v == nullptr || t == nullptr) {
        return false;
    }
    if (v->team == t->team || !t->pawn.alive) {
        return true;
    }
    if (v->pawn.alive) {
        return seenBy(*v, *t);
    }
    // A dead player spectates teammates, so sees what they see.
    for (const auto& [id, mate] : m_state.players) {
        (void)id;
        if (mate.team == v->team && mate.pawn.alive && seenBy(mate, *t)) {
            return true;
        }
    }
    return false;
}

BotPerception CompetitiveMatch::perceive(std::uint32_t id) const
{
    BotPerception b;
    const FpsPlayer* p = player(id);
    b.tick = m_state.tick;
    b.tickRate = m_config.tickRate;
    b.phase = m_state.phase;
    b.planted = m_state.bomb.planted;
    b.bomb = m_state.bomb.position;
    if (p == nullptr) {
        return b;
    }
    b.team = p->team;
    b.alive = p->pawn.alive;
    b.feet = pawnFeet(p->pawn);
    b.eye = pawnEye(p->pawn);
    b.yaw = p->pawn.yaw;
    b.pitch = p->pawn.pitch;
    b.weapon = p->pawn.weapon().id;
    b.hasPrimary = p->pawn.slots[0].id != WeaponId::None;
    b.ammo = p->pawn.weapon().state.ammoInMagazine;
    b.reloading = p->pawn.weapon().state.reloading;
    b.money = p->money;
    if (!p->pawn.alive) {
        return b;
    }
    for (const auto& [oid, o] : m_state.players) {
        if (o.team == p->team || !o.pawn.alive || !canSee(id, oid)) {
            continue;
        }
        const HumanoidPose body = pose(o);
        b.enemies.push_back(
            {oid, humanoidHeadCenter(body), (body.hitboxes[1].a + body.hitboxes[1].b) * 0.5f});
    }
    return b;
}

net::InputCommand CompetitiveMatch::botCommand(std::uint32_t id)
{
    const auto it = m_bots.find(id);
    const FpsPlayer* p = player(id);
    if (it == m_bots.end() || p == nullptr) {
        return {};
    }
    return it->second.think(perceive(id), *m_map, *m_world, p->lastSequence + 1);
}

std::vector<std::string> CompetitiveMatch::botPurchases(std::uint32_t id)
{
    const auto it = m_bots.find(id);
    const FpsPlayer* p = player(id);
    if (it == m_bots.end() || p == nullptr) {
        return {};
    }
    return it->second.wantBuy(perceive(id), p->health.armor > 0.0f);
}

void CompetitiveMatch::overridePawn(std::uint32_t id)
{
    const auto it = m_state.players.find(id);
    if (it != m_state.players.end()) {
        ++it->second.epoch;
    }
}

std::uint64_t CompetitiveMatch::stateHash() const
{
    Hash h;
    h.u32(m_state.tick);
    h.u32(m_state.round);
    h.u32(m_state.phaseTick);
    h.u32(static_cast<std::uint32_t>(m_state.phase));
    for (std::size_t i = 0; i < 3; ++i) {
        h.u32(m_state.score[i]);
        h.u32(m_state.lossStreak[i]);
    }
    h.byte(m_state.lastWinner);
    h.byte(static_cast<std::uint8_t>(m_state.lastReason));
    const BombState& bomb = m_state.bomb;
    h.b(bomb.planted);
    h.b(bomb.defused);
    h.v3(bomb.position);
    h.u32(bomb.plantTick);
    h.u32(bomb.actor);
    h.u32(bomb.progress);
    h.v3(bomb.actorStart);
    for (const auto& [id, p] : m_state.players) {
        h.u32(id);
        h.byte(p.team);
        h.b(p.bot);
        h.pawn(p.pawn);
        h.f(p.health.health);
        h.f(p.health.armor);
        h.b(p.health.dead);
        h.i32(p.money);
        h.i32(p.kills);
        h.i32(p.deaths);
        h.u32(p.epoch);
        h.u32(p.lastSequence);
        h.u32(p.spawnSlot);
    }
    return h.h;
}

std::vector<MatchEvent> CompetitiveMatch::takeEvents()
{
    std::vector<MatchEvent> out = std::move(m_events);
    m_events.clear();
    return out;
}

MatchCheckpoint CompetitiveMatch::checkpoint() const
{
    MatchCheckpoint c;
    c.state = m_state;
    c.history = m_history;
    return c;
}

void CompetitiveMatch::restore(const MatchCheckpoint& c)
{
    m_state = c.state;
    m_history = c.history;
    m_events.clear();
    m_visibility.clear();
    m_visibilityTick = 0xFFFFFFFFu;
    for (auto& [id, brain] : m_bots) {
        (void)id;
        brain.reset();
    }
}

} // namespace ge::gameplay
