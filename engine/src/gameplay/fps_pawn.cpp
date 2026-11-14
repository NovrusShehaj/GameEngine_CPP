// engine/src/gameplay/fps_pawn.cpp
// The shared Capstone A pawn step (M6-04, M6-08).
//
// Determinism notes. The server and a predicting client must reach the same
// bits, possibly on different operating systems, so this file avoids the C
// library's transcendental functions in the step: yaw and pitch arrive as
// integer turn units and are converted with a fixed polynomial, spread uses an
// integer RNG, and recoil decays by multiplication. Jolt itself is built
// CROSS_PLATFORM_DETERMINISTIC (M5-01).
#include "gameplay/fps_pawn.h"

#include "gameplay/humanoid.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <numbers>

namespace ge::gameplay
{
namespace
{

// sin and cos of `units` / 65536 turns using an odd/even minimax polynomial on
// one octant. Only +, *, and exact table symmetries: bit-identical on every
// IEEE-754 platform without contraction.
void sinCosUnits(std::uint32_t units, float& outSin, float& outCos)
{
    units &= 0xFFFFu;
    const std::uint32_t octant = units >> 13u; // 8 octants of 8192 units
    const std::uint32_t within = units & 0x1FFFu;
    // Angle within the octant, in radians, mirrored on odd octants.
    const float t = static_cast<float>((octant & 1u) ? (8192u - within) : within) *
                    (std::numbers::pi_v<float> / 32768.0f);
    const float t2 = t * t;
    const float s =
        t * (1.0f + t2 * (-1.0f / 6.0f + t2 * (1.0f / 120.0f + t2 * (-1.0f / 5040.0f))));
    const float c =
        1.0f + t2 * (-0.5f + t2 * (1.0f / 24.0f + t2 * (-1.0f / 720.0f + t2 * (1.0f / 40320.0f))));
    float sn = 0.0f;
    float cs = 0.0f;
    switch (octant) {
    case 0:
        sn = s;
        cs = c;
        break;
    case 1:
        sn = c;
        cs = s;
        break;
    case 2:
        sn = c;
        cs = -s;
        break;
    case 3:
        sn = s;
        cs = -c;
        break;
    case 4:
        sn = -s;
        cs = -c;
        break;
    case 5:
        sn = -c;
        cs = -s;
        break;
    case 6:
        sn = -c;
        cs = s;
        break;
    default:
        sn = -s;
        cs = c;
        break;
    }
    outSin = sn;
    outCos = cs;
}

std::uint32_t nextRandom(std::uint32_t& state)
{
    // xorshift32; a zero state is replaced so the stream never sticks.
    std::uint32_t x = state != 0 ? state : 0x9E3779B9u;
    x ^= x << 13u;
    x ^= x >> 17u;
    x ^= x << 5u;
    state = x;
    return x;
}

float unitFloat(std::uint32_t r)
{
    return static_cast<float>(r >> 8u) * (1.0f / 16777216.0f);
}

glm::vec3 directionFromUnits(std::uint32_t yawU, std::int32_t pitchU)
{
    float sy = 0.0f;
    float cy = 0.0f;
    float sp = 0.0f;
    float cp = 0.0f;
    sinCosUnits(yawU, sy, cy);
    sinCosUnits(static_cast<std::uint32_t>(pitchU) & 0xFFFFu, sp, cp);
    return glm::vec3(-sy * cp, sp, -cy * cp);
}

std::int32_t radiansToUnits(float radians)
{
    // Only used on values the pawn already holds as units -> radians, so the
    // round trip is exact for every representable command.
    return static_cast<std::int32_t>(
        std::lround(static_cast<double>(radians) * 65536.0 / (2.0 * std::numbers::pi)));
}

WeaponDesc tune(WeaponDesc d, const char* name)
{
    d.name = name;
    return d;
}

const std::array<FpsWeaponInfo, static_cast<std::size_t>(WeaponId::Count)>& arsenal()
{
    static const auto table = [] {
        std::array<FpsWeaponInfo, static_cast<std::size_t>(WeaponId::Count)> t{};
        t[0] = {WeaponId::None, "none", 0, 0, 1.0f, false, WeaponDesc{}};

        WeaponDesc pistol = makePistol();
        pistol.damage = 34.0f;
        pistol.range = 60.0f;
        t[1] = {WeaponId::Pistol, "pistol", 200, 300, 1.0f, false, tune(pistol, "Pistol")};

        WeaponDesc smg = makeRifle();
        smg.roundsPerMinute = 800.0f;
        smg.magazineSize = 25;
        smg.maxReserve = 100;
        smg.damage = 22.0f;
        smg.damageAtMaxRange = 0.5f;
        smg.range = 50.0f;
        smg.spreadRadians = 0.014f;
        smg.recoilPitch = 0.008f;
        smg.reloadSeconds = 2.2f;
        t[2] = {WeaponId::Smg, "smg", 1250, 600, 0.95f, true, tune(smg, "SMG")};

        WeaponDesc rifle = makeRifle();
        rifle.damage = 33.0f;
        rifle.damageAtMaxRange = 0.75f;
        rifle.range = 120.0f;
        t[3] = {WeaponId::Rifle, "rifle", 2700, 300, 0.86f, true, tune(rifle, "Rifle")};

        WeaponDesc shotgun = makeShotgun();
        shotgun.damage = 20.0f;
        t[4] = {WeaponId::Shotgun, "shotgun", 1200, 900, 0.9f, true, tune(shotgun, "Shotgun")};
        return t;
    }();
    return table;
}

bool sameF(float a, float b)
{
    return std::bit_cast<std::uint32_t>(a) == std::bit_cast<std::uint32_t>(b);
}

constexpr float kDeploySeconds = 0.40f;
constexpr float kWalkScale = 0.52f;
constexpr float kRecoilRecovery = 5.0f; // fraction of the kick recovered per second

} // namespace

const FpsWeaponInfo& fpsWeapon(WeaponId id)
{
    const auto index = static_cast<std::size_t>(id);
    return arsenal()[index < arsenal().size() ? index : 0];
}

WeaponId weaponFromName(std::string_view name) noexcept
{
    for (const FpsWeaponInfo& w : arsenal()) {
        if (w.id != WeaponId::None && name == w.name) {
            return w.id;
        }
    }
    return WeaponId::None;
}

WeaponSlot makeWeaponSlot(WeaponId id)
{
    WeaponSlot slot;
    slot.id = id;
    if (id == WeaponId::None) {
        return slot;
    }
    slot.state.desc = fpsWeapon(id).desc;
    slot.state.ammoInMagazine = slot.state.desc.magazineSize;
    slot.state.ammoReserve = slot.state.desc.maxReserve;
    return slot;
}

bool bitwiseEqual(const WeaponState& a, const WeaponState& b) noexcept
{
    return a.ammoInMagazine == b.ammoInMagazine && a.ammoReserve == b.ammoReserve &&
           sameF(a.cooldownRemaining, b.cooldownRemaining) &&
           sameF(a.reloadRemaining, b.reloadRemaining) && a.reloading == b.reloading &&
           a.burstRemaining == b.burstRemaining && sameF(a.burstTimer, b.burstTimer) &&
           a.triggerBuffered == b.triggerBuffered;
}

bool bitwiseEqual(const PawnState& a, const PawnState& b) noexcept
{
    if (!physics::bitwiseEqual(a.motion, b.motion) || !sameF(a.yaw, b.yaw) ||
        !sameF(a.pitch, b.pitch) || !sameF(a.aimPunch, b.aimPunch) ||
        !sameF(a.animPhase, b.animPhase) || a.activeSlot != b.activeSlot ||
        a.lastButtons != b.lastButtons || a.shots != b.shots || a.rng != b.rng ||
        a.alive != b.alive || a.frozen != b.frozen) {
        return false;
    }
    for (std::size_t i = 0; i < a.slots.size(); ++i) {
        if (a.slots[i].id != b.slots[i].id || !bitwiseEqual(a.slots[i].state, b.slots[i].state)) {
            return false;
        }
    }
    return true;
}

physics::CharacterConfig fpsCharacterConfig()
{
    physics::CharacterConfig c;
    c.walkSpeed = 5.4f;
    c.crouchSpeed = 2.3f;
    c.jumpHeight = 1.05f;
    return c;
}

glm::vec3 pawnFeet(const PawnState& pawn) noexcept
{
    return pawn.motion.position - glm::vec3(0.0f, pawn.motion.currentHeight * 0.5f, 0.0f);
}

glm::vec3 pawnEye(const PawnState& pawn) noexcept
{
    return pawn.motion.position +
           glm::vec3(0.0f, pawn.motion.eyeHeight - pawn.motion.currentHeight * 0.5f, 0.0f);
}

glm::vec3 aimDirection(float yaw, float pitch) noexcept
{
    return directionFromUnits(static_cast<std::uint32_t>(radiansToUnits(yaw)),
                              radiansToUnits(pitch));
}

float crouchAmount(const PawnState& pawn) noexcept
{
    static const physics::CharacterConfig c = fpsCharacterConfig();
    const float range = c.standingEyeHeight - c.crouchedEyeHeight;
    return std::clamp((c.standingEyeHeight - pawn.motion.eyeHeight) / range, 0.0f, 1.0f);
}

float speedFraction(const PawnState& pawn) noexcept
{
    static const physics::CharacterConfig c = fpsCharacterConfig();
    const glm::vec3 v = pawn.motion.velocity;
    return std::clamp(std::sqrt(v.x * v.x + v.z * v.z) / c.walkSpeed, 0.0f, 1.0f);
}

void spawnPawn(PawnState& pawn, physics::CharacterController& controller, const glm::vec3& feet,
               float yaw)
{
    const physics::CharacterConfig c = fpsCharacterConfig();
    physics::CharacterMotion m;
    m.position = feet + glm::vec3(0.0f, c.standingHeight * 0.5f, 0.0f);
    m.currentHeight = c.standingHeight;
    m.eyeHeight = c.standingEyeHeight;
    m.yaw = yaw;
    pawn.motion = m;
    pawn.yaw = yaw;
    pawn.pitch = 0.0f;
    pawn.aimPunch = 0.0f;
    pawn.animPhase = 0.0f;
    pawn.lastButtons = 0;
    pawn.alive = true;
    pawn.activeSlot = pawn.slots[0].id != WeaponId::None ? 0 : 1;
    for (WeaponSlot& s : pawn.slots) {
        s.state.cooldownRemaining = 0.0f;
        s.state.reloading = false;
        s.state.reloadRemaining = 0.0f;
        s.state.burstRemaining = 0;
        s.state.burstTimer = 0.0f;
        s.state.triggerBuffered = false;
    }
    // Restoring validates the state and builds the controller's contacts; the
    // motion itself is defined by data alone, so every endpoint agrees.
    controller.restoreMotion(pawn.motion);
}

PawnStepResult stepPawn(PawnState& pawn, const net::InputCommand& command,
                        physics::CharacterController& controller, float dt)
{
    PawnStepResult result;
    const std::uint16_t buttons = command.buttons;
    const auto pressed = static_cast<std::uint16_t>(static_cast<unsigned>(buttons) &
                                                    ~static_cast<unsigned>(pawn.lastButtons));
    pawn.yaw = net::yawRadians(command.yaw);
    pawn.pitch = net::pitchRadians(command.pitch);
    if (!pawn.alive) {
        pawn.lastButtons = buttons;
        return result;
    }

    // --- Movement (M5-02 CharacterController) ----------------------------
    float sy = 0.0f;
    float cy = 0.0f;
    sinCosUnits(command.yaw, sy, cy);
    const glm::vec3 forwardAxis(-sy, 0.0f, -cy);
    const glm::vec3 rightAxis(cy, 0.0f, -sy);
    glm::vec3 wish(0.0f);
    if (!pawn.frozen) {
        wish = forwardAxis * (static_cast<float>(command.forward) / 127.0f) +
               rightAxis * (static_cast<float>(command.side) / 127.0f);
        const float len2 = glm::dot(wish, wish);
        if (len2 > 1.0f) {
            wish /= std::sqrt(len2);
        }
        float scale = fpsWeapon(pawn.weapon().id).moveSpeedScale;
        if ((buttons & net::button::walk) != 0) {
            scale *= kWalkScale;
        }
        wish *= scale;
    }
    physics::CharacterInput input;
    input.moveDirection = wish;
    input.crouch = (buttons & net::button::crouch) != 0;
    input.jumpPressed = !pawn.frozen && (pressed & net::button::jump) != 0;
    input.jumpHeld = !pawn.frozen && (buttons & net::button::jump) != 0;
    input.yaw = pawn.yaw;
    input.pitch = pawn.pitch;
    result.jumped = input.jumpPressed;
    controller.restoreMotion(pawn.motion);
    controller.update(input, dt);
    pawn.motion = controller.captureMotion();
    pawn.animPhase = advanceLocomotionPhase(pawn.animPhase, speedFraction(pawn), dt);

    // --- Weapons (M5-08 WeaponState) --------------------------------------
    pawn.aimPunch -= pawn.aimPunch * std::min(1.0f, kRecoilRecovery * dt);
    if (pawn.aimPunch < 1.0e-5f) {
        pawn.aimPunch = 0.0f;
    }
    const auto switchTo = [&](std::uint8_t slot) {
        if (pawn.activeSlot == slot || pawn.slots[slot].id == WeaponId::None) {
            return;
        }
        WeaponState& old = pawn.weapon().state;
        old.reloading = false;
        old.reloadRemaining = 0.0f;
        old.triggerBuffered = false;
        pawn.activeSlot = slot;
        WeaponState& now = pawn.weapon().state;
        now.cooldownRemaining = std::max(now.cooldownRemaining, kDeploySeconds);
    };
    if ((pressed & net::button::primary) != 0) {
        switchTo(0);
    } else if ((pressed & net::button::secondary) != 0) {
        switchTo(1);
    }

    WeaponSlot& slot = pawn.weapon();
    if (slot.id != WeaponId::None) {
        WeaponState& w = slot.state;
        updateWeapon(w, dt);
        if ((pressed & net::button::reload) != 0 && startReload(w)) {
            result.reloadStarted = true;
        }
        const bool held = !pawn.frozen && (buttons & net::button::fire) != 0;
        const bool press = !pawn.frozen && (pressed & net::button::fire) != 0;
        if (canFire(w, held, press) && consumeShot(w)) {
            ++pawn.shots;
            const FpsWeaponInfo& info = fpsWeapon(slot.id);
            float spread = info.desc.spreadRadians * (1.0f + 2.5f * speedFraction(pawn));
            if (!pawn.motion.onGround) {
                spread *= 4.0f;
            } else if (pawn.motion.crouching) {
                spread *= 0.75f;
            }
            const std::int32_t pitchU =
                std::clamp<std::int32_t>(command.pitch + radiansToUnits(pawn.aimPunch),
                                         -net::kMaxPitchUnits, net::kMaxPitchUnits);
            const glm::vec3 aim = directionFromUnits(command.yaw, pitchU);
            const glm::vec3 right = glm::normalize(glm::vec3(-aim.z, 0.0f, aim.x));
            const glm::vec3 up = glm::cross(right, aim);
            const glm::vec3 eye = pawnEye(pawn);
            const std::uint32_t pellets = std::max(info.desc.pellets, 1u);
            for (std::uint32_t p = 0; p < pellets; ++p) {
                const float radius = spread * std::sqrt(unitFloat(nextRandom(pawn.rng)));
                float ss = 0.0f;
                float cs = 0.0f;
                sinCosUnits(nextRandom(pawn.rng) >> 16u, ss, cs);
                const glm::vec3 dir =
                    glm::normalize(aim + right * (radius * cs) + up * (radius * ss));
                result.shots.push_back({eye, dir, slot.id, info.desc.range});
            }
            pawn.aimPunch += info.desc.recoilPitch;
        } else if (press && w.ammoInMagazine <= 0) {
            if (startReload(w)) {
                result.reloadStarted = true;
            }
        } else if (press && !w.reloading && w.ammoInMagazine > 0 && w.cooldownRemaining > 0.0f) {
            w.triggerBuffered = true;
        }
    }
    pawn.lastButtons = buttons;
    return result;
}

} // namespace ge::gameplay

