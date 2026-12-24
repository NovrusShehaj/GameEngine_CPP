// engine/src/physics/vehicle.cpp
#include "physics/vehicle.h"

#include "core/log.h"

#include <Jolt/Jolt.h>

#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Body/BodyLockInterface.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Vehicle/VehicleAntiRollBar.h>
#include <Jolt/Physics/Vehicle/VehicleCollisionTester.h>
#include <Jolt/Physics/Vehicle/VehicleConstraint.h>
#include <Jolt/Physics/Vehicle/WheeledVehicleController.h>

#include <algorithm>
#include <cmath>
#include <limits>

JPH_SUPPRESS_WARNINGS

namespace ge::physics
{
namespace
{

JPH::Vec3 toJoltVec3(const glm::vec3& v)
{
    return JPH::Vec3(v.x, v.y, v.z);
}

glm::dvec3 toGlmR(const JPH::RVec3& v)
{
    return glm::dvec3(v.GetX(), v.GetY(), v.GetZ());
}

glm::vec3 toGlmVec(const JPH::Vec3& v)
{
    return glm::vec3(v.GetX(), v.GetY(), v.GetZ());
}

glm::quat toGlmQuat(const JPH::Quat& q)
{
    return glm::quat(q.GetW(), q.GetX(), q.GetY(), q.GetZ());
}

} // namespace

VehicleConfig::VehicleConfig()
{
    wheels[static_cast<std::size_t>(WheelIndex::FrontLeft)] =
        VehicleWheelConfig{glm::vec3(-0.82f, 0.02f, 1.35f),
                           0.34f,
                           0.22f,
                           0.14f,
                           0.36f,
                           1.8f,
                           0.55f,
                           34.0f,
                           1900.0f,
                           0.0f,
                           true,
                           true};
    wheels[static_cast<std::size_t>(WheelIndex::FrontRight)] =
        VehicleWheelConfig{glm::vec3(0.82f, 0.02f, 1.35f),
                           0.34f,
                           0.22f,
                           0.14f,
                           0.36f,
                           1.8f,
                           0.55f,
                           34.0f,
                           1900.0f,
                           0.0f,
                           true,
                           true};
    wheels[static_cast<std::size_t>(WheelIndex::RearLeft)] =
        VehicleWheelConfig{glm::vec3(-0.82f, 0.02f, -1.35f),
                           0.34f,
                           0.24f,
                           0.14f,
                           0.36f,
                           1.7f,
                           0.52f,
                           0.0f,
                           1350.0f,
                           4200.0f,
                           true,
                           false};
    wheels[static_cast<std::size_t>(WheelIndex::RearRight)] =
        VehicleWheelConfig{glm::vec3(0.82f, 0.02f, -1.35f),
                           0.34f,
                           0.24f,
                           0.14f,
                           0.36f,
                           1.7f,
                           0.52f,
                           0.0f,
                           1350.0f,
                           4200.0f,
                           true,
                           false};
}

struct Vehicle::Impl {
    JPH::PhysicsSystem* system = nullptr;
    JPH::BodyID chassis{};
    JPH::Ref<JPH::VehicleConstraint> constraint;
    JPH::WheeledVehicleController* controller = nullptr;
    JPH::Ref<JPH::VehicleCollisionTesterRay> collisionTester;
};

Vehicle::Vehicle(PhysicsWorld& world, const VehicleConfig& config)
    : m_world(world), m_config(config), m_health(config.maxHealth)
{
    m_impl = std::make_unique<Impl>();
    m_impl->system = static_cast<JPH::PhysicsSystem*>(world.joltSystemOpaque());
    if (m_impl->system == nullptr) {
        GE_LOG_ERROR("Vehicle: physics world has no Jolt system");
    }
}

Vehicle::~Vehicle()
{
    despawn();
}

void Vehicle::setConfig(const VehicleConfig& config)
{
    m_config = config;
    applyTuning();
}

bool Vehicle::spawn(const glm::dvec3& position, float yawRadians, Entity entity)
{
    if (m_spawned) {
        despawn();
    }
    if (m_impl == nullptr || m_impl->system == nullptr) {
        return false;
    }
    if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z)) {
        return false;
    }

    BodyDesc body;
    body.shape = ShapeDesc::box(m_config.chassisHalfExtents);
    body.motion = MotionType::Dynamic;
    body.layer = ObjectLayer::Dynamic;
    body.position = position;
    body.rotation = glm::quat(glm::vec3(0.0f, yawRadians, 0.0f));
    body.mass = m_config.massKg;
    body.friction = m_config.friction;
    body.restitution = m_config.restitution;
    body.linearDamping = m_config.linearDamping;
    body.angularDamping = m_config.angularDamping;
    body.entity = entity;
    const std::uint32_t bodyId = m_world.createBody(body);
    if (bodyId == 0) {
        return false;
    }
    m_impl->chassis = JPH::BodyID(bodyId);
    m_entity = entity;

    JPH::Body* chassisBody = m_impl->system->GetBodyLockInterface().TryGetBody(m_impl->chassis);
    if (chassisBody == nullptr) {
        m_world.destroyBody(bodyId);
        return false;
    }

    JPH::VehicleConstraintSettings settings;
    settings.mUp = JPH::Vec3::sAxisY();
    settings.mForward = JPH::Vec3::sAxisZ();
    settings.mMaxPitchRollAngle = glm::radians(80.0f);

    for (const VehicleWheelConfig& wheel : m_config.wheels) {
        // Jolt settings are reference counted: mWheels takes ownership.
        auto* ws = new JPH::WheelSettingsWV(); // NOLINT(cppcoreguidelines-owning-memory)
        ws->mPosition = toJoltVec3(wheel.position);
        ws->mRadius = std::max(wheel.radius, 0.05f);
        ws->mWidth = std::max(wheel.width, 0.02f);
        ws->mSuspensionMinLength = std::max(wheel.suspensionMinLength, 0.01f);
        ws->mSuspensionMaxLength =
            std::max(wheel.suspensionMaxLength, ws->mSuspensionMinLength + 0.01f);
        ws->mSuspensionSpring = JPH::SpringSettings(JPH::ESpringMode::FrequencyAndDamping,
                                                    std::max(wheel.springFrequencyHz, 0.1f),
                                                    glm::clamp(wheel.springDamping, 0.0f, 1.0f));
        ws->mMaxSteerAngle = glm::radians(std::max(wheel.maxSteerDegrees, 0.0f));
        ws->mMaxBrakeTorque = std::max(wheel.maxBrakeTorque, 0.0f);
        ws->mMaxHandBrakeTorque = std::max(wheel.maxHandBrakeTorque, 0.0f);
        settings.mWheels.push_back(ws);
    }

    JPH::VehicleAntiRollBar frontBar;
    frontBar.mLeftWheel = static_cast<int>(WheelIndex::FrontLeft);
    frontBar.mRightWheel = static_cast<int>(WheelIndex::FrontRight);
    frontBar.mStiffness = m_config.antiRollFront;
    settings.mAntiRollBars.push_back(frontBar);
    JPH::VehicleAntiRollBar rearBar;
    rearBar.mLeftWheel = static_cast<int>(WheelIndex::RearLeft);
    rearBar.mRightWheel = static_cast<int>(WheelIndex::RearRight);
    rearBar.mStiffness = m_config.antiRollRear;
    settings.mAntiRollBars.push_back(rearBar);

    // Reference counted: settings.mController takes ownership.
    // NOLINTNEXTLINE(cppcoreguidelines-owning-memory)
    auto* controller = new JPH::WheeledVehicleControllerSettings();
    controller->mEngine.mMaxTorque = m_config.engineMaxTorque;
    controller->mEngine.mMinRPM = m_config.engineMinRpm;
    controller->mEngine.mMaxRPM = m_config.engineMaxRpm;
    controller->mEngine.mNormalizedTorque.AddPoint(0.0f, 0.55f);
    controller->mEngine.mNormalizedTorque.AddPoint(0.18f, 0.85f);
    controller->mEngine.mNormalizedTorque.AddPoint(0.45f, 1.0f);
    controller->mEngine.mNormalizedTorque.AddPoint(0.80f, 0.92f);
    controller->mEngine.mNormalizedTorque.AddPoint(1.0f, 0.55f);
    controller->mTransmission.mMode = JPH::ETransmissionMode::Auto;
    controller->mTransmission.mGearRatios.clear();
    for (float ratio : m_config.gearRatios) {
        controller->mTransmission.mGearRatios.push_back(ratio);
    }
    controller->mTransmission.mReverseGearRatios = {m_config.reverseGearRatio};
    controller->mTransmission.mShiftUpRPM = m_config.shiftUpRpm;
    controller->mTransmission.mShiftDownRPM = m_config.shiftDownRpm;
    controller->mTransmission.mClutchStrength = m_config.clutchStrength;

    JPH::VehicleDifferentialSettings rearDifferential;
    rearDifferential.mLeftWheel = static_cast<int>(WheelIndex::RearLeft);
    rearDifferential.mRightWheel = static_cast<int>(WheelIndex::RearRight);
    rearDifferential.mDifferentialRatio = m_config.differentialRatio;
    rearDifferential.mEngineTorqueRatio = 0.62f;
    controller->mDifferentials.push_back(rearDifferential);
    JPH::VehicleDifferentialSettings frontDifferential;
    frontDifferential.mLeftWheel = static_cast<int>(WheelIndex::FrontLeft);
    frontDifferential.mRightWheel = static_cast<int>(WheelIndex::FrontRight);
    frontDifferential.mDifferentialRatio = m_config.differentialRatio * 1.02f;
    frontDifferential.mEngineTorqueRatio = 0.38f;
    controller->mDifferentials.push_back(frontDifferential);
    settings.mController = controller;

    // Reference counted: m_impl->constraint (a Ref) owns it.
    // NOLINTNEXTLINE(cppcoreguidelines-owning-memory)
    m_impl->constraint = new JPH::VehicleConstraint(*chassisBody, settings);
    m_impl->constraint->SetMaxPitchRollAngle(settings.mMaxPitchRollAngle);
    // The tester's object layer is used by Jolt's default pair filter. A
    // Static query layer would exclude the static ground (the static mask
    // deliberately contains only movers), so use a mover layer that collides
    // with level geometry. The vehicle body itself is filtered by Jolt's
    // default body filter.
    // Reference counted: m_impl->collisionTester (a Ref) owns it.
    // NOLINTNEXTLINE(cppcoreguidelines-owning-memory)
    auto* tester =
        new JPH::VehicleCollisionTesterRay(static_cast<JPH::ObjectLayer>(ObjectLayer::Projectile),
                                           JPH::Vec3::sAxisY(), glm::radians(80.0f));
    m_impl->collisionTester = tester;
    m_impl->constraint->SetVehicleCollisionTester(m_impl->collisionTester.GetPtr());
    m_impl->controller =
        static_cast<JPH::WheeledVehicleController*>(m_impl->constraint->GetController());
    m_impl->system->AddConstraint(m_impl->constraint.GetPtr());
    m_impl->system->AddStepListener(m_impl->constraint.GetPtr());

    m_spawned = true;
    m_health = m_config.maxHealth;
    m_damageFraction = 0.0f;
    m_pullDirection = 0.0f;
    m_occupied = false;
    m_driver = Entity{};
    m_smoothedSteer = 0.0f;
    m_input = {};
    applyTuning();
    return true;
}

