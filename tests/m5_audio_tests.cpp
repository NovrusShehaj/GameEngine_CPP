// tests/m5_audio_tests.cpp
// M5-05: audio — 3D voices, attenuation, occlusion via physics queries, mixer
// buses, streaming music.
//
// The recording backend captures what the mixer produced, so every assertion
// here is about real mixed samples rather than about calls having been made.
#include "audio/audio.h"

#include "physics/physics_layers.h"
#include "physics/physics_world.h"
#include "testing_framework.h"

#include <cmath>
#include <memory>

using namespace ge;
using namespace ge::audio;

namespace
{

// A GUID with a specific value, so a test can tell clips apart.
assets::AssetGuid guid(std::uint64_t value)
{
    assets::AssetGuid g;
    g.hi = value;
    g.lo = value * 2654435761ull;
    return g;
}


// A decoded clip of a constant DC value, which makes gain assertions exact.
AudioBackend::DecodedClip makeConstant(std::uint32_t frames, float value = 0.5f,
                                       std::uint32_t channels = 1)
{
    AudioBackend::DecodedClip clip;
    clip.sampleRate = 48000;
    clip.channels = channels;
    clip.frameCount = frames;
    clip.samples.assign(static_cast<std::size_t>(frames) * channels, value);
    return clip;
}

// Builds a system over a recording backend and registers one clip.
struct AudioFixture {
    RecordingBackend* backend = nullptr;
    std::unique_ptr<AudioSystem> system;
    assets::AssetGuid clip = guid(1);

    explicit AudioFixture(float clipValue = 0.5f, std::size_t maxVoices = 64)
    {
        auto owned = std::make_unique<RecordingBackend>();
        backend = owned.get();
        backend->addClip(clip, makeConstant(48000, clipValue));
        AudioConfig config;
        config.maxVoices = maxVoices;
        config.blockFrames = 256;
        system = std::make_unique<AudioSystem>(std::move(owned), config);
    }

    void registerClip(const assets::AssetGuid& id, AudioBackend::DecodedClip decoded)
    {
        backend->addClip(id, std::move(decoded));
    }
};

} // namespace

// ---------------------------------------------------------------------------
// Bus names
// ---------------------------------------------------------------------------
TEST_CASE("m5-05 bus names round-trip")
{
    for (std::size_t i = 0; i < static_cast<std::size_t>(Bus::Count); ++i) {
        const Bus bus = static_cast<Bus>(i);
        CHECK(busFromName(busName(bus)) == bus);
    }
    CHECK(busFromName("Nope") == Bus::Count);
    CHECK(busFromName("") == Bus::Count);
}

// ---------------------------------------------------------------------------
// Backends
// ---------------------------------------------------------------------------
TEST_CASE("m5-05 the null backend runs silently and refuses to decode")
{
    auto backend = createNullBackend();
    REQUIRE(backend != nullptr);
    CHECK(backend->start(48000, 2));
    CHECK(backend->isRunning());
    CHECK(backend->sampleRate() == 48000);
    CHECK(backend->channels() == 2);

    AudioBackend::DecodedClip clip;
    std::string error;
    CHECK(!backend->decode(guid(1), clip, &error));
    CHECK(!error.empty());

    // Submitting is a no-op, not a crash.
    const float samples[8] = {};
    backend->submit(samples, 4);
    backend->stop();
    CHECK(!backend->isRunning());
}

TEST_CASE("m5-05 a system with no backend mixes silently rather than failing")
{
    AudioSystem system(nullptr);
    // The null backend cannot decode, so a play attempt is refused but the
    // system keeps running.
    const VoiceId voice = system.play2D(guid(1));
    CHECK(voice == 0);
    CHECK(!system.lastError().empty());
    CHECK(system.update(1.0f / 60.0f) > 0);
}

