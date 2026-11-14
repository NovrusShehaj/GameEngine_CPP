// tests/m7_vehicle_tests.cpp
// M7-07 Jolt vehicles, enter/exit, damage, chase camera and vehicle audio.
#include "audio/audio.h"
#include "audio/vehicle_audio.h"
#include "physics/physics_world.h"
#include "physics/vehicle.h"
#include "testing_framework.h"

#include <glm/gtc/quaternion.hpp>

#include <cmath>
#include <memory>
#include <vector>

using namespace ge;
using namespace ge::physics;

namespace
{

void makeGround(PhysicsWorld& world)
{
    BodyDesc ground;
    ground.shape = ShapeDesc::box(glm::vec3(400.0f, 0.5f, 400.0f));
    ground.motion = MotionType::Static;
    ground.layer = ObjectLayer::Static;
    ground.position = glm::dvec3(0.0, -0.5, 0.0);
    REQUIRE(world.createBody(ground) != 0);
}

audio::RecordingBackend::DecodedClip makeTone(float frequency, float seconds)
{
    audio::RecordingBackend::DecodedClip clip;
    clip.sampleRate = 48000;
    clip.channels = 1;
    clip.frameCount = static_cast<std::uint64_t>(seconds * 48000.0f);
    clip.samples.resize(static_cast<std::size_t>(clip.frameCount));
    for (std::size_t i = 0; i < clip.samples.size(); ++i) {
        clip.samples[i] =
            0.25f * std::sin(6.2831853f * frequency * static_cast<float>(i) / 48000.0f);
    }
    return clip;
}

} // namespace

TEST_CASE("M7-07 vehicle config has four wheels and tuned defaults")
{
    const VehicleConfig config;
    CHECK(config.massKg == 1450.0f);
    CHECK(config.maxSteerDegrees > 30.0f);
    CHECK(config.gearRatios[0] > config.gearRatios[5]);
    CHECK(config.wheels[0].maxSteerDegrees > 0.0f);
    CHECK(config.wheels[2].maxSteerDegrees == 0.0f);
    CHECK(config.wheels[2].maxHandBrakeTorque > 0.0f);
    CHECK(config.antiRollFront > 0.0f);
}

TEST_CASE("M7-07 vehicle settles on the ground, drives, steers, enters and exits")
{
    PhysicsWorldConfig physicsConfig;
    physicsConfig.workerThreads = 1;
    physicsConfig.maxBodies = 64;
    PhysicsWorld world(physicsConfig);
    makeGround(world);

    VehicleConfig config;
    Vehicle car(world, config);
    REQUIRE(car.spawn(glm::dvec3(0.0, 1.1, 0.0), 0.0f));
    CHECK(car.isSpawned());
    CHECK(car.bodyId() != 0);

    for (int i = 0; i < 180; ++i) {
        car.update(1.0f / 60.0f);
        REQUIRE(world.step());
    }
    VehicleState settled = car.state();
    CHECK(settled.spawned);
    CHECK(settled.onGround);
    CHECK(settled.speedKph < 5.0f);
    CHECK(std::abs(settled.position.y - 0.85) < 0.5);
    bool anyContact = false;
    for (const VehicleWheelState& wheel : settled.wheels) {
        anyContact = anyContact || wheel.contact;
    }
    CHECK(anyContact);

    CHECK(car.enter(Entity{}));
    CHECK(car.occupied());
    CHECK(!car.enter(Entity{}));
    car.exit();
    CHECK(!car.occupied());

    VehicleInput drive;
    drive.throttle = 1.0f;
    car.setInput(drive);
    for (int i = 0; i < 600; ++i) {
        car.update(1.0f / 60.0f);
        REQUIRE(world.step());
    }
    VehicleState moving = car.state();
    CHECK(moving.speedKph > 25.0f);
    CHECK(moving.forwardSpeed > 0.0f);
    CHECK(moving.position.z > 5.0);
    CHECK(moving.engineRpm > 900.0f);
    CHECK(moving.gear >= 0);

    VehicleInput turn;
    turn.throttle = 0.35f;
    turn.steer = 1.0f;
    car.setInput(turn);
    const glm::quat beforeRotation = car.state().rotation;
    for (int i = 0; i < 120; ++i) {
        car.update(1.0f / 60.0f);
        REQUIRE(world.step());
    }
    const glm::quat afterRotation = car.state().rotation;
    CHECK(glm::dot(beforeRotation, afterRotation) < 0.9999f);
    CHECK(std::abs(car.state().wheels[0].steerAngleRadians) > 0.02f);

    VehicleCameraConfig cameraConfig;
    VehicleCameraState camera;
    car.updateCamera(cameraConfig, 1.0f / 60.0f, camera, true);
    CHECK(camera.position != camera.target);
    CHECK(glm::dot(glm::vec3(camera.position - car.state().position), car.state().forward) < 0.0f);
    CHECK(camera.fovDegrees == cameraConfig.fovDegrees);
}

