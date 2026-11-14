// tests/m5_effects_tests.cpp
// M5-06: effects — GPU particle system (CPU simulation path), projected decals,
// tracers, muzzle flashes, screen effects.
//
// The particle system is exercised through its CPU simulation, which is the
// same integration the compute shader performs and the path a headless build
// uses (D-10). The GPU path is covered by the real-GL suite.
#include "render/effects.h"
#include "render/particles.h"

#include "testing_framework.h"

#include <cmath>

using namespace ge;
using namespace ge::render;

namespace
{

ParticleSpawn makeSpawn(const glm::vec3& position, float lifetime = 1.0f)
{
    ParticleSpawn spawn;
    spawn.position = position;
    spawn.velocity = glm::vec3(0.0f);
    spawn.lifetime = lifetime;
    spawn.startSize = 0.2f;
    spawn.endSize = 0.0f;
    spawn.startColor = glm::vec4(1.0f, 1.0f, 1.0f, 1.0f);
    spawn.endColor = glm::vec4(1.0f, 1.0f, 1.0f, 0.0f);
    spawn.acceleration = glm::vec3(0.0f);
    spawn.drag = 0.0f;
    spawn.atlasRect = glm::vec4(0.0f, 0.0f, 1.0f, 1.0f);
    return spawn;
}

ParticleSystemConfig cpuConfig(std::size_t maxParticles = 1024)
{
    ParticleSystemConfig config;
    config.maxParticles = maxParticles;
    config.cpuSimulation = true;
    return config;
}

} // namespace

// ---------------------------------------------------------------------------
// Particle emission
// ---------------------------------------------------------------------------
TEST_CASE("m5-06 a particle system with no device simulates on the CPU")
{
    ParticleSystem particles(nullptr, nullptr, cpuConfig());
    CHECK(particles.config().cpuSimulation);
    CHECK(particles.maxParticles() == 1024);
    CHECK(particles.aliveCount() == 0);
}

TEST_CASE("m5-06 emitting a particle makes it alive")
{
    ParticleSystem particles(nullptr, nullptr, cpuConfig());
    REQUIRE(particles.emit(makeSpawn(glm::vec3(0.0f))));
    CHECK(particles.aliveCount() == 1);
    CHECK(particles.emittedTotal() == 1);
    CHECK(particles.droppedTotal() == 0);

    const std::vector<ParticleState>& state = particles.cpuParticles();
    REQUIRE(state.size() == 1024);
    CHECK(state[0].alive == 1);
    CHECK(std::abs(state[0].lifetime - 1.0f) < 1e-5f);
}

TEST_CASE("m5-06 a particle dies when its lifetime expires")
{
    ParticleSystem particles(nullptr, nullptr, cpuConfig());
    REQUIRE(particles.emit(makeSpawn(glm::vec3(0.0f), 0.5f)));
    CHECK(particles.aliveCount() == 1);

    particles.update(0.25f);
    CHECK(particles.aliveCount() == 1);

    particles.update(0.3f);
    CHECK(particles.aliveCount() == 0);
}

TEST_CASE("m5-06 gravity accelerates a particle downward")
{
    ParticleSystem particles(nullptr, nullptr, cpuConfig());
    ParticleSpawn spawn = makeSpawn(glm::vec3(0.0f, 10.0f, 0.0f), 10.0f);
    spawn.acceleration = glm::vec3(0.0f, -9.81f, 0.0f);
    REQUIRE(particles.emit(spawn));

    for (int i = 0; i < 60; ++i) {
        particles.update(1.0f / 60.0f);
    }
    const ParticleState& state = particles.cpuParticles()[0];
    // After one second of free fall the particle is about 4.9 m lower.
    CHECK(state.position.y < 10.0f);
    CHECK(state.position.y > 4.0f);
    CHECK(state.velocity.y < 0.0f);
}

TEST_CASE("m5-06 drag slows a particle down")
{
    ParticleSystem particles(nullptr, nullptr, cpuConfig());
    ParticleSpawn spawn = makeSpawn(glm::vec3(0.0f), 10.0f);
    spawn.velocity = glm::vec3(10.0f, 0.0f, 0.0f);
    spawn.drag = 2.0f;
    REQUIRE(particles.emit(spawn));

    for (int i = 0; i < 60; ++i) {
        particles.update(1.0f / 60.0f);
    }
    const ParticleState& state = particles.cpuParticles()[0];
    // Exponential decay at 2/s over one second leaves ~13.5% of the speed.
    CHECK(state.velocity.x < 2.0f);
    CHECK(state.velocity.x > 0.5f);
}