void Vehicle::despawn()
{
    if (!m_spawned) {
        return;
    }
    if (m_impl != nullptr && m_impl->system != nullptr && m_impl->constraint) {
        m_impl->system->RemoveStepListener(m_impl->constraint.GetPtr());
        m_impl->system->RemoveConstraint(m_impl->constraint.GetPtr());
        m_impl->constraint = nullptr;
        m_impl->controller = nullptr;
        m_impl->collisionTester = nullptr;
    }
    if (m_impl != nullptr && m_impl->chassis.GetIndexAndSequenceNumber() != 0) {
        m_world.destroyBody(m_impl->chassis.GetIndexAndSequenceNumber());
        m_impl->chassis = JPH::BodyID();
    }
    m_spawned = false;
    m_occupied = false;
    m_driver = Entity{};
    m_entity = Entity{};
    m_input = {};
}

bool Vehicle::isSpawned() const noexcept
{
    return m_spawned;
}

std::uint32_t Vehicle::bodyId() const noexcept
{
    return m_impl != nullptr ? m_impl->chassis.GetIndexAndSequenceNumber() : 0;
}

Entity Vehicle::entity() const noexcept
{
    return m_entity;
}

void Vehicle::setInput(const VehicleInput& input)
{
    m_input = input;
}

void Vehicle::applyTuning()
{
    if (m_impl == nullptr || m_impl->controller == nullptr) {
        return;
    }
    // The damaged engine makes less torque; the steering pull is applied in
    // update() instead of changing the wheel's max steer angle so the effect is
    // smooth rather than a step.
    const float torqueScale = 1.0f - m_damageFraction * m_config.maxEngineDamageFraction;
    m_impl->controller->GetEngine().mMaxTorque = m_config.engineMaxTorque * torqueScale;
}

