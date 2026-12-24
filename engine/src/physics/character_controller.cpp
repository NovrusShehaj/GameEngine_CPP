// engine/src/physics/character_controller.cpp
// Jolt CharacterVirtual-driven first-person character (M5-02).
//
// The movement model, in order, per fixed step:
//   1. Resolve the desired horizontal velocity from the input, using
//      acceleration on the ground and a reduced air acceleration in the air.
//   2. Apply gravity, with a heavier fall than rise so the jump does not float.
//   3. Resolve the jump: coyote time and a jump buffer mean a press a frame
//      early or late still fires, which is what makes the control feel
//      responsive rather than exact.
//   4. Hand the velocity to CharacterVirtual::ExtendedUpdate, which does the
//      swept move, step-up, stick-to-floor and slope handling.
//   5. Read back the ground state and position.
//
// Crouch changes the capsule height through SetShape, which is why it can fail:
// standing up under a low ceiling must be refused, not forced.
#include "physics/character_controller.h"

#include "core/log.h"
#include "physics/physics_world.h"

#include <Jolt/Jolt.h>

#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyFilter.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/ObjectLayer.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/PhysicsSystem.h>

#include <algorithm>
#include <bit>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <utility>

JPH_SUPPRESS_WARNINGS

namespace ge::physics
{
namespace
{

// Jolt objects are intrusively reference counted: the returned Ref owns the
// new object and frees it when the last reference goes.
template <class T, class... Args>
JPH::Ref<T> makeRef(Args&&... args)
{
    return JPH::Ref<T>(
        new T(std::forward<Args>(args)...)); // NOLINT(cppcoreguidelines-owning-memory)
}

// The character's object layer filter: it collides with everything its mask
// allows. Triggers are included so a trigger volume can detect the character;
// sensors are excluded because they are gameplay-only volumes.
class CharacterObjectLayerFilter final : public JPH::ObjectLayerFilter
{
public:
    explicit CharacterObjectLayerFilter(LayerMask mask) : m_mask(mask) {}

    bool ShouldCollide(JPH::ObjectLayer inLayer) const override
    {
        return (m_mask & layerBit(static_cast<std::uint8_t>(inLayer))) != 0;
    }

private:
    LayerMask m_mask;
};

// Characters never collide with themselves, and they ignore sensor bodies.
class CharacterBodyFilter final : public JPH::BodyFilter
{
public:
    bool ShouldCollide(const JPH::BodyID& inBodyID) const override
    {
        (void)inBodyID;
        return true;
    }

    bool ShouldCollideLocked(const JPH::Body& inBody) const override
    {
        return !inBody.IsSensor();
    }
};

// Broadphase filter: the character only needs the moving tree and the static
// tree, so everything is allowed here and the object-layer filter narrows it.
class CharacterBroadPhaseFilter final : public JPH::BroadPhaseLayerFilter
{
public:
    bool ShouldCollide(JPH::BroadPhaseLayer inLayer) const override
    {
        (void)inLayer;
        return true;
    }
};

// Penetration budget for a stance change. The character keeps this much gap
// from the geometry it stands on, so a zero budget would reject every switch.
inline constexpr float kShapeSwitchPenetration = 0.05f;

float capsuleHalfHeightOf(float totalHeight, float radius)
{
    // Jolt's capsule is a cylinder of half-height h with two hemispherical caps
    // of `radius`, so total height = 2*(h + radius).
    return std::max(0.0f, (totalHeight * 0.5f) - radius);
}

JPH::Vec3 toJolt(const glm::vec3& v)
{
    return JPH::Vec3(v.x, v.y, v.z);
}

JPH::RVec3 toJoltR(const glm::dvec3& v)
{
    return JPH::RVec3(static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z));
}

glm::vec3 toGlm(JPH::Vec3Arg v)
{
    return glm::vec3(v.GetX(), v.GetY(), v.GetZ());
}

glm::dvec3 toGlmR(JPH::RVec3Arg v)
{
    return glm::dvec3(v.GetX(), v.GetY(), v.GetZ());
}

JPH::Quat yawToQuat(float yawRadians)
{
    return JPH::Quat::sRotation(JPH::Vec3::sAxisY(), yawRadians);
}

// Jolt's CharacterVirtual::SetShape swaps the shape without moving the
// character, and the capsule's origin is its centre. Growing from crouched to
// standing would therefore push the capsule *down* through the floor by half the
// height difference, and the penetration check would refuse the switch. Keeping
// the feet planted is what makes a stance change behave like a real crouch.
void setStanceKeepingFeet(JPH::CharacterVirtual& character, const JPH::Shape* shape,
                          float oldHeight, float newHeight)
{
    const JPH::RVec3 before = character.GetPosition();
    const float feetY = before.GetY() - (oldHeight * 0.5f);
    character.SetPosition(JPH::RVec3(before.GetX(), feetY + (newHeight * 0.5f), before.GetZ()));
    (void)shape;
}

} // namespace

