// engine/include/gameplay/humanoid.h
// The competitive humanoid: a skeleton posed by procedural locomotion, and the
// animated hitboxes derived from it (M6-05).
//
// Why one rig drives both hit registration and rendering: a shooter is only
// fair when what a player sees is what the server tests. The pose is a pure
// function of replicated state (speed, crouch amount, a locomotion phase and
// the aim pitch), so the server's lag-compensation history and every client's
// rendered body are built from the same joints, and the client draws exactly
// these capsules.
//
// The pose is forward kinematics over procedural joint curves, not the M5 ozz
// AnimationPlayer. The runtime *can* load a cooked animation since R5-01
// (`.geskel`/`.geclip` plus buildSkeletonFromCooked/buildClipFromCooked), but
// hit registration must stay a pure function of replicated state: a clip is not
// reproducible from a snapshot the way these curves are. The visual body can
// migrate to AnimationPlayer without changing this rig.
//
// Model space: feet at the origin, +Y up, facing -Z (the engine convention).
#pragma once

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <array>
#include <cstdint>
#include <optional>

namespace ge::gameplay
{

// Where a bullet landed, which decides the damage multiplier.
enum class HitRegion : std::uint8_t { Head = 0, Chest, Stomach, Arm, Leg, Count };

float hitRegionMultiplier(HitRegion region) noexcept;
const char* hitRegionName(HitRegion region) noexcept;

// A world-space capsule: the segment a..b swept by `radius`.
struct HitCapsule {
    glm::vec3 a{0.0f};
    glm::vec3 b{0.0f};
    float radius = 0.1f;
    HitRegion region = HitRegion::Chest;
};

inline constexpr std::size_t kHumanoidHitboxes = 11;
using HumanoidHitboxes = std::array<HitCapsule, kHumanoidHitboxes>;

// Distance along a normalized ray to the capsule surface, or nullopt.
// An origin inside the capsule reports 0.
std::optional<float> rayCapsule(const glm::vec3& origin, const glm::vec3& direction,
                                const HitCapsule& capsule, float maxDistance) noexcept;

// What the pose depends on. Every field is replicated (quantized for remote
// players), so a client reproduces the server's pose.
struct HumanoidPoseInput {
    glm::vec3 feet{0.0f};       // world-space feet position
    float yaw = 0.0f;           // radians, about +Y, 0 faces -Z
    float pitch = 0.0f;         // radians, + looks up
    float speedFraction = 0.0f; // horizontal speed / run speed, [0, 1]
    float crouchAmount = 0.0f;  // 0 standing .. 1 fully crouched
    float phase = 0.0f;         // locomotion cycle position, [0, 1)
};

enum class HumanoidJoint : std::uint8_t {
    Root = 0,
    Pelvis,
    Spine,
    Chest,
    Neck,
    Head,
    LeftUpperArm,
    LeftForearm,
    LeftHand,
    RightUpperArm,
    RightForearm,
    RightHand,
    LeftThigh,
    LeftShin,
    LeftFoot,
    RightThigh,
    RightShin,
    RightFoot,
    Count,
};
inline constexpr std::size_t kHumanoidJoints = static_cast<std::size_t>(HumanoidJoint::Count);

struct HumanoidPose {
    std::array<glm::vec3, kHumanoidJoints> joints{}; // world-space joint positions
    std::array<glm::quat, kHumanoidJoints> rotations{};
    HumanoidHitboxes hitboxes{};
};

// Seconds per locomotion cycle at full speed. The phase advances by
// speedFraction / cycleSeconds per second.
inline constexpr float kLocomotionCycleSeconds = 0.70f;

// Advances a locomotion phase by `dt` seconds. Deterministic: the server calls
// this per tick and replicates the result.
float advanceLocomotionPhase(float phase, float speedFraction, float dt) noexcept;

// Evaluates the pose and its world-space hitboxes.
HumanoidPose poseHumanoid(const HumanoidPoseInput& input);

// The world-space eye position the pose implies (head joint plus offset), so
// bots aim at the same head the server tests.
glm::vec3 humanoidHeadCenter(const HumanoidPose& pose) noexcept;

} // namespace ge::gameplay