// ---------------------------------------------------------------------------
// Voice lifecycle
// ---------------------------------------------------------------------------
TEST_CASE("m5-05 playing a clip starts a voice that produces audio")
{
    AudioFixture fixture;
    const VoiceId voice = fixture.system->play2D(fixture.clip, 1.0f);
    REQUIRE(voice != 0);
    CHECK(fixture.system->isPlaying(voice));
    CHECK(fixture.system->activeVoiceCount() == 1);

    fixture.system->update(1.0f / 60.0f);
    CHECK(!fixture.backend->recorded().empty());
    CHECK(fixture.backend->peak() > 0.01f);
}

TEST_CASE("m5-05 a non-looping voice stops at the end of its clip")
{
    AudioFixture fixture(0.5f);
    // A very short clip: 64 frames at 48 kHz is 1.3 ms.
    fixture.registerClip(guid(2), makeConstant(64, 0.5f));
    const VoiceId voice = fixture.system->play2D(guid(2), 1.0f);
    REQUIRE(voice != 0);
    CHECK(fixture.system->isPlaying(voice));

    // One block of 256 frames is four times the clip's length.
    fixture.system->update(1.0f / 60.0f);
    CHECK(!fixture.system->isPlaying(voice));
}

TEST_CASE("m5-05 a looping voice keeps playing")
{
    AudioFixture fixture;
    const VoiceDesc desc = [&] {
        VoiceDesc d;
        d.clip = fixture.clip;
        d.loop = true;
        d.spatialized = false;
        return d;
    }();
    const VoiceId voice = fixture.system->play(desc);
    REQUIRE(voice != 0);

    for (int i = 0; i < 20; ++i) {
        fixture.system->update(1.0f / 60.0f);
    }
    CHECK(fixture.system->isPlaying(voice));
}

TEST_CASE("m5-05 stopping a voice silences it")
{
    AudioFixture fixture;
    const VoiceId voice = fixture.system->play2D(fixture.clip, 1.0f);
    REQUIRE(voice != 0);
    fixture.system->update(1.0f / 60.0f);
    REQUIRE(fixture.backend->peak() > 0.01f);

    fixture.system->stop(voice);
    CHECK(!fixture.system->isPlaying(voice));
    CHECK(fixture.system->activeVoiceCount() == 0);

    fixture.backend->clearRecording();
    fixture.system->update(1.0f / 60.0f);
    CHECK(fixture.backend->peak() < 1e-6f);
}

TEST_CASE("m5-05 stopAll and stopBus clear the right voices")
{
    AudioFixture fixture;
    VoiceDesc sfx;
    sfx.clip = fixture.clip;
    sfx.bus = Bus::Sfx;
    sfx.spatialized = false;
    VoiceDesc music;
    music.clip = fixture.clip;
    music.bus = Bus::Music;
    music.spatialized = false;
    music.loop = true;

    const VoiceId sfxVoice = fixture.system->play(sfx);
    const VoiceId musicVoice = fixture.system->play(music);
    REQUIRE(sfxVoice != 0);
    REQUIRE(musicVoice != 0);
    CHECK(fixture.system->activeVoiceCount() == 2);

    fixture.system->stopBus(Bus::Sfx);
    CHECK(!fixture.system->isPlaying(sfxVoice));
    CHECK(fixture.system->isPlaying(musicVoice));

    fixture.system->stopAll();
    CHECK(fixture.system->activeVoiceCount() == 0);
}

TEST_CASE("m5-05 playing an unknown clip is refused with a reason")
{
    AudioFixture fixture;
    const VoiceId voice = fixture.system->play2D(guid(999), 1.0f);
    CHECK(voice == 0);
    CHECK(!fixture.system->lastError().empty());
    CHECK(fixture.system->activeVoiceCount() == 0);
}

TEST_CASE("m5-05 playing a clip with no samples is refused")
{
    AudioFixture fixture;
    fixture.registerClip(guid(3), makeConstant(0, 0.5f));
    const VoiceId voice = fixture.system->play2D(guid(3), 1.0f);
    CHECK(voice == 0);
    CHECK(!fixture.system->lastError().empty());
}