void Vehicle::update(float deltaSeconds)
{
    if (!m_spawned || m_impl == nullptr || m_impl->controller == nullptr) {
        return;
    }
    if (!std::isfinite(deltaSeconds) || deltaSeconds <= 0.0f) {
        deltaSeconds = 1.0f / 60.0f;
    }
    const VehicleState current = state();
    const float speed = glm::length(current.velocity);
    const float steerRate = glm::radians(m_config.steeringRateDegreesPerSecond);
    const float targetSteer = glm::clamp(m_input.steer, -1.0f, 1.0f);
    const float maxStep = steerRate * deltaSeconds;
    m_smoothedSteer += glm::clamp(targetSteer - m_smoothedSteer, -maxStep, maxStep);

    const float speedReduction =
        std::min(m_config.highSpeedSteerFalloff * speed, glm::radians(12.0f));
    const float maxSteer =
        glm::max(glm::radians(m_config.maxSteerDegrees) - speedReduction, glm::radians(8.0f));
    float steer = m_smoothedSteer * maxSteer;
    steer += m_pullDirection * m_damageFraction * maxSteer * 0.25f;
    steer = glm::clamp(steer, -glm::radians(m_config.maxSteerDegrees),
                       glm::radians(m_config.maxSteerDegrees));

    const float throttle = glm::clamp(m_input.throttle, -1.0f, 1.0f);
    const float brake = glm::clamp(m_input.brake, 0.0f, 1.0f);
    const float handbrake = glm::clamp(m_input.handbrake, 0.0f, 1.0f);
    // A parked car sleeps like any rigid body. Jolt's vehicle constraint does
    // not wake the chassis when driver input arrives, so do it explicitly:
    // otherwise the engine revs and the wheels spin while the car stays put.
    if (std::abs(throttle) > 1.0e-4f || std::abs(m_input.steer) > 1.0e-4f || brake > 1.0e-4f ||
        handbrake > 1.0e-4f) {
        m_world.activateBody(bodyId());
    }
    m_impl->controller->SetDriverInput(throttle, steer / glm::max(maxSteer, 1.0e-3f), brake,
                                       handbrake);
}