struct CharacterController::Impl {
    JPH::TempAllocatorImpl tempAllocator{std::size_t{4} * 1024 * 1024};
    JPH::PhysicsSystem* system = nullptr;
    JPH::Ref<JPH::CharacterVirtual> character;
    JPH::RefConst<JPH::Shape> standingShape;
    JPH::RefConst<JPH::Shape> crouchedShape;
    CharacterBroadPhaseFilter broadPhaseFilter;
    CharacterBodyFilter bodyFilter;
};

CharacterController::CharacterController(PhysicsWorld& world, const CharacterConfig& config)
    : m_config(config), m_currentHeight(config.standingHeight)
{
    m_impl = std::make_unique<Impl>();
    m_impl->system = static_cast<JPH::PhysicsSystem*>(world.joltSystemOpaque());
    if (m_impl->system == nullptr) {
        GE_LOG_ERROR("CharacterController: physics world has no Jolt system");
        return;
    }

    m_config.radius = std::max(m_config.radius, 0.05f);
    m_config.standingHeight = std::max(m_config.standingHeight, m_config.radius * 2.0f + 0.1f);
    m_config.crouchedHeight = glm::clamp(m_config.crouchedHeight, m_config.radius * 2.0f + 0.05f,
                                         m_config.standingHeight);

    m_impl->standingShape = makeRef<JPH::CapsuleShape>(
        capsuleHalfHeightOf(m_config.standingHeight, m_config.radius), m_config.radius);
    m_impl->crouchedShape = makeRef<JPH::CapsuleShape>(
        capsuleHalfHeightOf(m_config.crouchedHeight, m_config.radius), m_config.radius);

    m_state.eyeHeight = m_config.standingEyeHeight;
    m_currentHeight = m_config.standingHeight;
}

CharacterController::~CharacterController() = default;

bool CharacterController::spawn(const glm::dvec3& feetPosition, float yawRadians)
{
    if (m_impl == nullptr || m_impl->system == nullptr) {
        return false;
    }

    JPH::CharacterVirtualSettings settings;
    settings.mMaxSlopeAngle = glm::radians(m_config.maxSlopeDegrees);
    settings.mShape = m_impl->standingShape;
    settings.mMass = m_config.mass;
    settings.mMaxStrength = m_config.maxPushStrength;
    settings.mBackFaceMode = JPH::EBackFaceMode::CollideWithBackFaces;
    // A slightly generous predictive distance keeps the capsule from catching
    // on the seams between static mesh triangles.
    settings.mPredictiveContactDistance = 0.1f;
    settings.mCharacterPadding = 0.02f;

    // The capsule's origin is its centre, so the feet are half a height below.
    const glm::dvec3 centre =
        feetPosition + glm::dvec3(0.0, static_cast<double>(m_config.standingHeight) * 0.5, 0.0);

    m_impl->character = makeRef<JPH::CharacterVirtual>(&settings, toJoltR(centre),
                                                       yawToQuat(yawRadians), m_impl->system);
    m_spawned = true;
    m_yaw = yawRadians;
    m_verticalVelocity = 0.0f;
    m_timeSinceGrounded = 0.0f;
    m_jumpBufferRemaining = 0.0f;
    m_currentHeight = m_config.standingHeight;

    m_state.position = centre;
    m_state.rotation = glm::quat(glm::vec3(0.0f, yawRadians, 0.0f));
    m_state.velocity = glm::vec3(0.0f);
    m_state.eyeHeight = m_config.standingEyeHeight;
    m_state.onGround = false;
    m_state.crouching = false;
    m_state.jumping = false;
    m_state.groundNormal = glm::vec3(0.0f, 1.0f, 0.0f);
    m_state.groundBodyId = 0;
    m_state.horizontalSpeed = 0.0f;

    // Populate the ground state immediately so the first frame's camera and
    // footstep logic are not one step behind.
    const CharacterObjectLayerFilter layerFilter(m_collisionMask);
    m_impl->character->RefreshContacts(m_impl->broadPhaseFilter, layerFilter, m_impl->bodyFilter,
                                       JPH::ShapeFilter(), m_impl->tempAllocator);
    return true;
}