// ---------------------------------------------------------------------------
// Bus gains
// ---------------------------------------------------------------------------
TEST_CASE("m5-05 a bus gain scales every voice on it")
{
    AudioFixture fixture(0.5f);
    fixture.system->setBusGain(Bus::Master, 1.0f);
    fixture.system->setBusGain(Bus::Sfx, 1.0f);

    fixture.system->play2D(fixture.clip, 1.0f, Bus::Sfx);
    fixture.system->update(1.0f / 60.0f);
    const float fullGainPeak = fixture.backend->peak();
    REQUIRE(fullGainPeak > 0.01f);

    // Halving the bus gain halves the output.
    fixture.backend->clearRecording();
    fixture.system->setBusGain(Bus::Sfx, 0.5f);
    fixture.system->update(1.0f / 60.0f);
    const float halfGainPeak = fixture.backend->peak();
    CHECK(std::abs(halfGainPeak - fullGainPeak * 0.5f) < 0.02f);

    // The master bus multiplies on top.
    fixture.backend->clearRecording();
    fixture.system->setBusGain(Bus::Master, 0.5f);
    fixture.system->update(1.0f / 60.0f);
    const float quarterGainPeak = fixture.backend->peak();
    CHECK(std::abs(quarterGainPeak - fullGainPeak * 0.25f) < 0.02f);
}

TEST_CASE("m5-05 muting a bus silences it and unmuting restores it")
{
    AudioFixture fixture(0.5f);
    fixture.system->play2D(fixture.clip, 1.0f, Bus::Sfx);
    fixture.system->update(1.0f / 60.0f);
    REQUIRE(fixture.backend->peak() > 0.01f);

    fixture.system->setBusMuted(Bus::Sfx, true);
    CHECK(fixture.system->busMuted(Bus::Sfx));
    fixture.backend->clearRecording();
    fixture.system->update(1.0f / 60.0f);
    CHECK(fixture.backend->peak() < 1e-6f);

    fixture.system->setBusMuted(Bus::Sfx, false);
    fixture.backend->clearRecording();
    fixture.system->update(1.0f / 60.0f);
    CHECK(fixture.backend->peak() > 0.01f);
}

TEST_CASE("m5-05 muting the master bus silences everything")
{
    AudioFixture fixture(0.5f);
    fixture.system->play2D(fixture.clip, 1.0f, Bus::Sfx);
    fixture.system->play2D(fixture.clip, 1.0f, Bus::Music);
    fixture.system->setBusMuted(Bus::Master, true);
    fixture.system->update(1.0f / 60.0f);
    CHECK(fixture.backend->peak() < 1e-6f);
}

TEST_CASE("m5-05 a bus gain is clamped to a sane range")
{
    AudioFixture fixture;
    fixture.system->setBusGain(Bus::Sfx, 5.0f);
    CHECK(std::abs(fixture.system->busGain(Bus::Sfx) - 1.0f) < 1e-6f);
    fixture.system->setBusGain(Bus::Sfx, -2.0f);
    CHECK(std::abs(fixture.system->busGain(Bus::Sfx)) < 1e-6f);
    fixture.system->setBusGain(Bus::Sfx, std::nanf(""));
    CHECK(std::abs(fixture.system->busGain(Bus::Sfx)) < 1e-6f);
}

