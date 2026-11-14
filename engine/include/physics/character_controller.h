// engine/include/physics/character_controller.h
// CharacterController: a Jolt CharacterVirtual-driven first-person character
// (M5-02).
//
// Why CharacterVirtual and not a rigid body: a shooter's movement must be
// predictable and never tumbled by geometry. A capsule rigid body gets pushed
// by physics props, slides down slopes it should stand on, and fights the
// solver on stairs. CharacterVirtual is a swept capsule with explicit
// step-up/stick-to-floor behaviour, which is what every competitive shooter
// uses.
//
// The feel is tuned through CharacterConfig. The defaults are an FPS feel:
//  - 5.6 m/s walk, 8.0 m/s sprint, 1.35x air control
//  - 0.45 m step-up, 46 degree max slope
//  - 0.12 s coyote time and 0.10 s jump buffer, so a jump pressed a frame
//    early or late still fires (this is what "responsive" means in practice)
//  - acceleration-based ground movement with separate air acceleration, so
//    the character does not stop dead in mid-air
//
// The controller owns no Jolt type in its interface: the header is Jolt-free
// like physics_world.h, so the headless server and gameplay code compile
// without Jolt's include path.
#pragma once

#include "core/Transform.h"
#include "physics/physics_layers.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstdint>
#include <memory>

namespace ge::physics
{

class PhysicsWorld;

// Movement tuning. Every field is a real knob a designer would touch.
struct CharacterConfig {
    // --- Capsule -----------------------------------------------------------
    float radius = 0.35f;
    // Total standing height, including the two hemispherical caps.
    float standingHeight = 1.80f;
    // Total crouched height.
    float crouchedHeight = 1.10f;
    // How fast the eye height follows a crouch (m/s). Instant snapping reads as
    // a bug; 6 m/s feels like a deliberate crouch.
    float crouchTransitionSpeed = 6.0f;

    // --- Ground movement ---------------------------------------------------
    float walkSpeed = 5.6f;
    float sprintSpeed = 8.0f;
    float crouchSpeed = 2.4f;
    // Ground acceleration and deceleration (m/s^2). High values feel snappy;
    // 60/80 is close to the reference shooters.
    float groundAcceleration = 60.0f;
    float groundDeceleration = 80.0f;

    // --- Air movement ------------------------------------------------------
    float airAcceleration = 12.0f;
    // Air control scale applied to the input direction. 1.0 is full control.
    float airControl = 1.35f;
    // Cap on horizontal speed gained while airborne, so air control cannot be
    // used to exceed the ground sprint speed indefinitely.
    float maxAirSpeed = 9.0f;

    // --- Jump --------------------------------------------------------------
    float jumpHeight = 1.10f;
    // Multiplier on gravity while rising and falling. A heavier fall is the
    // standard trick for making a jump feel less floaty.
    float riseGravityScale = 1.0f;
    float fallGravityScale = 1.6f;
    // Grace period after walking off a ledge during which a jump still fires.
    float coyoteTime = 0.12f;
    // A jump pressed this long before landing still fires on landing.
    float jumpBufferTime = 0.10f;
    // Extra downward velocity applied when the jump key is released early, so
    // a tap gives a short hop.
    float jumpCutMultiplier = 2.5f;

    // --- Steps and slopes --------------------------------------------------
    float stepUpHeight = 0.45f;
    float maxSlopeDegrees = 46.0f;
    // Downward probe used to keep the character glued to the floor on a
    // descending slope instead of launching off every crest.
    float stickToFloorDistance = 0.5f;

    // --- Physics -----------------------------------------------------------
    float mass = 75.0f;
    // How hard the character pushes dynamic props it walks into (N).
    float maxPushStrength = 400.0f;
    // Gravity applied to the character. Kept separate from the world's so a
    // character can be tuned without changing the simulation.
    glm::vec3 gravity{0.0f, -9.81f, 0.0f};