TEST_CASE("m5-06 a particle pool reports exhaustion instead of overrunning")
{
    ParticleSystem particles(nullptr, nullptr, cpuConfig(4));
    for (int i = 0; i < 4; ++i) {
        CHECK(particles.emit(makeSpawn(glm::vec3(static_cast<float>(i), 0.0f, 0.0f))));
    }
    CHECK(particles.aliveCount() == 4);
    CHECK(!particles.emit(makeSpawn(glm::vec3(0.0f))));
    CHECK(particles.droppedTotal() == 1);
    CHECK(particles.aliveCount() == 4);
}

TEST_CASE("m5-06 a freed slot is reused")
{
    ParticleSystem particles(nullptr, nullptr, cpuConfig(2));
    REQUIRE(particles.emit(makeSpawn(glm::vec3(0.0f), 0.1f)));
    REQUIRE(particles.emit(makeSpawn(glm::vec3(1.0f, 0.0f, 0.0f), 10.0f)));
    CHECK(particles.aliveCount() == 2);

    // Let the short-lived one expire.
    particles.update(0.2f);
    CHECK(particles.aliveCount() == 1);

    // And emit again: the freed slot is reused rather than dropped.
    CHECK(particles.emit(makeSpawn(glm::vec3(2.0f, 0.0f, 0.0f), 10.0f)));
    CHECK(particles.aliveCount() == 2);
    CHECK(particles.droppedTotal() == 0);
}

TEST_CASE("m5-06 clear removes every particle")
{
    ParticleSystem particles(nullptr, nullptr, cpuConfig());
    for (int i = 0; i < 10; ++i) {
        particles.emit(makeSpawn(glm::vec3(0.0f)));
    }
    REQUIRE(particles.aliveCount() == 10);
    particles.clear();
    CHECK(particles.aliveCount() == 0);
}

TEST_CASE("m5-06 a negative delta time does not move particles backwards")
{
    ParticleSystem particles(nullptr, nullptr, cpuConfig());
    REQUIRE(particles.emit(makeSpawn(glm::vec3(0.0f), 1.0f)));
    particles.update(-5.0f);
    CHECK(particles.aliveCount() == 1);
    CHECK(particles.cpuParticles()[0].age >= 0.0f);
}

// ---------------------------------------------------------------------------
// Emitters
// ---------------------------------------------------------------------------
TEST_CASE("m5-06 an emitter spawns at its rate")
{
    ParticleSystem particles(nullptr, nullptr, cpuConfig());
    ParticleEmitter emitter;
    emitter.name = "smoke";
    emitter.rate = 60.0f; // one per frame at 60 Hz
    emitter.looping = true;
    emitter.enabled = true;
    emitter.speedMin = 1.0f;
    emitter.speedMax = 1.0f;
    emitter.spreadRadians = 0.0f;
    emitter.templateSpawn = makeSpawn(glm::vec3(0.0f), 10.0f);
    emitter.templateSpawn.acceleration = glm::vec3(0.0f);
    REQUIRE(particles.addEmitter(emitter) == 0);
    CHECK(particles.emitterCount() == 1);

    for (int i = 0; i < 10; ++i) {
        particles.update(1.0f / 60.0f);
    }
    // Ten frames at 60/s is about ten particles.
    CHECK(particles.aliveCount() >= 9);
    CHECK(particles.aliveCount() <= 11);
}

TEST_CASE("m5-06 a disabled emitter spawns nothing")
{
    ParticleSystem particles(nullptr, nullptr, cpuConfig());
    ParticleEmitter emitter;
    emitter.name = "smoke";
    emitter.rate = 60.0f;
    emitter.enabled = false;
    emitter.templateSpawn = makeSpawn(glm::vec3(0.0f), 10.0f);
    particles.addEmitter(emitter);

    for (int i = 0; i < 10; ++i) {
        particles.update(1.0f / 60.0f);
    }
    CHECK(particles.aliveCount() == 0);
}