// ---------------------------------------------------------------------------
// Distance attenuation
// ---------------------------------------------------------------------------
TEST_CASE("m5-05 a 3D voice attenuates with distance")
{
    AudioFixture fixture(0.5f);
    fixture.system->setListener(glm::dvec3(0.0), glm::vec3(0.0f, 0.0f, -1.0f),
                                glm::vec3(0.0f, 1.0f, 0.0f));

    VoiceDesc desc;
    desc.clip = fixture.clip;
    desc.spatialized = true;
    desc.attenuation = AttenuationModel::Linear;
    desc.minDistance = 1.0f;
    desc.maxDistance = 11.0f;
    desc.position = glm::vec3(0.0f, 0.0f, 0.0f); // at the listener
    const VoiceId voice = fixture.system->play(desc);
    REQUIRE(voice != 0);

    fixture.system->update(1.0f / 60.0f);
    const float nearPeak = fixture.backend->peak();
    REQUIRE(nearPeak > 0.01f);

    // At the midpoint of the linear range the gain is 0.5.
    fixture.system->setVoicePosition(voice, glm::dvec3(0.0f, 0.0f, -6.0f));
    fixture.backend->clearRecording();
    fixture.system->update(1.0f / 60.0f);
    const float midPeak = fixture.backend->peak();
    CHECK(midPeak < nearPeak);
    CHECK(std::abs(midPeak - nearPeak * 0.5f) < 0.03f);

    // Beyond the max distance it is silent.
    fixture.system->setVoicePosition(voice, glm::dvec3(0.0f, 0.0f, -20.0f));
    fixture.backend->clearRecording();
    fixture.system->update(1.0f / 60.0f);
    CHECK(fixture.backend->peak() < 1e-6f);
}

TEST_CASE("m5-05 an inverse attenuation model falls off monotonically")
{
    AudioFixture fixture(0.5f);
    fixture.system->setListener(glm::dvec3(0.0), glm::vec3(0.0f, 0.0f, -1.0f),
                                glm::vec3(0.0f, 1.0f, 0.0f));

    VoiceDesc desc;
    desc.clip = fixture.clip;
    desc.spatialized = true;
    desc.attenuation = AttenuationModel::Inverse;
    desc.minDistance = 1.0f;
    desc.maxDistance = 100.0f;
    desc.rolloff = 1.0f;
    const VoiceId voice = fixture.system->play(desc);
    REQUIRE(voice != 0);

    float previous = 1.0f;
    for (double distance : {0.0, 2.0, 5.0, 10.0, 25.0}) {
        fixture.system->setVoicePosition(voice, glm::dvec3(0.0, 0.0, -distance));
        fixture.backend->clearRecording();
        fixture.system->update(1.0f / 60.0f);
        const float peak = fixture.backend->peak();
        CHECK(peak <= previous + 1e-4f);
        previous = peak;
    }
}

TEST_CASE("m5-05 a 2D voice does not attenuate with distance")
{
    AudioFixture fixture(0.5f);
    fixture.system->setListener(glm::dvec3(0.0), glm::vec3(0.0f, 0.0f, -1.0f),
                                glm::vec3(0.0f, 1.0f, 0.0f));

    VoiceDesc desc;
    desc.clip = fixture.clip;
    desc.spatialized = false;
    desc.attenuation = AttenuationModel::None;
    desc.position = glm::vec3(0.0f);
    const VoiceId voice = fixture.system->play(desc);
    REQUIRE(voice != 0);

    fixture.system->update(1.0f / 60.0f);
    const float nearPeak = fixture.backend->peak();

    fixture.system->setVoicePosition(voice, glm::dvec3(1000.0, 0.0, 0.0));
    fixture.backend->clearRecording();
    fixture.system->update(1.0f / 60.0f);
    const float farPeak = fixture.backend->peak();
    CHECK(std::abs(farPeak - nearPeak) < 0.01f);
}