bool Vehicle::enter(Entity driverEntity)
{
    if (!m_spawned || m_occupied) {
        return false;
    }
    m_driver = driverEntity;
    m_occupied = true;
    return true;
}

void Vehicle::exit()
{
    m_occupied = false;
    m_driver = Entity{};
    m_input = {};
}

void Vehicle::applyDamage(float amount, const glm::dvec3& impactPoint)
{
    if (!m_spawned || !(amount > 0.0f)) {
        return;
    }
    m_health = std::max(0.0f, m_health - amount);
    const float maxHealth = std::max(m_config.maxHealth, 1.0f);
    m_damageFraction = glm::clamp(1.0f - m_health / maxHealth, 0.0f, 1.0f);
    const glm::dvec3 position = state().position;
    m_pullDirection = impactPoint.x < position.x ? 1.0f : -1.0f;
    applyTuning();
}

void Vehicle::repair()
{
    m_health = m_config.maxHealth;
    m_damageFraction = 0.0f;
    m_pullDirection = 0.0f;
    applyTuning();
}

VehicleState Vehicle::state() const
{
    VehicleState state;
    if (!m_spawned || m_impl == nullptr || m_impl->constraint == nullptr) {
        return state;
    }
    const JPH::BodyInterface& bodies = m_impl->system->GetBodyInterface();
    const JPH::RVec3 position = bodies.GetPosition(m_impl->chassis);
    const JPH::Quat rotation = bodies.GetRotation(m_impl->chassis);
    state.spawned = true;
    state.occupied = m_occupied;
    state.driver = m_driver;
    state.position = toGlmR(position);
    state.rotation = toGlmQuat(rotation);
    state.velocity = toGlmVec(bodies.GetLinearVelocity(m_impl->chassis));
    state.forward = glm::normalize(state.rotation * glm::vec3(0.0f, 0.0f, 1.0f));
    state.up = glm::normalize(state.rotation * glm::vec3(0.0f, 1.0f, 0.0f));
    state.forwardSpeed = glm::dot(state.velocity, state.forward);
    state.speedKph = glm::length(state.velocity) * 3.6f;
    state.health = m_health;
    state.damageFraction = m_damageFraction;
    state.damaged = m_damageFraction > 0.0f;
    state.engineRpm = m_impl->controller->GetEngine().GetCurrentRPM();
    state.gear = m_impl->controller->GetTransmission().GetCurrentGear();

    const JPH::Wheels& wheels = m_impl->constraint->GetWheels();
    for (std::size_t i = 0; i < kWheelCount && i < wheels.size(); ++i) {
        const JPH::Wheel* wheel = wheels[static_cast<std::uint32_t>(i)];
        VehicleWheelState& out = state.wheels[i];
        out.contact = wheel->HasContact();
        out.suspensionLength = wheel->GetSuspensionLength();
        out.rotationAngleRadians = wheel->GetRotationAngle();
        out.steerAngleRadians = wheel->GetSteerAngle();
        out.angularVelocity = wheel->GetAngularVelocity();
        if (const auto* wv = static_cast<const JPH::WheelWV*>(wheel); wv != nullptr) {
            out.longitudinalSlip = wv->mLongitudinalSlip;
            out.lateralSlip = wv->mLateralSlip;
            out.combinedLongitudinalFriction = wv->mCombinedLongitudinalFriction;
            out.combinedLateralFriction = wv->mCombinedLateralFriction;
            out.skidding = out.contact && (std::abs(wv->mLongitudinalSlip) > 0.18f ||
                                           std::abs(wv->mLateralSlip) > 0.12f);
        }
        glm::quat wheelRotation = state.rotation;
        glm::dvec3 wheelPosition = state.position;
        const glm::vec3 localOffset =
            m_config.wheels[i].position + glm::vec3(0.0f, -out.suspensionLength, 0.0f);
        wheelPosition += glm::dvec3(wheelRotation * localOffset);
        out.worldPosition = wheelPosition;
        out.contactNormal = state.up;
        if (wheel->HasContact()) {
            out.contactBodyId = wheel->GetContactBodyID().GetIndexAndSequenceNumber();
            const JPH::RVec3 contact = wheel->GetContactPosition();
            out.worldPosition = toGlmR(contact);
            out.contactNormal = toGlmVec(wheel->GetContactNormal());
        }
        state.onGround = state.onGround || out.contact;
    }
    return state;
}