void CharacterController::setConfig(const CharacterConfig& config)
{
    m_config = config;
    m_config.radius = std::max(m_config.radius, 0.05f);
    if (m_impl != nullptr && m_impl->character != nullptr) {
        m_impl->character->SetMaxSlopeAngle(glm::radians(m_config.maxSlopeDegrees));
        m_impl->character->SetMass(m_config.mass);
        m_impl->character->SetMaxStrength(m_config.maxPushStrength);
    }
}

void CharacterController::setLayer(ObjectLayer layer, LayerMask mask)
{
    m_layer = layer;
    m_collisionMask = mask;
}

float CharacterController::capsuleHeight() const noexcept
{
    return m_currentHeight;
}

glm::dvec3 CharacterController::eyePosition() const
{
    return m_state.position + glm::dvec3(0.0,
                                         static_cast<double>(m_state.eyeHeight) -
                                             static_cast<double>(m_currentHeight * 0.5f),
                                         0.0);
}

glm::vec3 CharacterController::eyePositionRelative() const
{
    // Camera-relative: the renderer subtracts the camera origin, so the eye is
    // the origin and this is the offset from the capsule centre. Kept as a
    // separate call because a caller that already has the camera origin wants
    // the world position instead.
    return glm::vec3(0.0f, m_state.eyeHeight - (m_currentHeight * 0.5f), 0.0f);
}

void CharacterController::teleport(const glm::dvec3& feetPosition, bool keepVelocity)
{
    if (!m_spawned || m_impl->character == nullptr) {
        return;
    }
    const glm::dvec3 centre =
        feetPosition + glm::dvec3(0.0, static_cast<double>(m_currentHeight) * 0.5, 0.0);
    m_impl->character->SetPosition(toJoltR(centre));
    if (!keepVelocity) {
        m_impl->character->SetLinearVelocity(JPH::Vec3::sZero());
        m_verticalVelocity = 0.0f;
        m_state.velocity = glm::vec3(0.0f);
        m_state.horizontalSpeed = 0.0f;
        m_state.jumping = false;
    }
    m_state.position = centre;
    m_timeSinceGrounded = 0.0f;

    const CharacterObjectLayerFilter layerFilter(m_collisionMask);
    m_impl->character->RefreshContacts(m_impl->broadPhaseFilter, layerFilter, m_impl->bodyFilter,
                                       JPH::ShapeFilter(), m_impl->tempAllocator);
}

void CharacterController::shiftOrigin(const glm::dvec3& delta)
{
    if (!m_spawned || m_impl == nullptr || m_impl->character == nullptr ||
        delta == glm::dvec3(0.0)) {
        return;
    }
    const JPH::RVec3 current = m_impl->character->GetPosition();
    const glm::dvec3 shifted = glm::dvec3(current.GetX(), current.GetY(), current.GetZ()) - delta;
    m_impl->character->SetPosition(toJoltR(shifted));
    m_state.position = shifted;
    const CharacterObjectLayerFilter layerFilter(m_collisionMask);
    m_impl->character->RefreshContacts(m_impl->broadPhaseFilter, layerFilter, m_impl->bodyFilter,
                                       JPH::ShapeFilter(), m_impl->tempAllocator);
}