// ---------------------------------------------------------------------------
// Cone attenuation
// ---------------------------------------------------------------------------
TEST_CASE("m5-05 a directional voice is quieter behind it")
{
    AudioFixture fixture(0.5f);
    fixture.system->setListener(glm::dvec3(0.0), glm::vec3(0.0f, 0.0f, -1.0f),
                                glm::vec3(0.0f, 1.0f, 0.0f));

    VoiceDesc desc;
    desc.clip = fixture.clip;
    desc.spatialized = true;
    desc.attenuation = AttenuationModel::None; // isolate the cone
    desc.innerConeRadians = glm::radians(30.0f);
    desc.outerConeRadians = glm::radians(60.0f);
    desc.outerConeGain = 0.1f;
    // The emitter sits at the origin facing -Z. A listener at -Z is in front of
    // it (inside the cone); a listener at +Z is behind it.
    desc.position = glm::vec3(0.0f, 0.0f, 0.0f);
    const VoiceId voice = fixture.system->play(desc);
    REQUIRE(voice != 0);

    fixture.system->setListener(glm::dvec3(0.0, 0.0, -5.0), glm::vec3(0.0f, 0.0f, -1.0f),
                                glm::vec3(0.0f, 1.0f, 0.0f));
    fixture.system->update(1.0f / 60.0f);
    const float inFrontPeak = fixture.backend->peak();
    REQUIRE(inFrontPeak > 0.01f);

    // Move the listener behind the emitter: it should be much quieter.
    fixture.system->setListener(glm::dvec3(0.0, 0.0, 5.0), glm::vec3(0.0f, 0.0f, -1.0f),
                                glm::vec3(0.0f, 1.0f, 0.0f));
    fixture.backend->clearRecording();
    fixture.system->update(1.0f / 60.0f);
    const float behindPeak = fixture.backend->peak();
    CHECK(behindPeak < inFrontPeak * 0.25f);
}

// ---------------------------------------------------------------------------
// Occlusion
// ---------------------------------------------------------------------------
TEST_CASE("m5-05 occlusion muffles a voice behind a wall")
{
    AudioFixture fixture(0.5f);
    fixture.system->setListener(glm::dvec3(0.0), glm::vec3(0.0f, 0.0f, -1.0f),
                                glm::vec3(0.0f, 1.0f, 0.0f));

    VoiceDesc desc;
    desc.clip = fixture.clip;
    desc.spatialized = true;
    desc.attenuation = AttenuationModel::None;
    desc.occluded = true;
    desc.occludedVolume = 0.4f;
    desc.position = glm::vec3(0.0f, 0.0f, -10.0f);
    const VoiceId voice = fixture.system->play(desc);
    REQUIRE(voice != 0);

    // With no physics world there is nothing to occlude against.
    fixture.system->update(1.0f / 60.0f);
    const float unoccludedPeak = fixture.backend->peak();
    REQUIRE(unoccludedPeak > 0.01f);

    // A wall between the listener and the voice.
    physics::PhysicsWorld world;
    physics::BodyDesc wall;
    wall.shape = physics::ShapeDesc::box(glm::vec3(5.0f, 5.0f, 0.25f));
    wall.motion = physics::MotionType::Static;
    wall.layer = physics::ObjectLayer::Static;
    wall.position = glm::dvec3(0.0, 0.0, -5.0);
    REQUIRE(world.createBody(wall) != 0);
    fixture.system->setPhysicsWorld(&world);

    fixture.backend->clearRecording();
    fixture.system->update(1.0f / 60.0f);
    const float occludedPeak = fixture.backend->peak();
    CHECK(occludedPeak < unoccludedPeak);
    CHECK(std::abs(occludedPeak - unoccludedPeak * 0.4f) < 0.03f);

    // The voice reports itself as occluded.
    const std::vector<VoiceState> states = fixture.system->voices();
    REQUIRE(states.size() == 1);
    CHECK(states[0].occluded);

    // Remove the wall: the voice is clear again.
    fixture.system->setPhysicsWorld(nullptr);
    fixture.backend->clearRecording();
    fixture.system->update(1.0f / 60.0f);
    CHECK(fixture.backend->peak() > occludedPeak);
}