TEST_CASE("m5-06 a burst emits its count immediately")
{
    ParticleSystem particles(nullptr, nullptr, cpuConfig());
    ParticleEmitter emitter;
    emitter.name = "impact";
    emitter.rate = 0.0f;
    emitter.burst = 12;
    emitter.speedMin = 2.0f;
    emitter.speedMax = 4.0f;
    emitter.templateSpawn = makeSpawn(glm::vec3(0.0f), 10.0f);
    particles.addEmitter(emitter);

    particles.triggerBurst("impact", glm::vec3(1.0f, 2.0f, 3.0f));
    CHECK(particles.aliveCount() == 12);

    // The burst particles start at the trigger position (within the emitter's
    // spawn volume, which is zero here).
    const ParticleState& state = particles.cpuParticles()[0];
    CHECK(std::abs(state.position.x - 1.0f) < 1e-4f);
    CHECK(std::abs(state.position.y - 2.0f) < 1e-4f);
    CHECK(std::abs(state.position.z - 3.0f) < 1e-4f);
}

TEST_CASE("m5-06 a burst's particles have speeds inside the configured range")
{
    ParticleSystem particles(nullptr, nullptr, cpuConfig());
    ParticleEmitter emitter;
    emitter.name = "spark";
    emitter.burst = 32;
    emitter.speedMin = 2.0f;
    emitter.speedMax = 4.0f;
    emitter.direction = glm::vec3(0.0f, 1.0f, 0.0f);
    emitter.spreadRadians = 0.5f;
    emitter.templateSpawn = makeSpawn(glm::vec3(0.0f), 10.0f);
    particles.addEmitter(emitter);
    particles.triggerBurst("spark", glm::vec3(0.0f));

    for (const ParticleState& state : particles.cpuParticles()) {
        if (state.alive == 0) {
            continue;
        }
        const float speed = glm::length(state.velocity);
        CHECK(speed >= 1.99f);
        CHECK(speed <= 4.01f);
    }
}

TEST_CASE("m5-06 an emitter's RNG is deterministic")
{
    auto run = [] {
        ParticleSystem particles(nullptr, nullptr, cpuConfig());
        ParticleEmitter emitter;
        emitter.name = "spark";
        emitter.burst = 16;
        emitter.speedMin = 1.0f;
        emitter.speedMax = 5.0f;
        emitter.spreadRadians = 0.8f;
        emitter.templateSpawn = makeSpawn(glm::vec3(0.0f), 10.0f);
        particles.addEmitter(emitter);
        particles.triggerBurst("spark", glm::vec3(0.0f));
        std::vector<glm::vec3> velocities;
        for (const ParticleState& state : particles.cpuParticles()) {
            if (state.alive != 0) {
                velocities.push_back(state.velocity);
            }
        }
        return velocities;
    };

    const std::vector<glm::vec3> first = run();
    const std::vector<glm::vec3> second = run();
    REQUIRE(first.size() == second.size());
    for (std::size_t i = 0; i < first.size(); ++i) {
        CHECK(first[i] == second[i]);
    }
}

TEST_CASE("m5-06 emitter lookup, replacement and removal work by name")
{
    ParticleSystem particles(nullptr, nullptr, cpuConfig());
    ParticleEmitter emitter;
    emitter.name = "smoke";
    emitter.rate = 10.0f;
    emitter.templateSpawn = makeSpawn(glm::vec3(0.0f));
    const std::size_t index = particles.addEmitter(emitter);
    CHECK(index == 0);
    CHECK(particles.findEmitter("smoke") != nullptr);
    CHECK(particles.findEmitter("nope") == nullptr);

    // Re-adding the same name replaces rather than duplicating.
    emitter.rate = 20.0f;
    CHECK(particles.addEmitter(emitter) == 0);
    CHECK(particles.emitterCount() == 1);
    CHECK(std::abs(particles.findEmitter("smoke")->rate - 20.0f) < 1e-5f);

    CHECK(particles.removeEmitter("smoke"));
    CHECK(particles.emitterCount() == 0);
    CHECK(!particles.removeEmitter("smoke"));
}

