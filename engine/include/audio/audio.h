// engine/include/audio/audio.h
// Audio: 3D voices, attenuation, occlusion, mixer buses, streaming music
// (M5-05).
//
// miniaudio is the backend (D-07), but it is never named in this header. The
// device sits behind `AudioBackend`, so:
//  - a headless dedicated server links the same gameplay code with a null
//    backend and plays nothing (D-10);
//  - the tests drive a deterministic recording backend and assert on the mixer
//    output without an audio device;
//  - a future backend (WASAPI exclusive, a console API) is a new implementation
//    rather than a rewrite.
//
// The mixer is the part with real logic and it is engine code, not miniaudio's:
// bus routing with per-bus gain, voice management with priority and stealing,
// distance attenuation, cone attenuation, and occlusion driven by a physics
// ray query. miniaudio supplies the device and the sample decoding.
#pragma once

#include "assets/asset_guid.h"

#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace ge::physics
{
class PhysicsWorld;
}

namespace ge::audio
{

// A named mixer bus. Every voice routes to exactly one bus; buses chain to the
// master bus, so a settings screen can lower "SFX" without touching music.
enum class Bus : std::uint8_t {
    Master = 0,
    Sfx = 1,
    Music = 2,
    Voice = 3,
    Ambient = 4,
    Ui = 5,
    Count = 6,
};

const char* busName(Bus bus) noexcept;
// Parses a bus name; returns Bus::Count on failure.
Bus busFromName(std::string_view name) noexcept;

// How a voice attenuates with distance.
enum class AttenuationModel : std::uint8_t {
    None = 0,     // no distance falloff (UI, music)
    Inverse = 1,  // 1/(1 + rolloff*(d - min))
    Linear = 2,   // linear from min to max
    Exponential = 3,
};

// A sound's playback settings.
struct VoiceDesc {
    assets::AssetGuid clip;
    Bus bus = Bus::Sfx;
    glm::vec3 position{0.0f};
    // 1.0 is the clip's authored level.
    float volume = 1.0f;
    float pitch = 1.0f;
    bool loop = false;
    // 3D: attenuates and pans by position. 2D: plays at a constant level.
    bool spatialized = true;
    AttenuationModel attenuation = AttenuationModel::Inverse;
    float minDistance = 1.0f;
    float maxDistance = 50.0f;
    float rolloff = 1.0f;
    // Directional cone, in radians. `outerGain` applies outside the outer cone.
    float innerConeRadians = 6.2831853f; // 2*pi = omnidirectional
    float outerConeRadians = 6.2831853f;
    float outerConeGain = 0.0f;
    // Higher priority voices win when the voice limit is reached.
    std::int32_t priority = 0;
    // Occlusion: when true, the mixer casts a ray from the listener to the
    // voice and applies `occludedVolume` if geometry is in the way.
    bool occluded = true;
    float occludedVolume = 0.45f;
    // Low-pass cutoff applied when occluded, in Hz. 0 disables the filter.
    float occludedCutoffHz = 900.0f;
};

// A playing voice's handle. 0 means "no voice".
using VoiceId = std::uint32_t;

// What a voice is doing.
struct VoiceState {
    VoiceId id = 0;
    assets::AssetGuid clip;
    Bus bus = Bus::Sfx;
    glm::vec3 position{0.0f};
    float volume = 1.0f;
    float pitch = 1.0f;
    bool playing = false;
    bool looping = false;
    bool spatialized = true;
    bool occluded = false;
    // Distance attenuation applied this frame, in [0, 1].
    float distanceGain = 1.0f;
    // Cone attenuation applied this frame, in [0, 1].
    float coneGain = 1.0f;
    // Final gain after bus, distance, cone and occlusion.
    float effectiveGain = 0.0f;
    std::int32_t priority = 0;
    // Seconds of the clip that have played.
    float playheadSeconds = 0.0f;
};

// The device abstraction. Implementations: miniaudio (windowed), null
// (headless), recording (tests).
class AudioBackend
{
public:
    virtual ~AudioBackend() = default;

