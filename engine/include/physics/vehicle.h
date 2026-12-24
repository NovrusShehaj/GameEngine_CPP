// engine/include/physics/vehicle.h
// M7-07 vehicles on Jolt's WheeledVehicleController.
//
// A vehicle is a dynamic chassis rigid body plus four wheel constraints, an
// engine/transmission, anti-roll bars, damage state and a chase camera. Jolt's
// vehicle constraint is a step listener registered with the PhysicsWorld, so
// `Vehicle::update()` only applies driver input and tuning; the actual wheel
// contacts and tyre forces are solved inside `PhysicsWorld::step()`.
//
// The header is Jolt-free (like physics_world.h): gameplay and the headless
// server can own vehicles without including Jolt. The implementation is the
// only file besides physics_world.cpp that names Jolt vehicle types.
#pragma once

#include "core/Transform.h"
#include "ecs/Entity.h"
#include "physics/physics_layers.h"
#include "physics/physics_world.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <string>

namespace ge::physics
{

enum class WheelIndex : std::uint8_t { FrontLeft = 0, FrontRight = 1, RearLeft = 2, RearRight = 3 };

inline constexpr std::size_t kWheelCount = 4;

struct VehicleWheelConfig {
    glm::vec3 position{0.0f};
    float radius = 0.34f;
    float width = 0.22f;
    float suspensionMinLength = 0.14f;
    float suspensionMaxLength = 0.36f;
    float springFrequencyHz = 1.8f;
    float springDamping = 0.55f;
    float maxSteerDegrees = 0.0f;
    float maxBrakeTorque = 1400.0f;
    float maxHandBrakeTorque = 0.0f;
    bool driven = false;
    bool front = true;
};

struct VehicleConfig {
    glm::vec3 chassisHalfExtents{0.90f, 0.45f, 2.05f};
    glm::vec3 centerOfMassOffset{0.0f, -0.12f, 0.0f};
    float massKg = 1450.0f;
    float friction = 0.65f;
    float restitution = 0.05f;
    float linearDamping = 0.01f;
    float angularDamping = 0.10f;

    // Engine and gearbox.
    float engineMaxTorque = 430.0f;
    float engineMinRpm = 900.0f;
    float engineMaxRpm = 7000.0f;
    float shiftUpRpm = 6400.0f;
    float shiftDownRpm = 2400.0f;
    float clutchStrength = 16.0f;
    std::array<float, 6> gearRatios{3.20f, 2.10f, 1.50f, 1.15f, 0.92f, 0.76f};
    float reverseGearRatio = -3.10f;
    float differentialRatio = 3.70f;

    // Steering and brakes. The steering angle is reduced at speed by
    // `highSpeedSteerFalloff`, which is what keeps a 200 km/h car from
    // spinning on a tap of the stick.
    float maxSteerDegrees = 34.0f;
    float steeringRateDegreesPerSecond = 420.0f;
    float highSpeedSteerFalloff = 0.016f; // radians removed per m/s
    float brakeTorqueFront = 1900.0f;
    float brakeTorqueRear = 1350.0f;
    float handbrakeTorque = 4200.0f;
    float antiRollFront = 1400.0f;
    float antiRollRear = 1000.0f;

    std::array<VehicleWheelConfig, kWheelCount> wheels{};

    // Damage: health reaches zero at `maxHealth`; the engine loses up to
    // `maxEngineDamageFraction` of torque and the car pulls to one side.
    float maxHealth = 1000.0f;
    float maxEngineDamageFraction = 0.65f;
    float maxSteeringDamageFraction = 0.35f;