TEST_CASE("m5-06 an emitter can be moved and enabled at runtime")
{
    ParticleSystem particles(nullptr, nullptr, cpuConfig());
    ParticleEmitter emitter;
    emitter.name = "muzzle";
    emitter.rate = 0.0f;
    emitter.burst = 4;
    emitter.templateSpawn = makeSpawn(glm::vec3(0.0f), 10.0f);
    particles.addEmitter(emitter);

    particles.setEmitterPosition("muzzle", glm::vec3(5.0f, 1.0f, 2.0f));
    particles.triggerBurst("muzzle", glm::vec3(5.0f, 1.0f, 2.0f));
    REQUIRE(particles.aliveCount() == 4);
    CHECK(std::abs(particles.cpuParticles()[0].position.x - 5.0f) < 1e-4f);

    particles.setEmitterEnabled("muzzle", false);
    CHECK(!particles.findEmitter("muzzle")->enabled);
}

TEST_CASE("m5-06 triggering an unknown emitter is a no-op")
{
    ParticleSystem particles(nullptr, nullptr, cpuConfig());
    particles.triggerBurst("nope", glm::vec3(0.0f));
    CHECK(particles.aliveCount() == 0);
}

// ---------------------------------------------------------------------------
// Decals
// ---------------------------------------------------------------------------
TEST_CASE("m5-06 a decal is placed and aged out")
{
    Effects effects;
    Decal decal;
    decal.position = glm::vec3(1.0f, 0.0f, 2.0f);
    decal.normal = glm::vec3(0.0f, 1.0f, 0.0f);
    decal.lifetime = 2.0f;
    const std::size_t index = effects.addDecal(decal);
    CHECK(index == 0);
    CHECK(effects.decalCount() == 1);

    effects.update(1.0f);
    CHECK(effects.decalCount() == 1);
    effects.update(1.5f);
    CHECK(effects.decalCount() == 0);
}

TEST_CASE("m5-06 a permanent decal never expires")
{
    Effects effects;
    Decal decal;
    decal.lifetime = 0.0f;
    effects.addDecal(decal);
    for (int i = 0; i < 100; ++i) {
        effects.update(1.0f);
    }
    CHECK(effects.decalCount() == 1);
}

TEST_CASE("m5-06 the decal pool recycles the oldest when full")
{
    EffectsConfig config;
    config.maxDecals = 4;
    config.recycleOldestDecal = true;
    Effects effects(config);

    for (int i = 0; i < 4; ++i) {
        Decal decal;
        decal.position = glm::vec3(static_cast<float>(i), 0.0f, 0.0f);
        effects.addDecal(decal);
        effects.update(0.1f);
    }
    REQUIRE(effects.decalCount() == 4);

    // A fifth decal recycles the oldest (the one at x = 0).
    Decal fresh;
    fresh.position = glm::vec3(99.0f, 0.0f, 0.0f);
    effects.addDecal(fresh);
    CHECK(effects.decalCount() == 4);
    CHECK(effects.decalsDropped() == 1);

    bool foundFresh = false;
    bool foundOldest = false;
    for (const Decal& decal : effects.decals()) {
        if (std::abs(decal.position.x - 99.0f) < 1e-4f) {
            foundFresh = true;
        }
        if (std::abs(decal.position.x) < 1e-4f) {
            foundOldest = true;
        }
    }
    CHECK(foundFresh);
    CHECK(!foundOldest);
}

TEST_CASE("m5-06 a full decal pool drops new decals when recycling is off")
{
    EffectsConfig config;
    config.maxDecals = 2;
    config.recycleOldestDecal = false;
    Effects effects(config);
    Decal decal;
    CHECK(effects.addDecal(decal) == 0);
    CHECK(effects.addDecal(decal) == 1);
    CHECK(effects.addDecal(decal) == Effects::kNoIndex);
    CHECK(effects.decalCount() == 2);
    CHECK(effects.decalsDropped() == 1);
}

TEST_CASE("m5-06 clearDecals removes every decal")
{
    Effects effects;
    for (int i = 0; i < 5; ++i) {
        effects.addDecal(Decal{});
    }
    REQUIRE(effects.decalCount() == 5);
    effects.clearDecals();
    CHECK(effects.decalCount() == 0);
}