TEST_CASE("m5-05 a trigger volume does not occlude a sound")
{
    AudioFixture fixture(0.5f);
    fixture.system->setListener(glm::dvec3(0.0), glm::vec3(0.0f, 0.0f, -1.0f),
                                glm::vec3(0.0f, 1.0f, 0.0f));

    VoiceDesc desc;
    desc.clip = fixture.clip;
    desc.spatialized = true;
    desc.attenuation = AttenuationModel::None;
    desc.occluded = true;
    desc.position = glm::vec3(0.0f, 0.0f, -10.0f);
    REQUIRE(fixture.system->play(desc) != 0);

    physics::PhysicsWorld world;
    physics::BodyDesc trigger;
    trigger.shape = physics::ShapeDesc::box(glm::vec3(5.0f, 5.0f, 0.25f));
    trigger.motion = physics::MotionType::Static;
    trigger.layer = physics::ObjectLayer::Trigger;
    trigger.isSensor = true;
    trigger.position = glm::dvec3(0.0, 0.0, -5.0);
    REQUIRE(world.createBody(trigger) != 0);
    fixture.system->setPhysicsWorld(&world);

    fixture.system->update(1.0f / 60.0f);
    const std::vector<VoiceState> states = fixture.system->voices();
    REQUIRE(states.size() == 1);
    CHECK(!states[0].occluded);
}

TEST_CASE("m5-05 a non-occludable voice ignores geometry")
{
    AudioFixture fixture(0.5f);
    fixture.system->setListener(glm::dvec3(0.0), glm::vec3(0.0f, 0.0f, -1.0f),
                                glm::vec3(0.0f, 1.0f, 0.0f));

    VoiceDesc desc;
    desc.clip = fixture.clip;
    desc.spatialized = true;
    desc.attenuation = AttenuationModel::None;
    desc.occluded = false;
    desc.position = glm::vec3(0.0f, 0.0f, -10.0f);
    REQUIRE(fixture.system->play(desc) != 0);

    physics::PhysicsWorld world;
    physics::BodyDesc wall;
    wall.shape = physics::ShapeDesc::box(glm::vec3(5.0f, 5.0f, 0.25f));
    wall.motion = physics::MotionType::Static;
    wall.layer = physics::ObjectLayer::Static;
    wall.position = glm::dvec3(0.0, 0.0, -5.0);
    world.createBody(wall);
    fixture.system->setPhysicsWorld(&world);

    fixture.system->update(1.0f / 60.0f);
    const std::vector<VoiceState> states = fixture.system->voices();
    REQUIRE(states.size() == 1);
    CHECK(!states[0].occluded);
}

// ---------------------------------------------------------------------------
// Voice limits and stealing
// ---------------------------------------------------------------------------
TEST_CASE("m5-05 the voice limit is enforced and a low-priority voice is stolen")
{
    AudioFixture fixture(0.5f, 2);
    VoiceDesc low;
    low.clip = fixture.clip;
    low.spatialized = false;
    low.priority = 1;
    VoiceDesc high = low;
    high.priority = 10;

    const VoiceId first = fixture.system->play(low);
    const VoiceId second = fixture.system->play(low);
    REQUIRE(first != 0);
    REQUIRE(second != 0);
    CHECK(fixture.system->activeVoiceCount() == 2);

    // A third, higher-priority voice steals a slot.
    const VoiceId third = fixture.system->play(high);
    CHECK(third != 0);
    CHECK(fixture.system->activeVoiceCount() == 2);
    CHECK(fixture.system->stolenVoiceCount() == 1);
}

TEST_CASE("m5-05 a low-priority voice cannot steal a high-priority one")
{
    AudioFixture fixture(0.5f, 1);
    VoiceDesc high;
    high.clip = fixture.clip;
    high.spatialized = false;
    high.priority = 100;
    REQUIRE(fixture.system->play(high) != 0);

    VoiceDesc low = high;
    low.priority = 1;
    CHECK(fixture.system->play(low) == 0);
    CHECK(fixture.system->activeVoiceCount() == 1);
    CHECK(fixture.system->stolenVoiceCount() == 0);
}

// ---------------------------------------------------------------------------
// Music
// ---------------------------------------------------------------------------
TEST_CASE("m5-05 music plays on the music bus and reports as playing")
{
    AudioFixture fixture(0.5f);
    const VoiceId music = fixture.system->playMusic(fixture.clip, 1.0f, true);
    REQUIRE(music != 0);
    CHECK(fixture.system->isMusicPlaying());

    const std::vector<VoiceState> states = fixture.system->voices();
    REQUIRE(states.size() == 1);
    CHECK(states[0].bus == Bus::Music);
    CHECK(!states[0].spatialized);

    fixture.system->update(1.0f / 60.0f);
    CHECK(fixture.backend->peak() > 0.01f);
}