bool bitwiseEqual(const CharacterMotion& a, const CharacterMotion& b) noexcept
{
    const auto same = [](float x, float y) {
        return std::bit_cast<std::uint32_t>(x) == std::bit_cast<std::uint32_t>(y);
    };
    const auto same3 = [&](const glm::vec3& x, const glm::vec3& y) {
        return same(x.x, y.x) && same(x.y, y.y) && same(x.z, y.z);
    };
    return same3(a.position, b.position) && same3(a.velocity, b.velocity) &&
           same3(a.joltVelocity, b.joltVelocity) && same(a.verticalVelocity, b.verticalVelocity) &&
           same(a.timeSinceGrounded, b.timeSinceGrounded) &&
           same(a.jumpBufferRemaining, b.jumpBufferRemaining) &&
           same(a.currentHeight, b.currentHeight) && same(a.eyeHeight, b.eyeHeight) &&
           same(a.yaw, b.yaw) && a.onGround == b.onGround && a.onSteepSlope == b.onSteepSlope &&
           a.crouching == b.crouching && a.jumping == b.jumping && a.sprinting == b.sprinting &&
           a.jumpHeldLastStep == b.jumpHeldLastStep;
}

CharacterMotion CharacterController::captureMotion() const
{
    CharacterMotion m;
    if (m_impl != nullptr && m_impl->character != nullptr) {
        const JPH::RVec3 p = m_impl->character->GetPosition();
        m.position = glm::vec3(static_cast<float>(p.GetX()), static_cast<float>(p.GetY()),
                               static_cast<float>(p.GetZ()));
        m.joltVelocity = toGlm(m_impl->character->GetLinearVelocity());
    }
    m.velocity = m_state.velocity;
    m.verticalVelocity = m_verticalVelocity;
    m.timeSinceGrounded = m_timeSinceGrounded;
    m.jumpBufferRemaining = m_jumpBufferRemaining;
    m.currentHeight = m_currentHeight;
    m.eyeHeight = m_state.eyeHeight;
    m.yaw = m_yaw;
    m.onGround = m_state.onGround;
    m.onSteepSlope = m_state.onSteepSlope;
    m.crouching = m_state.crouching;
    m.jumping = m_state.jumping;
    m.sprinting = m_state.sprinting;
    m.jumpHeldLastStep = m_jumpHeldLastStep;
    return m;
}

bool CharacterController::restoreMotion(const CharacterMotion& m)
{
    if (!m_spawned || m_impl == nullptr || m_impl->character == nullptr) {
        return false;
    }
    const auto finite3 = [](const glm::vec3& v) {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    };
    if (!finite3(m.position) || !finite3(m.velocity) || !finite3(m.joltVelocity) ||
        !std::isfinite(m.verticalVelocity) || !std::isfinite(m.timeSinceGrounded) ||
        !std::isfinite(m.jumpBufferRemaining) || !std::isfinite(m.eyeHeight) ||
        !std::isfinite(m.yaw)) {
        return false;
    }
    // The height is one of the two stance heights, matching the shape.
    const float expectedHeight = m.crouching ? m_config.crouchedHeight : m_config.standingHeight;
    if (std::bit_cast<std::uint32_t>(m.currentHeight) !=
        std::bit_cast<std::uint32_t>(expectedHeight)) {
        return false;
    }

    // FLT_MAX skips the penetration test: this is a restore, not a transition,
    // and the state was produced by a step that already validated it.
    const CharacterObjectLayerFilter layerFilter(m_collisionMask);
    m_impl->character->SetShape(m.crouching ? m_impl->crouchedShape : m_impl->standingShape,
                                FLT_MAX, m_impl->broadPhaseFilter, layerFilter, m_impl->bodyFilter,
                                JPH::ShapeFilter(), m_impl->tempAllocator);
    m_impl->character->SetPosition(JPH::RVec3(m.position.x, m.position.y, m.position.z));
    m_impl->character->SetRotation(yawToQuat(m.yaw));
    m_impl->character->SetLinearVelocity(toJolt(m.joltVelocity));
    // The contact set drives CancelVelocityTowardsSteepSlopes and the ground
    // test at the start of the next step, so it is rebuilt here from the
    // restored position on both endpoints.
    m_impl->character->RefreshContacts(m_impl->broadPhaseFilter, layerFilter, m_impl->bodyFilter,
                                       JPH::ShapeFilter(), m_impl->tempAllocator);

    m_verticalVelocity = m.verticalVelocity;
    m_timeSinceGrounded = m.timeSinceGrounded;
    m_jumpBufferRemaining = m.jumpBufferRemaining;
    m_currentHeight = m.currentHeight;
    m_jumpHeldLastStep = m.jumpHeldLastStep;
    m_yaw = m.yaw;
    m_state.position = glm::dvec3(m.position);
    m_state.rotation = glm::quat(glm::vec3(0.0f, m.yaw, 0.0f));
    m_state.velocity = m.velocity;
    m_state.eyeHeight = m.eyeHeight;
    m_state.onGround = m.onGround;
    m_state.onSteepSlope = m.onSteepSlope;
    m_state.crouching = m.crouching;
    m_state.jumping = m.jumping;
    m_state.sprinting = m.sprinting;
    m_state.horizontalSpeed = std::sqrt(m.velocity.x * m.velocity.x + m.velocity.z * m.velocity.z);
    return true;
}

