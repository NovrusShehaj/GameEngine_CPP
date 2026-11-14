// engine/src/net/fps_replication.cpp
// Capstone A replicated components and their schema (M6-03).
#include "net/fps_replication.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <numbers>

namespace ge::net
{
namespace
{

// 2^bits as a schema lane bound.
constexpr std::int64_t lanes(unsigned bits)
{
    return static_cast<std::int64_t>(std::uint64_t{1} << bits);
}

struct Registry {
    scene::ComponentRegistry registry;
    ReplicationSchema schema;

    Registry()
    {
        registry.add<NetPawn>("NetPawn")
            .field("feet", &NetPawn::feet)
            .field("yaw", &NetPawn::yaw)
            .field("pitch", &NetPawn::pitch)
            .field("speed", &NetPawn::speed)
            .field("crouch", &NetPawn::crouch)
            .field("phase", &NetPawn::phase)
            .field("weapon", &NetPawn::weapon)
            .field("shots", &NetPawn::shots)
            .field("alive", &NetPawn::alive);
        registry.add<NetVitals>("NetVitals")
            .field("health", &NetVitals::health)
            .field("armor", &NetVitals::armor)
            .field("money", &NetVitals::money);
        auto owner = registry.add<NetOwner>("NetOwner");
        owner.field("position", &NetOwner::position)
            .field("velocity", &NetOwner::velocity)
            .field("joltVelocity", &NetOwner::joltVelocity)
            .field("verticalVelocity", &NetOwner::verticalVelocity)
            .field("timeSinceGrounded", &NetOwner::timeSinceGrounded)
            .field("jumpBuffer", &NetOwner::jumpBuffer)
            .field("currentHeight", &NetOwner::currentHeight)
            .field("eyeHeight", &NetOwner::eyeHeight)
            .field("motionYaw", &NetOwner::motionYaw)
            .field("onGround", &NetOwner::onGround)
            .field("onSteepSlope", &NetOwner::onSteepSlope)
            .field("crouching", &NetOwner::crouching)
            .field("jumping", &NetOwner::jumping)
            .field("sprinting", &NetOwner::sprinting)
            .field("jumpHeld", &NetOwner::jumpHeld)
            .field("yaw", &NetOwner::yaw)
            .field("pitch", &NetOwner::pitch)
            .field("aimPunch", &NetOwner::aimPunch)
            .field("animPhase", &NetOwner::animPhase)
            .field("weapon0", &NetOwner::weapon0)
            .field("magazine0", &NetOwner::magazine0)
            .field("reserve0", &NetOwner::reserve0)
            .field("burst0", &NetOwner::burst0)
            .field("cooldown0", &NetOwner::cooldown0)
            .field("reload0", &NetOwner::reload0)
            .field("burstTimer0", &NetOwner::burstTimer0)
            .field("reloading0", &NetOwner::reloading0)
            .field("buffered0", &NetOwner::buffered0)
            .field("weapon1", &NetOwner::weapon1)
            .field("magazine1", &NetOwner::magazine1)
            .field("reserve1", &NetOwner::reserve1)
            .field("burst1", &NetOwner::burst1)
            .field("cooldown1", &NetOwner::cooldown1)
            .field("reload1", &NetOwner::reload1)
            .field("burstTimer1", &NetOwner::burstTimer1)
            .field("reloading1", &NetOwner::reloading1)
            .field("buffered1", &NetOwner::buffered1)
            .field("activeSlot", &NetOwner::activeSlot)
            .field("lastButtons", &NetOwner::lastButtons)
            .field("shots", &NetOwner::shots)
            .field("rng", &NetOwner::rng)
            .field("alive", &NetOwner::alive)
            .field("frozen", &NetOwner::frozen)
            .field("epoch", &NetOwner::epoch);
        registry.add<NetScore>("NetScore")
            .field("team", &NetScore::team)
            .field("kills", &NetScore::kills)
            .field("deaths", &NetScore::deaths)
            .field("alive", &NetScore::alive)
            .field("bot", &NetScore::bot);
        registry.add<NetMatch>("NetMatch")
            .field("round", &NetMatch::round)
            .field("phase", &NetMatch::phase)
            .field("phaseTicks", &NetMatch::phaseTicks)
            .field("attackers", &NetMatch::attackers)
            .field("defenders", &NetMatch::defenders)
            .field("lastWinner", &NetMatch::lastWinner)
            .field("lastReason", &NetMatch::lastReason)
            .field("planted", &NetMatch::planted)
            .field("defused", &NetMatch::defused)
            .field("bomb", &NetMatch::bomb)
            .field("bombTicks", &NetMatch::bombTicks)
            .field("progress", &NetMatch::progress)
            .field("actor", &NetMatch::actor);

        constexpr std::int64_t kCoord = lanes(20); // +-2 km at 2 mm
        schema.component(*registry.find("NetPawn"), Audience::Everyone)
            .field("feet", FieldCodec::Fixed, 512.0, -kCoord, kCoord)
            .field("yaw", FieldCodec::Angle16)
            .field("pitch", FieldCodec::Angle16)
            .field("speed", FieldCodec::Fixed, 64.0, 0, 64)
            .field("crouch", FieldCodec::Fixed, 64.0, 0, 64)
            .field("phase", FieldCodec::Fixed, 256.0, 0, 256)
            .field("weapon", FieldCodec::Integer, 1.0, 0, 4)
            .field("shots", FieldCodec::Integer, 1.0, 0, 0x7FFFFFFF)
            .field("alive", FieldCodec::Bool);
        schema.component(*registry.find("NetVitals"), Audience::Team)
            .field("health", FieldCodec::Integer, 1.0, 0, 100)
            .field("armor", FieldCodec::Integer, 1.0, 0, 100)
            .field("money", FieldCodec::Integer, 1.0, 0, gameplay::kMaxMoney);
        schema.component(*registry.find("NetOwner"), Audience::Owner);
        for (const char* exact :
             {"position", "velocity", "joltVelocity", "verticalVelocity", "timeSinceGrounded",
              "jumpBuffer", "currentHeight", "eyeHeight", "motionYaw"}) {
            schema.field(exact, FieldCodec::Exact32);
        }
        for (const char* flag :
             {"onGround", "onSteepSlope", "crouching", "jumping", "sprinting", "jumpHeld"}) {
            schema.field(flag, FieldCodec::Bool);
        }
        for (const char* exact : {"yaw", "pitch", "aimPunch", "animPhase"}) {
            schema.field(exact, FieldCodec::Exact32);
        }
        for (const char* slot : {"0", "1"}) {
            const std::string s = slot;
            schema.field("weapon" + s, FieldCodec::Integer, 1.0, 0, 4)
                .field("magazine" + s, FieldCodec::Integer, 1.0, 0, 1000)
                .field("reserve" + s, FieldCodec::Integer, 1.0, 0, 1000)
                .field("burst" + s, FieldCodec::Integer, 1.0, 0, 64)
                .field("cooldown" + s, FieldCodec::Exact32)
                .field("reload" + s, FieldCodec::Exact32)
                .field("burstTimer" + s, FieldCodec::Exact32)
                .field("reloading" + s, FieldCodec::Bool)
                .field("buffered" + s, FieldCodec::Bool);
        }
        schema.field("activeSlot", FieldCodec::Integer, 1.0, 0, 1)
            .field("lastButtons", FieldCodec::Integer, 1.0, 0, net::button::all)
            .field("shots", FieldCodec::Exact32)
            .field("rng", FieldCodec::Exact32)
            .field("alive", FieldCodec::Bool)
            .field("frozen", FieldCodec::Bool)
            .field("epoch", FieldCodec::Exact32);
        schema.component(*registry.find("NetScore"), Audience::Everyone)
            .field("team", FieldCodec::Integer, 1.0, 0, 2)
            .field("kills", FieldCodec::Integer, 1.0, 0, 1000000)
            .field("deaths", FieldCodec::Integer, 1.0, 0, 1000000)
            .field("alive", FieldCodec::Bool)
            .field("bot", FieldCodec::Bool);
        schema.component(*registry.find("NetMatch"), Audience::Everyone)
            .field("round", FieldCodec::Integer, 1.0, 0, 1000)
            .field("phase", FieldCodec::Integer, 1.0, 0, 5)
            .field("phaseTicks", FieldCodec::Integer, 1.0, 0, lanes(26))
            .field("attackers", FieldCodec::Integer, 1.0, 0, 100)
            .field("defenders", FieldCodec::Integer, 1.0, 0, 100)
            .field("lastWinner", FieldCodec::Integer, 1.0, 0, 2)
            .field("lastReason", FieldCodec::Integer, 1.0, 0, 4)
            .field("planted", FieldCodec::Bool)
            .field("defused", FieldCodec::Bool)
            .field("bomb", FieldCodec::Fixed, 512.0, -kCoord, kCoord)
            .field("bombTicks", FieldCodec::Integer, 1.0, 0, lanes(26))
            .field("progress", FieldCodec::Integer, 1.0, 0, lanes(16))
            .field("actor", FieldCodec::Integer, 1.0, 0, lanes(20));
    }
};

const Registry& reg()
{
    static const Registry r;
    return r;
}

template <typename T>
void put(NetEntity& e, std::size_t component, const T& value)
{
    const ReplicationSchema& s = reg().schema;
    const ReplicatedComponent& c = s.components()[component];
    e.mask |= 1u << component;
    s.capture(component, &value, std::span<std::int64_t>(e.lanes).subspan(c.firstLane, c.lanes));
}

template <typename T>
std::optional<T> get(const NetEntity& e, std::size_t component)
{
    if (!e.has(component) || e.lanes.size() != reg().schema.totalLanes()) {
        return std::nullopt;
    }
    const ReplicationSchema& s = reg().schema;
    const ReplicatedComponent& c = s.components()[component];
    T value{};
    s.apply(component, std::span<const std::int64_t>(e.lanes).subspan(c.firstLane, c.lanes),
            &value);
    return value;
}

float signedAngle(float a)
{
    return a > std::numbers::pi_v<float> ? a - 2.0f * std::numbers::pi_v<float> : a;
}

float lerpAngle(float a, float b, float t)
{
    float d = b - a;
    while (d > std::numbers::pi_v<float>) {
        d -= 2.0f * std::numbers::pi_v<float>;
    }
    while (d < -std::numbers::pi_v<float>) {
        d += 2.0f * std::numbers::pi_v<float>;
    }
    return a + d * t;
}

} // namespace

const ReplicationSchema& fpsReplicationSchema()
{
    return reg().schema;
}

NetOwner toNetOwner(const gameplay::PawnState& p, std::uint32_t epoch)
{
    NetOwner o;
    const physics::CharacterMotion& m = p.motion;
    o.position = m.position;
    o.velocity = m.velocity;
    o.joltVelocity = m.joltVelocity;
    o.verticalVelocity = m.verticalVelocity;
    o.timeSinceGrounded = m.timeSinceGrounded;
    o.jumpBuffer = m.jumpBufferRemaining;
    o.currentHeight = m.currentHeight;
    o.eyeHeight = m.eyeHeight;
    o.motionYaw = m.yaw;
    o.onGround = m.onGround;
    o.onSteepSlope = m.onSteepSlope;
    o.crouching = m.crouching;
    o.jumping = m.jumping;
    o.sprinting = m.sprinting;
    o.jumpHeld = m.jumpHeldLastStep;
    o.yaw = p.yaw;
    o.pitch = p.pitch;
    o.aimPunch = p.aimPunch;
    o.animPhase = p.animPhase;
    const auto slot = [](const gameplay::WeaponSlot& s, std::int32_t& id, std::int32_t& mag,
                         std::int32_t& reserve, std::int32_t& burst, float& cooldown, float& reload,
                         float& burstTimer, bool& reloading, bool& buffered) {
        id = static_cast<std::int32_t>(s.id);
        mag = s.state.ammoInMagazine;
        reserve = s.state.ammoReserve;
        burst = static_cast<std::int32_t>(s.state.burstRemaining);
        cooldown = s.state.cooldownRemaining;
        reload = s.state.reloadRemaining;
        burstTimer = s.state.burstTimer;
        reloading = s.state.reloading;
        buffered = s.state.triggerBuffered;
    };
    slot(p.slots[0], o.weapon0, o.magazine0, o.reserve0, o.burst0, o.cooldown0, o.reload0,
         o.burstTimer0, o.reloading0, o.buffered0);
    slot(p.slots[1], o.weapon1, o.magazine1, o.reserve1, o.burst1, o.cooldown1, o.reload1,
         o.burstTimer1, o.reloading1, o.buffered1);
    o.activeSlot = p.activeSlot;
    o.lastButtons = p.lastButtons;
    o.shots = p.shots;
    o.rng = p.rng;
    o.alive = p.alive;
    o.frozen = p.frozen;
    o.epoch = epoch;
    return o;
}

gameplay::PawnState fromNetOwner(const NetOwner& o)
{
    gameplay::PawnState p;
    physics::CharacterMotion& m = p.motion;
    m.position = o.position;
    m.velocity = o.velocity;
    m.joltVelocity = o.joltVelocity;
    m.verticalVelocity = o.verticalVelocity;
    m.timeSinceGrounded = o.timeSinceGrounded;
    m.jumpBufferRemaining = o.jumpBuffer;
    m.currentHeight = o.currentHeight;
    m.eyeHeight = o.eyeHeight;
    m.yaw = o.motionYaw;
    m.onGround = o.onGround;
    m.onSteepSlope = o.onSteepSlope;
    m.crouching = o.crouching;
    m.jumping = o.jumping;
    m.sprinting = o.sprinting;
    m.jumpHeldLastStep = o.jumpHeld;
    p.yaw = o.yaw;
    p.pitch = o.pitch;
    p.aimPunch = o.aimPunch;
    p.animPhase = o.animPhase;
    const auto slot = [](gameplay::WeaponSlot& s, std::int32_t id, std::int32_t mag,
                         std::int32_t reserve, std::int32_t burst, float cooldown, float reload,
                         float burstTimer, bool reloading, bool buffered) {
        s = gameplay::makeWeaponSlot(static_cast<gameplay::WeaponId>(std::clamp(id, 0, 4)));
        s.state.ammoInMagazine = mag;
        s.state.ammoReserve = reserve;
        s.state.burstRemaining = static_cast<std::uint32_t>(std::max(burst, 0));
        s.state.cooldownRemaining = cooldown;
        s.state.reloadRemaining = reload;
        s.state.burstTimer = burstTimer;
        s.state.reloading = reloading;
        s.state.triggerBuffered = buffered;
    };
    slot(p.slots[0], o.weapon0, o.magazine0, o.reserve0, o.burst0, o.cooldown0, o.reload0,
         o.burstTimer0, o.reloading0, o.buffered0);
    slot(p.slots[1], o.weapon1, o.magazine1, o.reserve1, o.burst1, o.cooldown1, o.reload1,
         o.burstTimer1, o.reloading1, o.buffered1);
    p.activeSlot = static_cast<std::uint8_t>(std::clamp(o.activeSlot, 0, 1));
    p.lastButtons = static_cast<std::uint16_t>(std::clamp(o.lastButtons, 0, 0xFFFF));
    p.shots = o.shots;
    p.rng = o.rng;
    p.alive = o.alive;
    p.frozen = o.frozen;
    return p;
}

WorldSnapshot captureMatch(const gameplay::CompetitiveMatch& match)
{
    WorldSnapshot w;
    w.tick = match.tick();
    const auto lanes = reg().schema.totalLanes();
    for (const auto& [id, p] : match.state().players) {
        NetEntity pawn;
        pawn.id = id;
        pawn.owner = id;
        pawn.team = p.team;
        pawn.lanes.assign(lanes, 0);
        NetPawn np;
        np.feet = gameplay::pawnFeet(p.pawn);
        np.yaw = p.pawn.yaw;
        np.pitch = p.pawn.pitch;
        np.speed = gameplay::speedFraction(p.pawn);
        np.crouch = gameplay::crouchAmount(p.pawn);
        np.phase = p.pawn.animPhase;
        np.weapon = static_cast<std::int32_t>(p.pawn.weapon().id);
        np.shots = static_cast<std::int32_t>(p.pawn.shots & 0x7FFFFFFFu);
        np.alive = p.pawn.alive;
        put(pawn, kNetPawn, np);
        NetVitals v;
        v.health = static_cast<std::int32_t>(std::ceil(std::clamp(p.health.health, 0.0f, 100.0f)));
        v.armor = static_cast<std::int32_t>(std::ceil(std::clamp(p.health.armor, 0.0f, 100.0f)));
        v.money = p.money;
        put(pawn, kNetVitals, v);
        put(pawn, kNetOwner, toNetOwner(p.pawn, p.epoch));
        w.entities.emplace(id, std::move(pawn));

        NetEntity score;
        score.id = kScoreEntityBase + id;
        score.team = p.team;
        score.lanes.assign(lanes, 0);
        NetScore s;
        s.team = p.team;
        s.kills = p.kills;
        s.deaths = p.deaths;
        s.alive = p.pawn.alive;
        s.bot = p.bot;
        put(score, kNetScore, s);
        w.entities.emplace(score.id, std::move(score));
    }
    NetEntity me;
    me.id = kMatchEntityId;
    me.lanes.assign(lanes, 0);
    const gameplay::MatchState& st = match.state();
    NetMatch m;
    m.round = static_cast<std::int32_t>(st.round);
    m.phase = static_cast<std::int32_t>(st.phase);
    m.phaseTicks = static_cast<std::int32_t>(st.tick - st.phaseTick);
    m.attackers = static_cast<std::int32_t>(st.score[gameplay::kAttackers]);
    m.defenders = static_cast<std::int32_t>(st.score[gameplay::kDefenders]);
    m.lastWinner = st.lastWinner;
    m.lastReason = static_cast<std::int32_t>(st.lastReason);
    m.planted = st.bomb.planted;
    m.defused = st.bomb.defused;
    m.bomb = st.bomb.position;
    m.bombTicks = st.bomb.planted ? static_cast<std::int32_t>(st.tick - st.bomb.plantTick) : 0;
    m.progress = static_cast<std::int32_t>(st.bomb.progress);
    m.actor = static_cast<std::int32_t>(st.bomb.actor);
    put(me, kNetMatch, m);
    w.entities.emplace(me.id, std::move(me));
    return w;
}

WorldSnapshot viewerSnapshot(const gameplay::CompetitiveMatch& match, const WorldSnapshot& world,
                             std::uint32_t viewer, bool spectator)
{
    const gameplay::FpsPlayer* v = match.player(viewer);
    const std::uint8_t team = v != nullptr ? v->team : 0;
    return filterForViewer(fpsReplicationSchema(), world, viewer, team, spectator,
                           [&](const NetEntity& e) {
                               if (spectator || !e.has(kNetPawn)) {
                                   return true;
                               }
                               return match.canSee(viewer, e.id);
                           });
}

float fpsPriority(const gameplay::CompetitiveMatch& match, std::uint32_t viewer, const NetEntity& e)
{
    if (!e.has(kNetPawn)) {
        return 0.25f; // scoreboard rows change rarely and matter little
    }
    const gameplay::FpsPlayer* v = match.player(viewer);
    const gameplay::FpsPlayer* t = match.player(e.id);
    if (v == nullptr || t == nullptr) {
        return 1.0f;
    }
    const glm::vec3 eye = gameplay::pawnEye(v->pawn);
    const glm::vec3 to = gameplay::pawnFeet(t->pawn) - eye;
    const float distance = std::max(glm::length(to), 1.0f);
    float p = 1.0f + 24.0f / distance;
    const glm::vec3 forward = gameplay::aimDirection(v->pawn.yaw, v->pawn.pitch);
    if (glm::dot(forward, to / distance) > 0.5f) {
        p *= 2.0f; // in front of the viewer
    }
    if (t->team != v->team) {
        p *= 1.5f; // enemies matter more than teammates
    }
    return p;
}

std::optional<NetPawn> netPawn(const NetEntity& e)
{
    auto p = get<NetPawn>(e, kNetPawn);
    if (p) {
        p->pitch = signedAngle(p->pitch);
    }
    return p;
}

std::optional<NetVitals> netVitals(const NetEntity& e)
{
    return get<NetVitals>(e, kNetVitals);
}

std::optional<NetOwner> netOwner(const NetEntity& e)
{
    return get<NetOwner>(e, kNetOwner);
}

std::optional<NetScore> netScore(const NetEntity& e)
{
    return get<NetScore>(e, kNetScore);
}

std::optional<NetMatch> netMatch(const WorldSnapshot& world)
{
    const auto it = world.entities.find(kMatchEntityId);
    if (it == world.entities.end()) {
        return std::nullopt;
    }
    return get<NetMatch>(it->second, kNetMatch);
}

std::uint64_t worldHash(const WorldSnapshot& world)
{
    std::uint64_t h = 1469598103934665603ULL;
    const auto mix = [&](std::uint64_t v) {
        for (unsigned i = 0; i < 8; ++i) {
            h ^= (v >> (i * 8u)) & 0xFFu;
            h *= 1099511628211ULL;
        }
    };
    for (const auto& [id, e] : world.entities) {
        mix(id);
        mix(e.owner);
        mix(e.team);
        mix(e.mask);
        for (std::int64_t lane : e.lanes) {
            mix(static_cast<std::uint64_t>(lane));
        }
    }
    return h;
}

NetPawn lerpPawn(const NetPawn& a, const NetPawn& b, float t)
{
    NetPawn out = b;
    out.feet = glm::mix(a.feet, b.feet, t);
    out.yaw = lerpAngle(a.yaw, b.yaw, t);
    out.pitch = a.pitch + (b.pitch - a.pitch) * t;
    out.speed = a.speed + (b.speed - a.speed) * t;
    out.crouch = a.crouch + (b.crouch - a.crouch) * t;
    float d = b.phase - a.phase;
    if (d < -0.5f) {
        d += 1.0f;
    }
    float phase = a.phase + d * t;
    out.phase = phase - std::floor(phase);
    return out;
}

gameplay::HumanoidPoseInput poseInput(const NetPawn& p)
{
    gameplay::HumanoidPoseInput in;
    in.feet = p.feet;
    in.yaw = p.yaw;
    in.pitch = p.pitch;
    in.speedFraction = p.speed;
    in.crouchAmount = p.crouch;
    in.phase = p.phase;
    return in;
}

} // namespace ge::net