TEST_CASE("m5-05 music is never stolen by gameplay sounds")
{
    AudioFixture fixture(0.5f, 1);
    REQUIRE(fixture.system->playMusic(fixture.clip, 1.0f, true) != 0);

    VoiceDesc sfx;
    sfx.clip = fixture.clip;
    sfx.spatialized = false;
    sfx.priority = 50;
    // The single slot is held by music at priority 1000, so the SFX is refused.
    CHECK(fixture.system->play(sfx) == 0);
    CHECK(fixture.system->isMusicPlaying());
}

TEST_CASE("m5-05 cross-fading music fades the old track out and the new one in")
{
    AudioFixture fixture(0.5f);
    fixture.registerClip(guid(2), makeConstant(48000, 0.5f));

    const VoiceId first = fixture.system->playMusic(fixture.clip, 1.0f, true);
    REQUIRE(first != 0);
    fixture.system->update(1.0f / 60.0f);

    fixture.system->crossFadeMusic(guid(2), 0.5f, 1.0f);
    // Both tracks are alive during the fade.
    CHECK(fixture.system->activeVoiceCount() == 2);

    // After the fade time the old track is gone.
    for (int i = 0; i < 40; ++i) {
        fixture.system->update(1.0f / 60.0f);
    }
    CHECK(fixture.system->activeVoiceCount() == 1);
    CHECK(fixture.system->isMusicPlaying());
    CHECK(!fixture.system->isPlaying(first));
}

// ---------------------------------------------------------------------------
// Mixing details
// ---------------------------------------------------------------------------
TEST_CASE("m5-05 the limiter keeps a loud mix under the ceiling")
{
    // Two loud voices on the same bus would sum past 1.0 without a limiter.
    auto backend = std::make_unique<RecordingBackend>();
    RecordingBackend* raw = backend.get();
    raw->addClip(guid(1), makeConstant(48000, 0.9f));
    AudioConfig config;
    config.blockFrames = 128;
    config.limiterCeiling = 0.95f;
    AudioSystem system(std::move(backend), config);

    system.play2D(guid(1), 1.0f);
    system.play2D(guid(1), 1.0f);
    system.play2D(guid(1), 1.0f);
    system.update(1.0f / 60.0f);

    CHECK(raw->peak() <= 0.951f);
    CHECK(raw->peak() > 0.5f);
}

TEST_CASE("m5-05 a stereo clip plays into a stereo output")
{
    auto backend = std::make_unique<RecordingBackend>();
    RecordingBackend* raw = backend.get();
    // Left channel 0.5, right channel 0.2.
    AudioBackend::DecodedClip clip;
    clip.sampleRate = 48000;
    clip.channels = 2;
    clip.frameCount = 4800;
    clip.samples.resize(4800 * 2);
    for (std::size_t frame = 0; frame < 4800; ++frame) {
        clip.samples[frame * 2] = 0.5f;
        clip.samples[frame * 2 + 1] = 0.2f;
    }
    raw->addClip(guid(1), std::move(clip));

    AudioConfig config;
    config.blockFrames = 64;
    AudioSystem system(std::move(backend), config);
    // A 2D voice so no panning is applied.
    system.play2D(guid(1), 1.0f);
    system.update(1.0f / 60.0f);

    const std::vector<float>& recorded = raw->recorded();
    REQUIRE(recorded.size() >= 128);
    // The first frame's channels are distinct.
    CHECK(std::abs(recorded[0] - 0.5f) < 0.02f);
    CHECK(std::abs(recorded[1] - 0.2f) < 0.02f);
}