    VehicleConfig();
};

struct VehicleInput {
    float throttle = 0.0f; // [-1, 1], negative reverses
    float steer = 0.0f;    // [-1, 1], positive right
    float brake = 0.0f;    // [0, 1]
    float handbrake = 0.0f;
};

struct VehicleWheelState {
    bool contact = false;
    float suspensionLength = 0.0f;
    float rotationAngleRadians = 0.0f;
    float steerAngleRadians = 0.0f;
    float angularVelocity = 0.0f;
    float longitudinalSlip = 0.0f;
    float lateralSlip = 0.0f;
    float combinedLongitudinalFriction = 0.0f;
    float combinedLateralFriction = 0.0f;
    std::uint32_t contactBodyId = 0;
    glm::dvec3 worldPosition{0.0};
    glm::vec3 contactNormal{0.0f, 1.0f, 0.0f};
    bool skidding = false;
};

struct VehicleState {
    bool spawned = false;
    bool occupied = false;
    Entity driver;
    glm::dvec3 position{0.0};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 velocity{0.0f};
    glm::vec3 forward{0.0f, 0.0f, 1.0f};
    glm::vec3 up{0.0f, 1.0f, 0.0f};
    float forwardSpeed = 0.0f;
    float speedKph = 0.0f;
    float engineRpm = 0.0f;
    int gear = 0;
    bool onGround = false;
    bool damaged = false;
    float health = 0.0f;
    float damageFraction = 0.0f;
    std::array<VehicleWheelState, kWheelCount> wheels{};
};

struct VehicleCameraConfig {
    float distance = 6.4f;
    float height = 2.15f;
    float lookHeight = 1.0f;
    float lookAheadSeconds = 0.10f;
    float fovDegrees = 68.0f;
    float smoothing = 7.0f;
    float collisionPadding = 0.3f;
    float minDistance = 1.8f;
};

struct VehicleCameraState {
    glm::dvec3 position{0.0};
    glm::dvec3 target{0.0};
    glm::vec3 forward{0.0f, 0.0f, -1.0f};
    glm::vec3 up{0.0f, 1.0f, 0.0f};
    float fovDegrees = 68.0f;
    bool collided = false;
};

class Vehicle
{
public:
    Vehicle(PhysicsWorld& world, const VehicleConfig& config = {});
    ~Vehicle();

    Vehicle(const Vehicle&) = delete;
    Vehicle& operator=(const Vehicle&) = delete;
    Vehicle(Vehicle&&) = delete;
    Vehicle& operator=(Vehicle&&) = delete;

    // Spawns the chassis and wheels at `position` with a yaw rotation. The
    // body is attached to `entity` when valid. Returns false on failure.
    bool spawn(const glm::dvec3& position, float yawRadians = 0.0f, Entity entity = {});
    void despawn();
    bool isSpawned() const noexcept;
    std::uint32_t bodyId() const noexcept;
    Entity entity() const noexcept;

    const VehicleConfig& config() const noexcept
    {
        return m_config;
    }
    void setConfig(const VehicleConfig& config);

    // Driver input is smoothed and scaled by damage in update(); call it once
    // per fixed step, before PhysicsWorld::step().
    void setInput(const VehicleInput& input);
    const VehicleInput& input() const noexcept
    {
        return m_input;
    }
    void update(float deltaSeconds);

    // Enter/exit. A vehicle has at most one driver; entering an occupied car
    // fails. Exiting leaves the car parked.
    bool enter(Entity driver);
    void exit();
    bool occupied() const noexcept
    {
        return m_occupied;
    }
    Entity driver() const noexcept
    {
        return m_driver;
    }

    // Damage. `impactPoint` is world-space and used for the pull direction.
    void applyDamage(float amount, const glm::dvec3& impactPoint = glm::dvec3(0.0));
    void repair();
    float health() const noexcept
    {
        return m_health;
    }

    VehicleState state() const;

    // Chase camera with ray-cast collision avoidance against the physics world.
    // `ioState` is the previous camera, used for smoothing; pass `snap=true`
    // after teleporting or entering the car.
    void updateCamera(const VehicleCameraConfig& config, float deltaSeconds,
                      VehicleCameraState& ioState, bool snap = false) const;

    // Audio synthesis parameters read by VehicleAudioEmitter.
    float tyreSlip() const;
    float rpmNormalized() const;

    // Full-world save/load. Restoring into a live vehicle teleports it and
    // restores velocity, health and driver; a spawned snapshot into an
    // unspawned vehicle creates it.
    struct SavedState {
        bool spawned = false;
        glm::dvec3 position{0.0};
        glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
        glm::vec3 linearVelocity{0.0f};
        glm::vec3 angularVelocity{0.0f};
        float health = 0.0f;
        bool occupied = false;
        Entity driver;
        std::uint32_t driverIndex = kInvalidEntityIndex;
        std::uint32_t driverGeneration = 0;
    };
    SavedState captureState() const;
    bool restoreState(const SavedState& state);

private:
    struct Impl;
    void applyTuning();

    PhysicsWorld& m_world;
    VehicleConfig m_config;
    std::unique_ptr<Impl> m_impl;
    VehicleInput m_input;
    float m_smoothedSteer = 0.0f;
    Entity m_entity;
    Entity m_driver;
    bool m_occupied = false;
    bool m_spawned = false;
    float m_health = 0.0f;
    float m_damageFraction = 0.0f;
    float m_pullDirection = 0.0f;
};

} // namespace ge::physics