    // --- Camera ------------------------------------------------------------
    // Eye offset from the capsule's centre when standing and crouched.
    float standingEyeHeight = 1.62f;
    float crouchedEyeHeight = 0.95f;
};

// What the controller wants to do this step. Produced by gameplay code from
// the input layer (M5-03) and consumed by update().
struct CharacterInput {
    // Desired movement direction in world space, horizontal. Length is clamped
    // to 1, so a diagonal input is not faster than a straight one.
    glm::vec3 moveDirection{0.0f};
    bool sprint = false;
    bool crouch = false;
    bool jumpPressed = false; // edge, this step
    bool jumpHeld = false;    // level
    // Look angles, radians. Yaw about +Y, pitch about the local right axis.
    float yaw = 0.0f;
    float pitch = 0.0f;
};

// Read-only state a HUD or camera reads after update().
struct CharacterState {
    glm::dvec3 position{0.0}; // capsule centre, world space
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 velocity{0.0f}; // world space
    float eyeHeight = 1.62f;  // current, crouch-interpolated
    bool onGround = false;
    bool onSteepSlope = false;
    bool crouching = false;
    bool jumping = false;
    bool sprinting = false;
    // Ground normal when onGround, otherwise up.
    glm::vec3 groundNormal{0.0f, 1.0f, 0.0f};
    // The body the character is standing on, or 0.
    std::uint32_t groundBodyId = 0;
    // Horizontal speed, for footstep timing and animation blend.
    float horizontalSpeed = 0.0f;
};

// The complete state update() consumes, captured after a step and restored
// before the next one (M6-04). With it a step is a pure function of
// (motion, input, static world): a dedicated server and a predicting client
// that restore the same motion and apply the same input reach bit-identical
// results, so a prediction error is measurable rather than approximate.
//
// Jolt is built single precision, so the capsule position is a float vector;
// the controller's double-precision CharacterState::position is derived from it.
struct CharacterMotion {
    glm::vec3 position{0.0f};     // capsule centre
    glm::vec3 velocity{0.0f};     // CharacterState::velocity (vertical = jump/gravity)
    glm::vec3 joltVelocity{0.0f}; // the CharacterVirtual's own velocity after the move
    float verticalVelocity = 0.0f;
    float timeSinceGrounded = 0.0f;
    float jumpBufferRemaining = 0.0f;
    float currentHeight = 1.80f;
    float eyeHeight = 1.62f;
    float yaw = 0.0f;
    bool onGround = false;
    bool onSteepSlope = false;
    bool crouching = false;
    bool jumping = false;
    bool sprinting = false;
    bool jumpHeldLastStep = false;

    bool operator==(const CharacterMotion&) const = default;
};

// Bitwise comparison (-0.0 differs from 0.0, NaN payloads compare): the test
// for "the client predicted exactly what the server simulated".
bool bitwiseEqual(const CharacterMotion& a, const CharacterMotion& b) noexcept;

class CharacterController
{
public:
    // `world` must outlive the controller.
    CharacterController(PhysicsWorld& world, const CharacterConfig& config = {});
    ~CharacterController();

    CharacterController(const CharacterController&) = delete;
    CharacterController& operator=(const CharacterController&) = delete;
    CharacterController(CharacterController&&) = delete;
    CharacterController& operator=(CharacterController&&) = delete;

    // Places the character with its feet at `feetPosition`. Returns false if
    // the capsule could not be created.
    bool spawn(const glm::dvec3& feetPosition, float yawRadians = 0.0f);
    bool isSpawned() const noexcept
    {
        return m_spawned;
    }

    // Advances the character by one fixed step. Call once per PhysicsWorld
    // step, before or after world.step() depending on whether the character
    // should see this step's world state; the usual order is
    // controller.update() then world.step().
    void update(const CharacterInput& input, float fixedDelta);

    // Teleport. Resets velocity unless `keepVelocity`.
    void teleport(const glm::dvec3& feetPosition, bool keepVelocity = false);

    // M7-02 origin rebasing: subtracts `delta` from the capsule position and
    // refreshes its contacts. Velocity, stance and look angles are preserved.
    void shiftOrigin(const glm::dvec3& delta);

    // --- Deterministic networking (M6-04) -------------------------------
    // The state the next update() will consume.
    CharacterMotion captureMotion() const;
    // Puts the controller into `motion` exactly, including the capsule shape
    // and Jolt's contact set (refreshed at the restored position). Returns
    // false for a non-finite or impossible state, leaving the controller as
    // it was. A networked step is always restoreMotion -> update ->
    // captureMotion, on the server and on the predicting client alike.
    bool restoreMotion(const CharacterMotion& motion);

    // --- State -------------------------------------------------------------
    const CharacterState& state() const noexcept
    {
        return m_state;
    }
    const CharacterConfig& config() const noexcept
    {
        return m_config;
    }
    // Live tuning (a settings screen or a console command).
    void setConfig(const CharacterConfig& config);

    // World-space eye position, for the camera and for audio listener
    // placement.
    glm::dvec3 eyePosition() const;
    // Camera-relative eye position, which is what the renderer wants (D-13).
    glm::vec3 eyePositionRelative() const;

    // The capsule's current shape, for queries (interaction reach, footstep
    // ground checks).
    float capsuleRadius() const noexcept
    {
        return m_config.radius;
    }
    float capsuleHeight() const noexcept;

    // True when the character could stand up from a crouch here. Gameplay uses
    // this to decide whether releasing crouch actually stands the character up.
    bool canStandUp() const;

    // --- Layer / filter ----------------------------------------------------
    void setLayer(ObjectLayer layer, LayerMask mask);
    ObjectLayer layer() const noexcept
    {
        return m_layer;
    }

private:
    struct Impl;

    CharacterConfig m_config;
    CharacterState m_state;
    ObjectLayer m_layer = ObjectLayer::Character;
    LayerMask m_collisionMask = kAllLayers;
    std::unique_ptr<Impl> m_impl;
    bool m_spawned = false;

    // Jump-feel timers.
    float m_timeSinceGrounded = 0.0f;
    float m_jumpBufferRemaining = 0.0f;
    float m_verticalVelocity = 0.0f;
    bool m_jumpHeldLastStep = false;
    // The look yaw the capsule was last rotated to (radians).
    float m_yaw = 0.0f;
    // Current capsule height, lerped toward the target during a crouch.
    float m_currentHeight = 1.80f;
};

} // namespace ge::physics