TEST_CASE("m5-05 a spatialized voice pans toward its side")
{
    auto backend = std::make_unique<RecordingBackend>();
    RecordingBackend* raw = backend.get();
    raw->addClip(guid(1), makeConstant(48000, 0.4f));
    AudioConfig config;
    config.blockFrames = 64;
    AudioSystem system(std::move(backend), config);
    system.setListener(glm::dvec3(0.0), glm::vec3(0.0f, 0.0f, -1.0f),
                       glm::vec3(0.0f, 1.0f, 0.0f));

    VoiceDesc desc;
    desc.clip = guid(1);
    desc.spatialized = true;
    desc.attenuation = AttenuationModel::None;
    // Far to the listener's right (+X).
    desc.position = glm::vec3(5.0f, 0.0f, 0.0f);
    REQUIRE(system.play(desc) != 0);
    system.update(1.0f / 60.0f);

    const std::vector<float>& recorded = raw->recorded();
    REQUIRE(recorded.size() >= 128);
    // The right channel is louder than the left.
    CHECK(recorded[1] > recorded[0]);
}

TEST_CASE("m5-05 pitch changes the playback rate")
{
    AudioFixture fixture(0.5f);
    fixture.registerClip(guid(2), makeConstant(48000, 0.5f));
    VoiceDesc desc;
    desc.clip = guid(2);
    desc.spatialized = false;
    desc.pitch = 2.0f;
    const VoiceId voice = fixture.system->play(desc);
    REQUIRE(voice != 0);

    fixture.system->update(1.0f / 60.0f);
    const std::vector<VoiceState> states = fixture.system->voices();
    REQUIRE(states.size() == 1);
    // One block of 256 frames at 48 kHz is ~5.3 ms; at 2x pitch the playhead
    // advanced twice as far.
    const float expected = 2.0f * static_cast<float>(fixture.system->config().blockFrames) /
                           48000.0f;
    CHECK(std::abs(states[0].playheadSeconds - expected) < 0.002f);
}

TEST_CASE("m5-05 mixBlock is const and does not advance playheads")
{
    AudioFixture fixture(0.5f);
    const VoiceId voice = fixture.system->play2D(fixture.clip, 1.0f);
    REQUIRE(voice != 0);

    std::vector<float> block(256 * 2, 0.0f);
    CHECK(fixture.system->mixBlock(block.data(), 256) == 256);
    CHECK(fixture.backend->recorded().empty());

    // The playhead is still at zero after a pure mix.
    const std::vector<VoiceState> states = fixture.system->voices();
    REQUIRE(states.size() == 1);
    CHECK(std::abs(states[0].playheadSeconds) < 1e-5f);
}

TEST_CASE("m5-05 a negative delta time does not corrupt the mixer")
{
    AudioFixture fixture(0.5f);
    REQUIRE(fixture.system->play2D(fixture.clip, 1.0f) != 0);
    CHECK(fixture.system->update(-1.0f) > 0);
    CHECK(fixture.system->activeVoiceCount() == 1);
}

TEST_CASE("m5-05 the listener position is clamped to a usable basis")
{
    AudioFixture fixture;
    // A zero forward vector must not produce NaNs.
    fixture.system->setListener(glm::dvec3(1.0, 2.0, 3.0), glm::vec3(0.0f), glm::vec3(0.0f));
    CHECK(std::isfinite(fixture.system->listenerForward().x));
    CHECK(std::abs(glm::length(fixture.system->listenerForward()) - 1.0f) < 1e-4f);
    // The up vector is not exposed, but a zero up must not break the panning
    // basis: a spatialized voice still mixes without NaNs.
    fixture.registerClip(guid(7), makeConstant(48000, 0.5f));
    VoiceDesc desc;
    desc.clip = guid(7);
    desc.spatialized = true;
    desc.position = glm::vec3(3.0f, 0.0f, 0.0f);
    REQUIRE(fixture.system->play(desc) != 0);
    fixture.system->update(1.0f / 60.0f);
    for (const float sample : fixture.backend->recorded()) {
        CHECK(std::isfinite(sample));
    }
    CHECK(fixture.system->listenerPosition().x == 1.0);
}