bool CharacterController::canStandUp() const
{
    if (m_impl == nullptr || m_impl->character == nullptr || !m_spawned) {
        return false;
    }
    // Test the standing capsule in place. The penetration budget is the
    // character's own padding: a strictly-zero budget rejects every switch,
    // because the capsule always keeps that gap from the geometry it rests on.
    // Anything deeper than the padding means a ceiling is genuinely in the way.
    const CharacterObjectLayerFilter layerFilter(m_collisionMask);
    const float oldHeight = m_currentHeight;
    setStanceKeepingFeet(*m_impl->character, m_impl->standingShape, oldHeight,
                         m_config.standingHeight);
    const bool canStand = m_impl->character->SetShape(
        m_impl->standingShape, kShapeSwitchPenetration, m_impl->broadPhaseFilter, layerFilter,
        m_impl->bodyFilter, JPH::ShapeFilter(), m_impl->tempAllocator);
    if (canStand) {
        // Restore the crouched state: this is a query, not a transition.
        setStanceKeepingFeet(*m_impl->character, m_impl->crouchedShape, m_config.standingHeight,
                             oldHeight);
        m_impl->character->SetShape(m_impl->crouchedShape, kShapeSwitchPenetration,
                                    m_impl->broadPhaseFilter, layerFilter, m_impl->bodyFilter,
                                    JPH::ShapeFilter(), m_impl->tempAllocator);
    } else {
        setStanceKeepingFeet(*m_impl->character, m_impl->crouchedShape, m_config.standingHeight,
                             oldHeight);
    }
    return canStand;
}