float Vehicle::tyreSlip() const
{
    const VehicleState s = state();
    float slip = 0.0f;
    for (const VehicleWheelState& wheel : s.wheels) {
        slip = std::max(slip, std::abs(wheel.longitudinalSlip) + std::abs(wheel.lateralSlip));
    }
    return glm::clamp(slip, 0.0f, 1.0f);
}

float Vehicle::rpmNormalized() const
{
    if (!m_spawned || m_impl == nullptr || m_impl->controller == nullptr) {
        return 0.0f;
    }
    const float rpm = m_impl->controller->GetEngine().GetCurrentRPM();
    return glm::clamp((rpm - m_config.engineMinRpm) /
                          glm::max(m_config.engineMaxRpm - m_config.engineMinRpm, 1.0f),
                      0.0f, 1.0f);
}

Vehicle::SavedState Vehicle::captureState() const
{
    SavedState saved;
    const VehicleState current = state();
    if (!current.spawned) {
        return saved;
    }
    saved.spawned = true;
    saved.position = current.position;
    saved.rotation = current.rotation;
    saved.linearVelocity = current.velocity;
    saved.angularVelocity = m_world.bodyAngularVelocity(bodyId());
    saved.health = m_health;
    saved.occupied = m_occupied;
    saved.driver = m_driver;
    saved.driverIndex = m_driver.isValid() ? m_driver.index() : kInvalidEntityIndex;
    saved.driverGeneration = m_driver.isValid() ? m_driver.generation() : 0;
    return saved;
}

