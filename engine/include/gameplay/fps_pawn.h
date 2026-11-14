// engine/include/gameplay/fps_pawn.h
// The Capstone A pawn step, shared verbatim by the dedicated server and the
// predicting client (M6-04, M6-08).
//
// A step takes the pawn's full predicted state and one InputCommand and
// produces the next state plus the shots it fired. Movement is the M5 Jolt
// CharacterController (restore -> update -> capture, so it is a pure function
// of state, command and the static map world), and weapons are M5
// WeaponStates driven by updateWeapon / canFire / consumeShot / startReload.
// Because the server and the client run this same function from the same
// state, a client prediction that differs from the authoritative result is a
// real desynchronization, and is counted as one.
#pragma once

#include "gameplay/gameplay_types.h"
#include "gameplay/weapons.h"
#include "net/protocol.h"
#include "physics/character_controller.h"

#include <array>
#include <cstdint>
#include <vector>

namespace ge::gameplay
{

enum class WeaponId : std::uint8_t { None = 0, Pistol, Smg, Rifle, Shotgun, Count };

struct FpsWeaponInfo {
    WeaponId id = WeaponId::None;
    const char* name = "";
    std::int32_t price = 0;
    std::int32_t killReward = 300;
    float moveSpeedScale = 1.0f; // carried weapon slows the player
    bool primary = true;
    WeaponDesc desc;
};

// The fixed Capstone A arsenal. Descriptions start from the M5 defaults
// (makeRifle / makePistol / makeShotgun) and are tuned for 5v5.
const FpsWeaponInfo& fpsWeapon(WeaponId id);
WeaponId weaponFromName(std::string_view name) noexcept;
inline constexpr std::int32_t kArmorPrice = 650;
inline constexpr std::int32_t kMaxMoney = 16000;

struct WeaponSlot {
    WeaponId id = WeaponId::None;
    WeaponState state; // M5 runtime state; state.desc mirrors fpsWeapon(id).desc
};
WeaponSlot makeWeaponSlot(WeaponId id);

// Everything a step reads and writes. Replicated bit-exactly to the owning
// client, which is what lets it predict exactly.
struct PawnState {
    physics::CharacterMotion motion;
    float yaw = 0.0f;      // radians, from the last command
    float pitch = 0.0f;    // radians, from the last command
    float aimPunch = 0.0f; // recoil kick on top of pitch, decays
    float animPhase = 0.0f;
    std::array<WeaponSlot, 2> slots{}; // 0 primary, 1 secondary
    std::uint8_t activeSlot = 1;
    std::uint16_t lastButtons = 0;
    std::uint32_t shots = 0; // shots fired since spawn (drives remote effects)
    std::uint32_t rng = 1;   // spread RNG, advanced per pellet
    bool alive = false;
    bool frozen = false; // buy-time freeze: may look, may not move or fire

    WeaponSlot& weapon() noexcept
    {
        return slots[activeSlot < 2 ? activeSlot : 1];
    }
    const WeaponSlot& weapon() const noexcept
    {
        return slots[activeSlot < 2 ? activeSlot : 1];
    }
};

// Bitwise equality, the prediction-error test.
bool bitwiseEqual(const PawnState& a, const PawnState& b) noexcept;
bool bitwiseEqual(const WeaponState& a, const WeaponState& b) noexcept;

// One fired pellet: where it starts and where it goes.
struct PawnShot {
    glm::vec3 origin{0.0f};
    glm::vec3 direction{0.0f, 0.0f, -1.0f};
    WeaponId weapon = WeaponId::None;
    float range = 100.0f;
};

struct PawnStepResult {
    std::vector<PawnShot> shots;
    bool jumped = false;
    bool reloadStarted = false;
};

// The character tuning every pawn uses (server and client must agree).
physics::CharacterConfig fpsCharacterConfig();

// Places a fresh pawn at a spawn: full motion reset, starting loadout kept.
void spawnPawn(PawnState& pawn, physics::CharacterController& controller, const glm::vec3& feet,
               float yaw);

// The shared step. `dt` is one server tick. `controller` is a scratch
// controller in a world holding only the static map; its previous state is
// irrelevant because the step restores `pawn.motion` first.
PawnStepResult stepPawn(PawnState& pawn, const net::InputCommand& command,
                        physics::CharacterController& controller, float dt);

// Eye position and aim direction (pitch + recoil) of a pawn.
glm::vec3 pawnFeet(const PawnState& pawn) noexcept;
glm::vec3 pawnEye(const PawnState& pawn) noexcept;
glm::vec3 aimDirection(float yaw, float pitch) noexcept;
// 0 standing .. 1 crouched, derived from the eye height.
float crouchAmount(const PawnState& pawn) noexcept;
float speedFraction(const PawnState& pawn) noexcept;

} // namespace ge::gameplay