    // Starts the device. Returns false if no device is available, which is not
    // an error on a headless server.
    virtual bool start(std::uint32_t sampleRate, std::uint32_t channels) = 0;
    virtual void stop() = 0;
    virtual bool isRunning() const noexcept = 0;
    virtual std::uint32_t sampleRate() const noexcept = 0;
    virtual std::uint32_t channels() const noexcept = 0;

    // Submits one mixed block for playback. The mixer calls this once per
    // update with the interleaved float samples it produced.
    virtual void submit(const float* interleavedSamples, std::size_t frameCount) = 0;

    // Decodes a cooked clip into interleaved float samples. The mixer works in
    // float so bus gains and attenuation compose without clipping until the
    // final limiter.
    struct DecodedClip {
        std::vector<float> samples; // interleaved
        std::uint32_t sampleRate = 44100;
        std::uint32_t channels = 1;
        std::uint64_t frameCount = 0;
    };
    virtual bool decode(const assets::AssetGuid& clip, DecodedClip& outClip,
                        std::string* outError) = 0;
};

// A backend that accepts everything and produces silence. Used headless and as
// the fallback when no device can be opened.
std::unique_ptr<AudioBackend> createNullBackend();

// A backend that records what the mixer submitted, for tests.
class RecordingBackend final : public AudioBackend
{
public:
    bool start(std::uint32_t sampleRate, std::uint32_t channels) override;
    void stop() override;
    bool isRunning() const noexcept override
    {
        return m_running;
    }
    std::uint32_t sampleRate() const noexcept override
    {
        return m_sampleRate;
    }
    std::uint32_t channels() const noexcept override
    {
        return m_channels;
    }
    void submit(const float* interleavedSamples, std::size_t frameCount) override;
    bool decode(const assets::AssetGuid& clip, DecodedClip& outClip,
                std::string* outError) override;

    // Registers a clip the backend can decode, so a test does not need a file.
    void addClip(const assets::AssetGuid& clip, DecodedClip decoded);

    // Everything submitted so far, interleaved.
    const std::vector<float>& recorded() const noexcept
    {
        return m_recorded;
    }
    void clearRecording()
    {
        m_recorded.clear();
    }
    // Peak absolute sample value across everything recorded.
    float peak() const noexcept;
    // RMS of everything recorded.
    float rms() const noexcept;

private:
    std::vector<float> m_recorded;
    std::vector<std::pair<assets::AssetGuid, DecodedClip>> m_clips;
    std::uint32_t m_sampleRate = 48000;
    std::uint32_t m_channels = 2;
    bool m_running = false;
};

struct AudioConfig {
    std::uint32_t sampleRate = 48000;
    std::uint32_t channels = 2;
    // Maximum simultaneous voices. Beyond this, the lowest-priority voice is
    // stolen.
    std::size_t maxVoices = 64;
    // Frames mixed per update. 1024 at 48 kHz is ~21 ms, which is the usual
    // game-audio block size.
    std::size_t blockFrames = 1024;
    // Master limiter ceiling, to keep a loud mix from clipping.
    float limiterCeiling = 0.95f;
    // Per-bus gains, indexed by Bus.
    float busGains[static_cast<std::size_t>(Bus::Count)] = {1.0f, 1.0f, 0.7f, 1.0f, 0.8f, 1.0f};
};

// The audio system: voice management, mixing, and the listener.
class AudioSystem
{
public:
    // `backend` may be null, in which case a null backend is used and the
    // system mixes silently. That is the headless configuration.
    explicit AudioSystem(std::unique_ptr<AudioBackend> backend, const AudioConfig& config = {});
    ~AudioSystem();

    AudioSystem(const AudioSystem&) = delete;
    AudioSystem& operator=(const AudioSystem&) = delete;
    AudioSystem(AudioSystem&&) = delete;
    AudioSystem& operator=(AudioSystem&&) = delete;

    bool isRunning() const noexcept;
    const AudioConfig& config() const noexcept
    {
        return m_config;
    }

    // --- Listener ---------------------------------------------------------
    void setListener(const glm::dvec3& position, const glm::vec3& forward, const glm::vec3& up);
    const glm::dvec3& listenerPosition() const noexcept
    {
        return m_listenerPosition;
    }
    const glm::vec3& listenerForward() const noexcept
    {
        return m_listenerForward;
    }