void CharacterController::update(const CharacterInput& input, float fixedDelta)
{
    if (!m_spawned || m_impl == nullptr || m_impl->character == nullptr) {
        return;
    }
    const float dt = std::max(fixedDelta, 1.0e-5f);

    // --- 1. Crouch -------------------------------------------------------
    const bool wantCrouch = input.crouch;
    bool crouching = m_state.crouching;
    if (wantCrouch && !crouching) {
        // Crouching down is always allowed: the capsule only shrinks.
        const CharacterObjectLayerFilter layerFilter(m_collisionMask);
        // Shrink first, then plant the feet: a shorter capsule whose centre is
        // unchanged would float above the floor.
        const float oldHeight = m_currentHeight;
        if (m_impl->character->SetShape(m_impl->crouchedShape, kShapeSwitchPenetration,
                                        m_impl->broadPhaseFilter, layerFilter, m_impl->bodyFilter,
                                        JPH::ShapeFilter(), m_impl->tempAllocator)) {
            crouching = true;
            m_currentHeight = m_config.crouchedHeight;
            setStanceKeepingFeet(*m_impl->character, m_impl->crouchedShape, oldHeight,
                                 m_currentHeight);
        }
    } else if (!wantCrouch && crouching) {
        // Standing up can be blocked by a ceiling. Move the capsule to the
        // standing height first so the penetration test is run at the position
        // the character will actually occupy; otherwise it is rejected by the
        // capsule's own growth into the floor.
        const CharacterObjectLayerFilter layerFilter(m_collisionMask);
        const float oldHeight = m_currentHeight;
        setStanceKeepingFeet(*m_impl->character, m_impl->standingShape, oldHeight,
                             m_config.standingHeight);
        if (m_impl->character->SetShape(m_impl->standingShape, kShapeSwitchPenetration,
                                        m_impl->broadPhaseFilter, layerFilter, m_impl->bodyFilter,
                                        JPH::ShapeFilter(), m_impl->tempAllocator)) {
            crouching = false;
            m_currentHeight = m_config.standingHeight;
        } else {
            // Refused: put the capsule back where it was.
            setStanceKeepingFeet(*m_impl->character, m_impl->crouchedShape, m_config.standingHeight,
                                 oldHeight);
        }
    }
    m_state.crouching = crouching;

    // Eye height eases toward the target so a crouch is a motion, not a snap.
    const float targetEye = crouching ? m_config.crouchedEyeHeight : m_config.standingEyeHeight;
    const float eyeStep = m_config.crouchTransitionSpeed * dt;
    if (m_state.eyeHeight < targetEye) {
        m_state.eyeHeight = std::min(m_state.eyeHeight + eyeStep, targetEye);
    } else {
        m_state.eyeHeight = std::max(m_state.eyeHeight - eyeStep, targetEye);
    }

    // --- 2. Horizontal velocity -----------------------------------------
    glm::vec3 wish = input.moveDirection;
    wish.y = 0.0f;
    const float wishLength = glm::length(wish);
    if (wishLength > 1.0f) {
        wish /= wishLength;
    }

    float targetSpeed = m_config.walkSpeed;
    if (crouching) {
        targetSpeed = m_config.crouchSpeed;
    } else if (input.sprint) {
        targetSpeed = m_config.sprintSpeed;
    }
    m_state.sprinting = input.sprint && !crouching;

    const glm::vec3 currentHorizontal(m_state.velocity.x, 0.0f, m_state.velocity.z);
    const glm::vec3 targetHorizontal = wish * targetSpeed;

    glm::vec3 newHorizontal = currentHorizontal;
    if (m_state.onGround) {
        // Accelerate toward the target, decelerate when there is no input.
        const bool hasInput = glm::length(wish) > 1.0e-4f;
        const float rate = hasInput ? m_config.groundAcceleration : m_config.groundDeceleration;
        const glm::vec3 delta = targetHorizontal - currentHorizontal;
        const float maxDelta = rate * dt;
        const float deltaLength = glm::length(delta);
        if (deltaLength <= maxDelta) {
            newHorizontal = targetHorizontal;
        } else {
            newHorizontal = currentHorizontal + (delta / deltaLength) * maxDelta;
        }
    } else {
        // Air control: accelerate toward the wish direction, but only up to the
        // air speed cap, and never faster than the player already moves.
        const glm::vec3 delta = wish * m_config.airControl;
        newHorizontal += delta * (m_config.airAcceleration * dt);
        const float speed = glm::length(newHorizontal);
        const float cap = std::max(m_config.maxAirSpeed, glm::length(currentHorizontal));
        if (speed > cap && speed > 1.0e-5f) {
            newHorizontal *= cap / speed;
        }
    }

    // --- 3. Jump and gravity ---------------------------------------------
    // Timers.
    if (m_state.onGround) {
        m_timeSinceGrounded = 0.0f;
    } else {
        m_timeSinceGrounded += dt;
    }

    if (input.jumpPressed) {
        m_jumpBufferRemaining = m_config.jumpBufferTime;
    } else {
        m_jumpBufferRemaining = std::max(0.0f, m_jumpBufferRemaining - dt);
    }

    const bool canJump = m_timeSinceGrounded <= m_config.coyoteTime && !crouching;
    if (m_jumpBufferRemaining > 0.0f && canJump) {
        // v = sqrt(2 * g * h) gives exactly `jumpHeight` of rise under the
        // rise gravity scale.
        const float g = std::abs(m_config.gravity.y) * m_config.riseGravityScale;
        m_verticalVelocity = std::sqrt(2.0f * g * m_config.jumpHeight);
        m_jumpBufferRemaining = 0.0f;
        m_timeSinceGrounded = m_config.coyoteTime + 1.0f; // consume coyote time
        m_state.jumping = true;
        m_state.onGround = false;
    }

    // Jump cut: releasing the key while rising shortens the hop.
    if (m_state.jumping && !input.jumpHeld && m_verticalVelocity > 0.0f) {
        m_verticalVelocity -= std::abs(m_config.gravity.y) * m_config.jumpCutMultiplier * dt;
    }
    m_jumpHeldLastStep = input.jumpHeld;

    // Gravity, scaled by whether the character is rising or falling.
    const float gravityScale =
        m_verticalVelocity > 0.0f ? m_config.riseGravityScale : m_config.fallGravityScale;
    m_verticalVelocity += m_config.gravity.y * gravityScale * dt;

    // A grounded character that is not jumping should not accumulate downward
    // velocity; ExtendedUpdate's stick-to-floor handles the slope following.
    if (m_state.onGround && m_verticalVelocity < 0.0f && m_jumpBufferRemaining <= 0.0f) {
        m_verticalVelocity = std::max(m_verticalVelocity, -2.0f);
    }

    // --- 4. Move ----------------------------------------------------------
    const glm::vec3 velocity(newHorizontal.x, m_verticalVelocity, newHorizontal.z);
    m_impl->character->SetLinearVelocity(toJolt(velocity));

    JPH::CharacterVirtual::ExtendedUpdateSettings updateSettings;
    updateSettings.mStickToFloorStepDown = JPH::Vec3(0.0f, -m_config.stickToFloorDistance, 0.0f);
    updateSettings.mWalkStairsStepUp = JPH::Vec3(0.0f, m_config.stepUpHeight, 0.0f);
    updateSettings.mWalkStairsMinStepForward = 0.02f;
    updateSettings.mWalkStairsStepForwardTest = 0.15f;

    const CharacterObjectLayerFilter layerFilter(m_collisionMask);
    m_impl->character->ExtendedUpdate(dt, toJolt(m_config.gravity), updateSettings,
                                      m_impl->broadPhaseFilter, layerFilter, m_impl->bodyFilter,
                                      JPH::ShapeFilter(), m_impl->tempAllocator);

    // --- 5. Read back -----------------------------------------------------
    m_state.position = toGlmR(m_impl->character->GetPosition());
    const glm::vec3 actualVelocity = toGlm(m_impl->character->GetLinearVelocity());

    const JPH::CharacterBase::EGroundState groundState = m_impl->character->GetGroundState();
    m_state.onGround = groundState == JPH::CharacterBase::EGroundState::OnGround;
    m_state.onSteepSlope = groundState == JPH::CharacterBase::EGroundState::OnSteepGround;
    m_state.groundNormal = m_state.onGround || m_state.onSteepSlope
                               ? toGlm(m_impl->character->GetGroundNormal())
                               : glm::vec3(0.0f, 1.0f, 0.0f);
    m_state.groundBodyId = 0;
    if (m_state.onGround) {
        const JPH::BodyID groundBody = m_impl->character->GetGroundBodyID();
        if (!groundBody.IsInvalid()) {
            m_state.groundBodyId = groundBody.GetIndexAndSequenceNumber();
        }
        // Landing ends a jump.
        if (m_state.jumping && m_verticalVelocity <= 0.0f) {
            m_state.jumping = false;
        }
    }

    // When the sweep stopped the character vertically (a ceiling or the floor),
    // zero the vertical velocity so gravity does not accumulate while standing.
    if (m_state.onGround && m_verticalVelocity < 0.0f) {
        m_verticalVelocity = 0.0f;
    }
    if (!m_state.onGround && m_verticalVelocity > 0.0f && actualVelocity.y <= 0.01f) {
        // Hit a ceiling: stop rising.
        m_verticalVelocity = 0.0f;
    }

    m_state.velocity = glm::vec3(actualVelocity.x, m_verticalVelocity, actualVelocity.z);
    m_state.horizontalSpeed = std::sqrt(m_state.velocity.x * m_state.velocity.x +
                                        m_state.velocity.z * m_state.velocity.z);

    // Yaw comes from the look input; the capsule itself stays upright, which is
    // what keeps a first-person character from tipping over.
    m_yaw = input.yaw;
    m_state.rotation = glm::quat(glm::vec3(0.0f, input.yaw, 0.0f));
    m_impl->character->SetRotation(yawToQuat(input.yaw));
}

} // namespace ge::physics