TEST_CASE("M7-07 vehicle damage reduces health and engine output, and repair restores it")
{
    PhysicsWorldConfig physicsConfig;
    physicsConfig.workerThreads = 1;
    PhysicsWorld world(physicsConfig);
    makeGround(world);
    Vehicle car(world);
    REQUIRE(car.spawn(glm::dvec3(0.0, 1.0, 0.0)));

    const float before = car.health();
    car.applyDamage(400.0f, glm::dvec3(-1.0, 0.5, 0.0));
    CHECK(car.health() < before);
    CHECK(car.state().damageFraction > 0.3f);
    CHECK(car.state().damaged);
    car.repair();
    CHECK(car.health() == car.config().maxHealth);
    CHECK(car.state().damageFraction == 0.0f);
    CHECK(!car.state().damaged);
}

TEST_CASE("M7-07 vehicle survives an origin rebase and keeps its body id")
{
    PhysicsWorldConfig physicsConfig;
    physicsConfig.workerThreads = 1;
    PhysicsWorld world(physicsConfig);
    makeGround(world);
    Vehicle car(world);
    REQUIRE(car.spawn(glm::dvec3(5000.0, 1.1, 5000.0)));
    for (int i = 0; i < 60; ++i) {
        REQUIRE(world.step());
    }
    const std::uint32_t id = car.bodyId();
    const glm::dvec3 before = car.state().position;
    CHECK(world.shiftOrigin(glm::dvec3(4096.0, 0.0, 4096.0)) >= 1);
    const glm::dvec3 after = car.state().position;
    CHECK(std::abs(after.x - (before.x - 4096.0)) < 1e-2);
    CHECK(std::abs(after.z - (before.z - 4096.0)) < 1e-2);
    CHECK(car.bodyId() == id);
    CHECK(car.state().spawned);
}

TEST_CASE("M7-07 vehicle engine and tyre audio follow RPM and slip")
{
    const assets::AssetGuid engineGuid =
        assets::AssetGuid::fromPathDeterministic("audio/engine_loop.geaudio");
    const assets::AssetGuid tyreGuid =
        assets::AssetGuid::fromPathDeterministic("audio/tyre_loop.geaudio");
    auto backend = std::make_unique<audio::RecordingBackend>();
    auto* rawBackend = backend.get();
    rawBackend->addClip(engineGuid, makeTone(80.0f, 1.0f));
    rawBackend->addClip(tyreGuid, makeTone(240.0f, 1.0f));
    audio::AudioConfig audioConfig;
    audio::AudioSystem audio(std::move(backend), audioConfig);

    audio::VehicleAudioConfig config;
    config.engineLoop = engineGuid;
    config.tyreLoop = tyreGuid;
    audio::VehicleAudioEmitter emitter;
    REQUIRE(emitter.start(audio, config, glm::dvec3(0.0)));
    CHECK(emitter.active());
    CHECK(emitter.enginePitch() > 0.0f);

    VehicleState idle;
    idle.spawned = true;
    idle.engineRpm = 900.0f;
    emitter.update(audio, idle, glm::dvec3(0.0), 1.0f / 60.0f);
    const float idlePitch = emitter.enginePitch();
    const float idleVolume = emitter.engineVolume();

    VehicleState fast;
    fast.spawned = true;
    fast.engineRpm = 6500.0f;
    fast.wheels[2].skidding = true;
    fast.wheels[2].longitudinalSlip = 0.7f;
    emitter.update(audio, fast, glm::dvec3(0.0), 1.0f / 60.0f);
    CHECK(emitter.enginePitch() > idlePitch);
    CHECK(emitter.engineVolume() > idleVolume);
    CHECK(emitter.skidding());
    CHECK(emitter.tyreVolume() > 0.5f);
    CHECK(audio.activeVoiceCount() >= 1);
    audio.update(0.05f);
    CHECK(rawBackend->peak() > 0.0f);

    emitter.stop(audio);
    CHECK(!emitter.active());
    CHECK(emitter.engineVoice() == 0);
}