    // --- Buses ------------------------------------------------------------
    void setBusGain(Bus bus, float gain);
    float busGain(Bus bus) const noexcept;
    void setBusMuted(Bus bus, bool muted);
    bool busMuted(Bus bus) const noexcept;

    // --- Voices -----------------------------------------------------------
    // Starts a voice. Returns 0 when the clip cannot be decoded or every voice
    // slot is held by something more important.
    VoiceId play(const VoiceDesc& desc);
    // Starts a one-shot at a world position (footstep, impact).
    VoiceId playAt(const assets::AssetGuid& clip, const glm::dvec3& position,
                   float volume = 1.0f, Bus bus = Bus::Sfx);
    // Starts a non-positional one-shot (UI click).
    VoiceId play2D(const assets::AssetGuid& clip, float volume = 1.0f, Bus bus = Bus::Ui);
    void stop(VoiceId voice);
    void stopAll();
    void stopBus(Bus bus);
    bool isPlaying(VoiceId voice) const;
    std::size_t activeVoiceCount() const noexcept;
    // Snapshot of every voice, for a debug overlay and the tests.
    std::vector<VoiceState> voices() const;

    // Moves a voice (a moving emitter).
    void setVoicePosition(VoiceId voice, const glm::dvec3& position);
    void setVoiceVolume(VoiceId voice, float volume);
    void setVoicePitch(VoiceId voice, float pitch);

    // --- Music streaming --------------------------------------------------
    // Streams a clip as music: it is decoded once and played on the Music bus
    // with a loop. Returns 0 on failure.
    VoiceId playMusic(const assets::AssetGuid& clip, float volume = 1.0f, bool loop = true);
    // Cross-fades to another track over `seconds`.
    void crossFadeMusic(const assets::AssetGuid& clip, float seconds, float volume = 1.0f);
    bool isMusicPlaying() const noexcept;

    // --- Occlusion --------------------------------------------------------
    // The physics world used for occlusion rays. Null disables occlusion.
    void setPhysicsWorld(const physics::PhysicsWorld* world);
    // Recomputes occlusion for every voice. Called automatically by update()
    // when a physics world is set; exposed for tests.
    void updateOcclusion();

    // --- Mixing -----------------------------------------------------------
    // Advances every voice and mixes one block into the backend. Returns the
    // number of frames mixed.
    std::size_t update(float deltaSeconds);
    // Mixes one block without advancing the playheads, for a test that wants a
    // deterministic snapshot.
    std::size_t mixBlock(float* outInterleaved, std::size_t frameCount) const;

    // --- Diagnostics ------------------------------------------------------
    std::size_t stolenVoiceCount() const noexcept
    {
        return m_stolenVoices;
    }
    const std::string& lastError() const noexcept
    {
        return m_lastError;
    }

private:
    struct Voice;

    Voice* findVoice(VoiceId id);
    const Voice* findVoice(VoiceId id) const;
    VoiceId allocateVoice(const VoiceDesc& desc);
    float computeVoiceGain(const Voice& voice) const;
    float computeDistanceGain(const Voice& voice) const;
    float computeConeGain(const Voice& voice) const;

    AudioConfig m_config;
    std::unique_ptr<AudioBackend> m_backend;
    const physics::PhysicsWorld* m_physics = nullptr;

    glm::dvec3 m_listenerPosition{0.0};
    glm::vec3 m_listenerForward{0.0f, 0.0f, -1.0f};
    glm::vec3 m_listenerUp{0.0f, 1.0f, 0.0f};

    float m_busGains[static_cast<std::size_t>(Bus::Count)] = {1.0f, 1.0f, 0.7f, 1.0f, 0.8f, 1.0f};
    bool m_busMuted[static_cast<std::size_t>(Bus::Count)] = {};

    std::vector<std::unique_ptr<Voice>> m_voices;
    VoiceId m_nextVoiceId = 1;
    std::size_t m_stolenVoices = 0;

    // Music cross-fade state.
    VoiceId m_musicVoice = 0;
    VoiceId m_fadingMusicVoice = 0;
    float m_musicFadeRemaining = 0.0f;
    float m_musicFadeDuration = 0.0f;
    float m_fadingMusicStartVolume = 1.0f;

    std::string m_lastError;
};

} // namespace ge::audio