// ---------------------------------------------------------------------------
// Tracers
// ---------------------------------------------------------------------------
TEST_CASE("m5-06 a tracer is added and expires")
{
    Effects effects;
    Tracer tracer;
    tracer.from = glm::vec3(0.0f);
    tracer.to = glm::vec3(0.0f, 0.0f, -50.0f);
    tracer.lifetime = 0.1f;
    CHECK(effects.addTracer(tracer) == 0);
    CHECK(effects.tracerCount() == 1);

    effects.update(0.05f);
    CHECK(effects.tracerCount() == 1);
    effects.update(0.1f);
    CHECK(effects.tracerCount() == 0);
}

TEST_CASE("m5-06 a tracer's head advances at its speed")
{
    Tracer tracer;
    tracer.from = glm::vec3(0.0f);
    tracer.to = glm::vec3(0.0f, 0.0f, -100.0f);
    tracer.speed = 200.0f; // covers 100 m in 0.5 s
    tracer.age = 0.0f;
    CHECK(std::abs(Effects::tracerHead(tracer)) < 1e-5f);

    tracer.age = 0.25f;
    CHECK(std::abs(Effects::tracerHead(tracer) - 0.5f) < 1e-4f);

    tracer.age = 0.5f;
    CHECK(std::abs(Effects::tracerHead(tracer) - 1.0f) < 1e-4f);

    // It never exceeds the full segment.
    tracer.age = 10.0f;
    CHECK(std::abs(Effects::tracerHead(tracer) - 1.0f) < 1e-4f);
}

TEST_CASE("m5-06 a tracer with zero speed is fully visible immediately")
{
    Tracer tracer;
    tracer.from = glm::vec3(0.0f);
    tracer.to = glm::vec3(0.0f, 0.0f, -10.0f);
    tracer.speed = 0.0f;
    CHECK(std::abs(Effects::tracerHead(tracer) - 1.0f) < 1e-5f);
}

TEST_CASE("m5-06 a degenerate tracer does not divide by zero")
{
    Tracer tracer;
    tracer.from = glm::vec3(1.0f, 2.0f, 3.0f);
    tracer.to = glm::vec3(1.0f, 2.0f, 3.0f);
    tracer.speed = 100.0f;
    CHECK(std::isfinite(Effects::tracerHead(tracer)));
}

// ---------------------------------------------------------------------------
// Muzzle flashes
// ---------------------------------------------------------------------------
TEST_CASE("m5-06 a muzzle flash decays and expires")
{
    Effects effects;
    MuzzleFlash flash;
    flash.lifetime = 0.05f;
    flash.lightIntensity = 10.0f;
    CHECK(effects.addMuzzleFlash(flash) == 0);
    CHECK(effects.muzzleFlashCount() == 1);

    // At birth the light is at full intensity.
    CHECK(std::abs(effects.muzzleFlashLightIntensity() - 10.0f) < 1e-4f);

    effects.update(0.025f);
    // Halfway through, the quadratic decay leaves a quarter.
    CHECK(effects.muzzleFlashLightIntensity() < 10.0f);
    CHECK(effects.muzzleFlashLightIntensity() > 0.0f);

    effects.update(0.05f);
    CHECK(effects.muzzleFlashCount() == 0);
    CHECK(std::abs(effects.muzzleFlashLightIntensity()) < 1e-5f);
}

TEST_CASE("m5-06 several muzzle flashes sum their light")
{
    Effects effects;
    MuzzleFlash flash;
    flash.lifetime = 1.0f;
    flash.lightIntensity = 5.0f;
    effects.addMuzzleFlash(flash);
    effects.addMuzzleFlash(flash);
    CHECK(std::abs(effects.muzzleFlashLightIntensity() - 10.0f) < 1e-4f);
}

// ---------------------------------------------------------------------------
// Screen effects
// ---------------------------------------------------------------------------
TEST_CASE("m5-06 a damage flash rises and falls")
{
    Effects effects;
    effects.triggerScreenEffect(ScreenEffectKind::DamageFlash, 1.0f, 0.4f);
    CHECK(effects.activeScreenEffectCount() == 1);

    // At birth the envelope is at zero (it rises over the first 15%).
    CHECK(effects.screenEffects().damageFlash < 0.1f);

    effects.update(0.08f); // past the rise
    const float peak = effects.screenEffects().damageFlash;
    CHECK(peak > 0.5f);

    effects.update(0.2f);
    CHECK(effects.screenEffects().damageFlash < peak);

    effects.update(0.3f);
    CHECK(effects.activeScreenEffectCount() == 0);
    CHECK(effects.screenEffects().damageFlash < 1e-5f);
}

