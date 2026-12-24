// engine/src/gameplay/humanoid.cpp
// Procedural humanoid locomotion and the hitboxes it implies (M6-05).
#include "gameplay/humanoid.h"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace ge::gameplay
{
namespace
{

constexpr float kTwoPi = 2.0f * std::numbers::pi_v<float>;

struct JointDef {
    HumanoidJoint parent;
    glm::vec3 offset; // in the parent's frame, rest pose
};

using J = HumanoidJoint;
constexpr std::array<JointDef, kHumanoidJoints> kJoints{{
    {J::Root, {0.0f, 0.0f, 0.0f}},            // Root (its own parent; ignored)
    {J::Root, {0.0f, 0.98f, 0.0f}},           // Pelvis
    {J::Pelvis, {0.0f, 0.14f, 0.0f}},         // Spine
    {J::Spine, {0.0f, 0.24f, 0.0f}},          // Chest
    {J::Chest, {0.0f, 0.22f, 0.0f}},          // Neck
    {J::Neck, {0.0f, 0.10f, 0.0f}},           // Head
    {J::Chest, {-0.19f, 0.16f, 0.0f}},        // LeftUpperArm
    {J::LeftUpperArm, {0.0f, -0.29f, 0.0f}},  // LeftForearm
    {J::LeftForearm, {0.0f, -0.27f, 0.0f}},   // LeftHand
    {J::Chest, {0.19f, 0.16f, 0.0f}},         // RightUpperArm
    {J::RightUpperArm, {0.0f, -0.29f, 0.0f}}, // RightForearm
    {J::RightForearm, {0.0f, -0.27f, 0.0f}},  // RightHand
    {J::Pelvis, {-0.10f, -0.04f, 0.0f}},      // LeftThigh
    {J::LeftThigh, {0.0f, -0.45f, 0.0f}},     // LeftShin
    {J::LeftShin, {0.0f, -0.45f, 0.0f}},      // LeftFoot
    {J::Pelvis, {0.10f, -0.04f, 0.0f}},       // RightThigh
    {J::RightThigh, {0.0f, -0.45f, 0.0f}},    // RightShin
    {J::RightShin, {0.0f, -0.45f, 0.0f}},     // RightFoot
}};

// One clip sample: a bend about the local X axis per joint (positive swings a
// hanging limb forward, towards -Z, and tips an upright segment backwards),
// a roll about Z for the arms, and the pelvis height offset.
struct ClipPose {
    std::array<float, kHumanoidJoints> bend{};
    float leftArmRoll = 0.0f;
    float rightArmRoll = 0.0f;
    float pelvisDrop = 0.0f;
};

void holdWeapon(ClipPose& p)
{
    p.bend[static_cast<std::size_t>(J::RightUpperArm)] = 0.95f;
    p.bend[static_cast<std::size_t>(J::RightForearm)] = 0.85f;
    p.bend[static_cast<std::size_t>(J::LeftUpperArm)] = 1.15f;
    p.bend[static_cast<std::size_t>(J::LeftForearm)] = 0.55f;
    p.leftArmRoll = 0.32f;
    p.rightArmRoll = -0.30f;
}

ClipPose idlePose()
{
    ClipPose p;
    holdWeapon(p);
    p.bend[static_cast<std::size_t>(J::Chest)] = -0.05f;
    p.bend[static_cast<std::size_t>(J::Head)] = 0.05f;
    return p;
}

ClipPose runPose(float phase)
{
    ClipPose p;
    holdWeapon(p);
    const float s = std::sin(kTwoPi * phase);
    const float c = std::cos(kTwoPi * phase);
    p.pelvisDrop = 0.035f * (0.5f + 0.5f * std::cos(2.0f * kTwoPi * phase));
    p.bend[static_cast<std::size_t>(J::Chest)] = -0.12f;
    p.bend[static_cast<std::size_t>(J::Head)] = 0.10f;
    p.bend[static_cast<std::size_t>(J::LeftThigh)] = 0.60f * s;
    p.bend[static_cast<std::size_t>(J::RightThigh)] = -0.60f * s;
    p.bend[static_cast<std::size_t>(J::LeftShin)] = -0.20f - 0.60f * std::max(0.0f, c);
    p.bend[static_cast<std::size_t>(J::RightShin)] = -0.20f - 0.60f * std::max(0.0f, -c);
    return p;
}

ClipPose crouchPose()
{
    ClipPose p;
    holdWeapon(p);
    p.pelvisDrop = 0.40f;
    p.bend[static_cast<std::size_t>(J::Chest)] = -0.35f;
    p.bend[static_cast<std::size_t>(J::Head)] = 0.30f;
    p.bend[static_cast<std::size_t>(J::LeftThigh)] = 1.40f;
    p.bend[static_cast<std::size_t>(J::RightThigh)] = 1.40f;
    p.bend[static_cast<std::size_t>(J::LeftShin)] = -1.75f;
    p.bend[static_cast<std::size_t>(J::RightShin)] = -1.75f;
    return p;
}

ClipPose crouchWalkPose(float phase)
{
    ClipPose p = crouchPose();
    const float s = std::sin(kTwoPi * phase);
    p.bend[static_cast<std::size_t>(J::LeftThigh)] += 0.25f * s;
    p.bend[static_cast<std::size_t>(J::RightThigh)] -= 0.25f * s;
    p.bend[static_cast<std::size_t>(J::LeftShin)] -= 0.15f * std::max(0.0f, s);
    p.bend[static_cast<std::size_t>(J::RightShin)] -= 0.15f * std::max(0.0f, -s);
    return p;
}

void accumulate(ClipPose& out, const ClipPose& in, float w)
{
    for (std::size_t i = 0; i < kHumanoidJoints; ++i) {
        out.bend[i] += in.bend[i] * w;
    }
    out.leftArmRoll += in.leftArmRoll * w;
    out.rightArmRoll += in.rightArmRoll * w;
    out.pelvisDrop += in.pelvisDrop * w;
}

float sanitize(float v, float lo, float hi, float fallback)
{
    return std::isfinite(v) ? std::clamp(v, lo, hi) : fallback;
}

} // namespace

float hitRegionMultiplier(HitRegion region) noexcept
{
    switch (region) {
    case HitRegion::Head:
        return 4.0f;
    case HitRegion::Chest:
        return 1.0f;
    case HitRegion::Stomach:
        return 1.25f;
    case HitRegion::Arm:
        return 1.0f;
    case HitRegion::Leg:
        return 0.75f;
    case HitRegion::Count:
        break;
    }
    return 1.0f;
}

const char* hitRegionName(HitRegion region) noexcept
{
    switch (region) {
    case HitRegion::Head:
        return "head";
    case HitRegion::Chest:
        return "chest";
    case HitRegion::Stomach:
        return "stomach";
    case HitRegion::Arm:
        return "arm";
    case HitRegion::Leg:
        return "leg";
    case HitRegion::Count:
        break;
    }
    return "unknown";
}

std::optional<float> rayCapsule(const glm::vec3& origin, const glm::vec3& d,
                                const HitCapsule& capsule, float maxDistance) noexcept
{
    const float r = capsule.radius;
    const glm::vec3 ba = capsule.b - capsule.a;
    const glm::vec3 oa = origin - capsule.a;
    const float baba = glm::dot(ba, ba);

    // Inside test: distance from the origin to the segment.
    {
        const float t = baba > 0.0f ? std::clamp(glm::dot(oa, ba) / baba, 0.0f, 1.0f) : 0.0f;
        const glm::vec3 closest = capsule.a + ba * t;
        if (glm::dot(origin - closest, origin - closest) <= r * r) {
            return 0.0f;
        }
    }

    float best = -1.0f;
    if (baba > 1.0e-12f) {
        const float bard = glm::dot(ba, d);
        const float baoa = glm::dot(ba, oa);
        const float rdoa = glm::dot(d, oa);
        const float oaoa = glm::dot(oa, oa);
        const float a = baba - bard * bard;
        const float b = baba * rdoa - baoa * bard;
        const float c = baba * oaoa - baoa * baoa - r * r * baba;
        const float h = b * b - a * c;
        if (h >= 0.0f && a > 1.0e-12f) {
            const float t = (-b - std::sqrt(h)) / a;
            const float y = baoa + t * bard;
            if (y > 0.0f && y < baba && t >= 0.0f) {
                best = t;
            }
        }
    }
    // The two hemispherical caps (or the whole capsule when a == b).
    const auto sphere = [&](const glm::vec3& centre) {
        const glm::vec3 oc = origin - centre;
        const float b = glm::dot(d, oc);
        const float c = glm::dot(oc, oc) - r * r;
        const float h = b * b - c;
        if (h < 0.0f) {
            return;
        }
        const float t = -b - std::sqrt(h);
        if (t >= 0.0f && (best < 0.0f || t < best)) {
            best = t;
        }
    };
    sphere(capsule.a);
    sphere(capsule.b);
    if (best < 0.0f || best > maxDistance) {
        return std::nullopt;
    }
    return best;
}

float advanceLocomotionPhase(float phase, float speedFraction, float dt) noexcept
{
    const float speed = sanitize(speedFraction, 0.0f, 1.5f, 0.0f);
    float next = sanitize(phase, 0.0f, 1.0f, 0.0f) + speed * dt / kLocomotionCycleSeconds;
    next -= std::floor(next);
    return next >= 1.0f ? 0.0f : next;
}

HumanoidPose poseHumanoid(const HumanoidPoseInput& in)
{
    const float w = sanitize(in.speedFraction, 0.0f, 1.0f, 0.0f);
    const float c = sanitize(in.crouchAmount, 0.0f, 1.0f, 0.0f);
    const float phase = sanitize(in.phase, 0.0f, 1.0f, 0.0f);
    const float pitch = sanitize(in.pitch, -1.55f, 1.55f, 0.0f);
    const float yaw = std::isfinite(in.yaw) ? in.yaw : 0.0f;

    ClipPose blended;
    accumulate(blended, idlePose(), (1.0f - w) * (1.0f - c));
    accumulate(blended, runPose(phase), w * (1.0f - c));
    accumulate(blended, crouchPose(), (1.0f - w) * c);
    accumulate(blended, crouchWalkPose(phase), w * c);
    // The aim: the upper body follows the pitch, the head takes the rest.
    blended.bend[static_cast<std::size_t>(J::Chest)] += pitch * 0.45f;
    blended.bend[static_cast<std::size_t>(J::Neck)] += pitch * 0.25f;
    blended.bend[static_cast<std::size_t>(J::Head)] += pitch * 0.30f;

    HumanoidPose pose;
    const glm::quat root = glm::angleAxis(yaw, glm::vec3(0.0f, 1.0f, 0.0f));
    pose.rotations[0] = root;
    pose.joints[0] = in.feet;
    const glm::vec3 xAxis(1.0f, 0.0f, 0.0f);
    const glm::vec3 zAxis(0.0f, 0.0f, 1.0f);
    for (std::size_t i = 1; i < kHumanoidJoints; ++i) {
        const auto parent = static_cast<std::size_t>(kJoints[i].parent);
        glm::vec3 offset = kJoints[i].offset;
        if (i == static_cast<std::size_t>(J::Pelvis)) {
            offset.y -= blended.pelvisDrop;
        }
        glm::quat local = glm::angleAxis(blended.bend[i], xAxis);
        if (i == static_cast<std::size_t>(J::LeftUpperArm)) {
            local = glm::angleAxis(blended.leftArmRoll, zAxis) * local;
        } else if (i == static_cast<std::size_t>(J::RightUpperArm)) {
            local = glm::angleAxis(blended.rightArmRoll, zAxis) * local;
        }
        pose.joints[i] = pose.joints[parent] + pose.rotations[parent] * offset;
        pose.rotations[i] = pose.rotations[parent] * local;
    }

    const auto at = [&](J j) { return pose.joints[static_cast<std::size_t>(j)]; };
    const glm::quat headRot = pose.rotations[static_cast<std::size_t>(J::Head)];
    const glm::vec3 headUp = headRot * glm::vec3(0.0f, 1.0f, 0.0f);
    pose.hitboxes = {{
        {at(J::Head) + headUp * 0.03f, at(J::Head) + headUp * 0.15f, 0.11f, HitRegion::Head},
        {at(J::Chest), at(J::Neck), 0.17f, HitRegion::Chest},
        {at(J::Pelvis), at(J::Chest), 0.16f, HitRegion::Stomach},
        {at(J::LeftUpperArm), at(J::LeftForearm), 0.055f, HitRegion::Arm},
        {at(J::LeftForearm), at(J::LeftHand), 0.05f, HitRegion::Arm},
        {at(J::RightUpperArm), at(J::RightForearm), 0.055f, HitRegion::Arm},
        {at(J::RightForearm), at(J::RightHand), 0.05f, HitRegion::Arm},
        {at(J::LeftThigh), at(J::LeftShin), 0.085f, HitRegion::Leg},
        {at(J::LeftShin), at(J::LeftFoot), 0.065f, HitRegion::Leg},
        {at(J::RightThigh), at(J::RightShin), 0.085f, HitRegion::Leg},
        {at(J::RightShin), at(J::RightFoot), 0.065f, HitRegion::Leg},
    }};
    return pose;
}

glm::vec3 humanoidHeadCenter(const HumanoidPose& pose) noexcept
{
    const HitCapsule& head = pose.hitboxes[0];
    return (head.a + head.b) * 0.5f;
}

} // namespace ge::gameplay