bool Vehicle::restoreState(const SavedState& state)
{
    if (!state.spawned) {
        despawn();
        return true;
    }
    if (!m_spawned && !spawn(state.position, 0.0f)) {
        return false;
    }
    m_world.setBodyTransform(bodyId(), state.position, state.rotation);
    m_world.setBodyLinearVelocity(bodyId(), state.linearVelocity);
    m_world.setBodyAngularVelocity(bodyId(), state.angularVelocity);
    m_health = std::max(0.0f, std::min(state.health, m_config.maxHealth));
    m_damageFraction = glm::clamp(1.0f - m_health / std::max(m_config.maxHealth, 1.0f), 0.0f, 1.0f);
    m_occupied = state.occupied;
    m_driver = state.driver;
    applyTuning();
    return true;
}

void Vehicle::updateCamera(const VehicleCameraConfig& config, float deltaSeconds,
                           VehicleCameraState& ioState, bool snap) const
{
    const VehicleState car = state();
    if (!car.spawned) {
        return;
    }
    const glm::dvec3 target = car.position +
                              glm::dvec3(car.up) * static_cast<double>(config.lookHeight) +
                              glm::dvec3(car.forward) * static_cast<double>(car.forwardSpeed) *
                                  static_cast<double>(config.lookAheadSeconds);
    const glm::dvec3 desired = target -
                               glm::dvec3(car.forward) * static_cast<double>(config.distance) +
                               glm::dvec3(0.0, 1.0, 0.0) * static_cast<double>(config.height);
    glm::dvec3 cameraPosition = desired;
    bool collided = false;
    const glm::dvec3 toDesired = desired - target;
    const float distance = static_cast<float>(glm::length(toDesired));
    if (distance > 0.01f) {
        QueryFilter filter;
        if (m_entity.isValid()) {
            filter.ignore(static_cast<std::uint64_t>(m_entity.index()));
        }
        const RayHit hit = m_world.rayCast(
            target, glm::vec3(toDesired / static_cast<double>(distance)), distance, filter);
        if (hit.hit && !hit.isSensor) {
            const double allowed =
                std::max<double>(static_cast<double>(config.minDistance),
                                 static_cast<double>(hit.fraction * distance) -
                                     static_cast<double>(config.collisionPadding));
            cameraPosition = target + toDesired * (allowed / static_cast<double>(distance));
            collided = true;
        }
    }
    if (snap) {
        ioState.position = cameraPosition;
        ioState.target = target;
    } else {
        const float blend = 1.0f - std::exp(-config.smoothing * deltaSeconds);
        ioState.position = glm::mix(ioState.position, cameraPosition, static_cast<double>(blend));
        ioState.target = glm::mix(ioState.target, target, static_cast<double>(blend));
    }
    if (glm::length(ioState.target - ioState.position) > 1.0e-4) {
        ioState.forward = glm::normalize(glm::vec3(ioState.target - ioState.position));
    }
    ioState.up = glm::vec3(0.0f, 1.0f, 0.0f);
    ioState.fovDegrees = config.fovDegrees;
    ioState.collided = collided;
}

} // namespace ge::physics