TEST_CASE("m5-06 re-triggering a screen effect refreshes rather than stacking")
{
    Effects effects;
    effects.triggerScreenEffect(ScreenEffectKind::HitMarker, 1.0f, 0.2f);
    effects.update(0.1f);
    const std::size_t count = effects.activeScreenEffectCount();

    effects.triggerScreenEffect(ScreenEffectKind::HitMarker, 1.0f, 0.2f);
    CHECK(effects.activeScreenEffectCount() == count);
    // The age was reset, so the envelope is back near its start.
    CHECK(effects.screenEffects().hitMarker < 0.5f);
}

TEST_CASE("m5-06 a persistent screen effect holds its intensity")
{
    Effects effects;
    effects.setPersistentScreenEffect(ScreenEffectKind::LowHealth, 0.7f);
    CHECK(std::abs(effects.screenEffects().lowHealth - 0.7f) < 1e-5f);

    // It does not decay with time.
    for (int i = 0; i < 100; ++i) {
        effects.update(1.0f);
    }
    CHECK(std::abs(effects.screenEffects().lowHealth - 0.7f) < 1e-5f);

    effects.setPersistentScreenEffect(ScreenEffectKind::LowHealth, 0.0f);
    CHECK(std::abs(effects.screenEffects().lowHealth) < 1e-5f);
}

TEST_CASE("m5-06 a persistent effect's intensity is clamped")
{
    Effects effects;
    effects.setPersistentScreenEffect(ScreenEffectKind::SpeedBlur, 5.0f);
    CHECK(std::abs(effects.screenEffects().speedBlur - 1.0f) < 1e-5f);
    effects.setPersistentScreenEffect(ScreenEffectKind::SpeedBlur, -1.0f);
    CHECK(std::abs(effects.screenEffects().speedBlur) < 1e-5f);
}

TEST_CASE("m5-06 a screen effect's colour is carried through")
{
    Effects effects;
    effects.triggerScreenEffect(ScreenEffectKind::DamageFlash, 1.0f, 0.5f,
                                glm::vec4(0.2f, 0.9f, 0.1f, 1.0f));
    const ScreenEffectState state = effects.screenEffects();
    CHECK(std::abs(state.damageColor.x - 0.2f) < 1e-5f);
    CHECK(std::abs(state.damageColor.y - 0.9f) < 1e-5f);
}

TEST_CASE("m5-06 triggering None or Count is ignored")
{
    Effects effects;
    effects.triggerScreenEffect(ScreenEffectKind::None, 1.0f, 1.0f);
    effects.triggerScreenEffect(ScreenEffectKind::Count, 1.0f, 1.0f);
    CHECK(effects.activeScreenEffectCount() == 0);
}

TEST_CASE("m5-06 clear resets every effect pool")
{
    Effects effects;
    effects.addDecal(Decal{});
    effects.addTracer(Tracer{});
    effects.addMuzzleFlash(MuzzleFlash{});
    effects.triggerScreenEffect(ScreenEffectKind::DamageFlash, 1.0f, 1.0f);
    effects.setPersistentScreenEffect(ScreenEffectKind::LowHealth, 1.0f);

    effects.clear();
    CHECK(effects.decalCount() == 0);
    CHECK(effects.tracerCount() == 0);
    CHECK(effects.muzzleFlashCount() == 0);
    CHECK(effects.activeScreenEffectCount() == 0);
    CHECK(std::abs(effects.screenEffects().lowHealth) < 1e-5f);
}

TEST_CASE("m5-06 a negative delta time does not age effects backwards")
{
    Effects effects;
    Decal decal;
    decal.lifetime = 1.0f;
    effects.addDecal(decal);
    effects.update(-5.0f);
    CHECK(effects.decalCount() == 1);
    CHECK(effects.decals()[0].age >= 0.0f);
}