namespace ge::net
{

float yawRadians(std::uint16_t yaw) noexcept
{
    return static_cast<float>(yaw) * (2.0f * std::numbers::pi_v<float> / 65536.0f);
}

float pitchRadians(std::int16_t pitch) noexcept
{
    const std::int32_t p = std::clamp<std::int32_t>(pitch, -kMaxPitchUnits, kMaxPitchUnits);
    return static_cast<float>(p) * (2.0f * std::numbers::pi_v<float> / 65536.0f);
}

std::uint16_t yawUnits(float radians) noexcept
{
    if (!std::isfinite(radians)) {
        return 0;
    }
    const double turns = static_cast<double>(radians) / (2.0 * std::numbers::pi);
    const double wrapped = turns - std::floor(turns);
    return static_cast<std::uint16_t>(static_cast<std::uint32_t>(std::lround(wrapped * 65536.0)) &
                                      0xFFFFu);
}

std::int16_t pitchUnits(float radians) noexcept
{
    if (!std::isfinite(radians)) {
        return 0;
    }
    const long u = std::lround(static_cast<double>(radians) * 65536.0 / (2.0 * std::numbers::pi));
    return static_cast<std::int16_t>(std::clamp<long>(u, -kMaxPitchUnits, kMaxPitchUnits));
}

} // namespace ge::net
