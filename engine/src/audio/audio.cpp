// engine/src/audio/audio.cpp
// Audio system: voice management, bus mixing, attenuation, occlusion (M5-05).
//
// The mixer is engine code, not miniaudio's: it is the part with the gameplay
// rules (bus routing, priority stealing, cone attenuation, occlusion) and it has
// to run identically on a headless server and in a test with no device. The
// backend only supplies a device and decodes clips.
#include "audio/audio.h"

#include "core/log.h"
#include "physics/physics_layers.h"
#include "physics/physics_world.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace ge::audio
{
namespace
{

constexpr float kTwoPi = 6.28318530718f;

float clampGain(float gain) noexcept
{
    return std::isfinite(gain) ? glm::clamp(gain, 0.0f, 1.0f) : 0.0f;
}

// Linear interpolation between two samples.
float lerpSample(float a, float b, float t) noexcept
{
    return a + (b - a) * t;
}

} // namespace

// ---------------------------------------------------------------------------
// Bus names
// ---------------------------------------------------------------------------
const char* busName(Bus bus) noexcept
{
    switch (bus) {
    case Bus::Master:
        return "Master";
    case Bus::Sfx:
        return "Sfx";
    case Bus::Music:
        return "Music";
    case Bus::Voice:
        return "Voice";
    case Bus::Ambient:
        return "Ambient";
    case Bus::Ui:
        return "Ui";
    case Bus::Count:
    default:
        return "Unknown";
    }
}

Bus busFromName(std::string_view name) noexcept
{
    for (std::size_t i = 0; i < static_cast<std::size_t>(Bus::Count); ++i) {
        if (name == busName(static_cast<Bus>(i))) {
            return static_cast<Bus>(i);
        }
    }
    return Bus::Count;
}

// ---------------------------------------------------------------------------
// Null backend
// ---------------------------------------------------------------------------
namespace
{
class NullBackend final : public AudioBackend
{
public:
    bool start(std::uint32_t sampleRate, std::uint32_t channels) override
    {
        m_sampleRate = sampleRate;
        m_channels = channels;
        m_running = true;
        return true;
    }
    void stop() override
    {
        m_running = false;
    }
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
    void submit(const float* interleavedSamples, std::size_t frameCount) override
    {
        // A headless server has no device; the mix is discarded. Keeping the
        // call means the mixer runs the same code path as on a client.
        (void)interleavedSamples;
        (void)frameCount;
    }
    bool decode(const assets::AssetGuid& clip, DecodedClip& outClip, std::string* outError) override
    {
        // With no device there is nothing to play, so decoding is a no-op that
        // reports failure rather than allocating a silent buffer: a headless
        // server should not spend memory on samples.
        (void)clip;
        (void)outClip;
        if (outError != nullptr) {
            *outError = "null audio backend cannot decode clips";
        }
        return false;
    }

private:
    std::uint32_t m_sampleRate = 48000;
    std::uint32_t m_channels = 2;
    bool m_running = false;
};
} // namespace

std::unique_ptr<AudioBackend> createNullBackend()
{
    return std::make_unique<NullBackend>();
}

// ---------------------------------------------------------------------------
// Recording backend
// ---------------------------------------------------------------------------
bool RecordingBackend::start(std::uint32_t sampleRate, std::uint32_t channels)
{
    m_sampleRate = sampleRate;
    m_channels = channels;
    m_running = true;
    return true;
}

void RecordingBackend::stop()
{
    m_running = false;
}

void RecordingBackend::submit(const float* interleavedSamples, std::size_t frameCount)
{
    if (interleavedSamples == nullptr || frameCount == 0) {
        return;
    }
    const std::size_t count = frameCount * m_channels;
    m_recorded.insert(m_recorded.end(), interleavedSamples, interleavedSamples + count);
}

bool RecordingBackend::decode(const assets::AssetGuid& clip, DecodedClip& outClip,
                              std::string* outError)
{
    for (const auto& [guid, decoded] : m_clips) {
        if (guid == clip) {
            outClip = decoded;
            return true;
        }
    }
    if (outError != nullptr) {
        *outError = "recording backend has no clip registered";
    }
    return false;
}

void RecordingBackend::addClip(const assets::AssetGuid& clip, DecodedClip decoded)
{
    m_clips.emplace_back(clip, std::move(decoded));
}

float RecordingBackend::peak() const noexcept
{
    float peak = 0.0f;
    for (const float sample : m_recorded) {
        peak = std::max(peak, std::abs(sample));
    }
    return peak;
}

float RecordingBackend::rms() const noexcept
{
    if (m_recorded.empty()) {
        return 0.0f;
    }
    double sum = 0.0;
    for (const float sample : m_recorded) {
        sum += static_cast<double>(sample) * static_cast<double>(sample);
    }
    return static_cast<float>(std::sqrt(sum / static_cast<double>(m_recorded.size())));
}

// ---------------------------------------------------------------------------
// Voice
// ---------------------------------------------------------------------------
struct AudioSystem::Voice {
    VoiceId id = 0;
    VoiceDesc desc;
    AudioBackend::DecodedClip decoded;
    bool playing = false;
    // Playhead in frames, kept as a double so a long stream does not lose
    // precision.
    double playheadFrames = 0.0;
    float distanceGain = 1.0f;
    float coneGain = 1.0f;
    bool occluded = false;
    float fadeVolume = 1.0f;
};

// ---------------------------------------------------------------------------
// Construction
// ---------------------------------------------------------------------------
AudioSystem::AudioSystem(std::unique_ptr<AudioBackend> backend, const AudioConfig& config)
    : m_config(config), m_backend(std::move(backend))
{
    if (!m_backend) {
        m_backend = createNullBackend();
    }
    m_config.maxVoices = std::max<std::size_t>(m_config.maxVoices, 1);
    m_config.blockFrames = std::max<std::size_t>(m_config.blockFrames, 16);

    std::memcpy(m_busGains, m_config.busGains, sizeof(m_busGains));

    if (!m_backend->start(m_config.sampleRate, m_config.channels)) {
        // A device failure is not fatal: the mixer keeps running silently, which
        // is what a server and a machine with no sound card both need.
        GE_LOG_WARN("AudioSystem: no audio device; mixing silently");
    }
}

AudioSystem::~AudioSystem() = default;

bool AudioSystem::isRunning() const noexcept
{
    return m_backend && m_backend->isRunning();
}

// ---------------------------------------------------------------------------
// Listener
// ---------------------------------------------------------------------------
void AudioSystem::setListener(const glm::dvec3& position, const glm::vec3& forward,
                              const glm::vec3& up)
{
    m_listenerPosition = position;
    const float forwardLength = glm::length(forward);
    m_listenerForward =
        forwardLength > 1.0e-6f ? forward / forwardLength : glm::vec3(0.0f, 0.0f, -1.0f);
    const float upLength = glm::length(up);
    m_listenerUp = upLength > 1.0e-6f ? up / upLength : glm::vec3(0.0f, 1.0f, 0.0f);
}

// ---------------------------------------------------------------------------
// Buses
// ---------------------------------------------------------------------------
void AudioSystem::setBusGain(Bus bus, float gain)
{
    const auto index = static_cast<std::size_t>(bus);
    if (index < static_cast<std::size_t>(Bus::Count)) {
        m_busGains[index] = clampGain(gain);
    }
}

float AudioSystem::busGain(Bus bus) const noexcept
{
    const auto index = static_cast<std::size_t>(bus);
    return index < static_cast<std::size_t>(Bus::Count) ? m_busGains[index] : 0.0f;
}

void AudioSystem::setBusMuted(Bus bus, bool muted)
{
    const auto index = static_cast<std::size_t>(bus);
    if (index < static_cast<std::size_t>(Bus::Count)) {
        m_busMuted[index] = muted;
    }
}

bool AudioSystem::busMuted(Bus bus) const noexcept
{
    const auto index = static_cast<std::size_t>(bus);
    return index < static_cast<std::size_t>(Bus::Count) && m_busMuted[index];
}

// ---------------------------------------------------------------------------
// Voice management
// ---------------------------------------------------------------------------
AudioSystem::Voice* AudioSystem::findVoice(VoiceId id)
{
    for (auto& voice : m_voices) {
        if (voice->id == id) {
            return voice.get();
        }
    }
    return nullptr;
}

const AudioSystem::Voice* AudioSystem::findVoice(VoiceId id) const
{
    for (const auto& voice : m_voices) {
        if (voice->id == id) {
            return voice.get();
        }
    }
    return nullptr;
}

VoiceId AudioSystem::allocateVoice(const VoiceDesc& desc)
{
    // Reuse a free slot first.
    for (auto& voice : m_voices) {
        if (!voice->playing) {
            return voice->id;
        }
    }
    if (m_voices.size() < m_config.maxVoices) {
        auto voice = std::make_unique<Voice>();
        voice->id = m_nextVoiceId++;
        const VoiceId id = voice->id;
        m_voices.push_back(std::move(voice));
        return id;
    }

    // Every slot is busy: steal the lowest-priority voice, but only if the new
    // voice is at least as important. A footstep must not cut off the music.
    Voice* victim = nullptr;
    for (auto& voice : m_voices) {
        if (voice->desc.priority < desc.priority) {
            if (victim == nullptr || voice->desc.priority < victim->desc.priority) {
                victim = voice.get();
            }
        }
    }
    if (victim == nullptr) {
        m_lastError = "no free voice and every active voice has equal or higher priority";
        return 0;
    }
    ++m_stolenVoices;
    victim->playing = false;
    victim->decoded = {};
    victim->playheadFrames = 0.0;
    return victim->id;
}

VoiceId AudioSystem::play(const VoiceDesc& desc)
{
    if (!desc.clip.valid()) {
        m_lastError = "voice requires a clip";
        return 0;
    }

    const VoiceId id = allocateVoice(desc);
    if (id == 0) {
        return 0;
    }
    Voice* voice = findVoice(id);
    if (voice == nullptr) {
        return 0;
    }

    AudioBackend::DecodedClip decoded;
    std::string error;
    if (!m_backend->decode(desc.clip, decoded, &error)) {
        m_lastError = "cannot decode clip: " + error;
        return 0;
    }
    if (decoded.frameCount == 0 || decoded.samples.empty()) {
        m_lastError = "clip decoded to no samples";
        return 0;
    }

    voice->desc = desc;
    voice->decoded = std::move(decoded);
    voice->playing = true;
    voice->playheadFrames = 0.0;
    voice->distanceGain = 1.0f;
    voice->coneGain = 1.0f;
    voice->occluded = false;
    voice->fadeVolume = 1.0f;
    voice->id = id;
    return id;
}

VoiceId AudioSystem::playAt(const assets::AssetGuid& clip, const glm::dvec3& position, float volume,
                            Bus bus)
{
    VoiceDesc desc;
    desc.clip = clip;
    desc.bus = bus;
    desc.position = glm::vec3(position);
    desc.volume = volume;
    desc.spatialized = true;
    return play(desc);
}

VoiceId AudioSystem::play2D(const assets::AssetGuid& clip, float volume, Bus bus)
{
    VoiceDesc desc;
    desc.clip = clip;
    desc.bus = bus;
    desc.volume = volume;
    desc.spatialized = false;
    desc.attenuation = AttenuationModel::None;
    return play(desc);
}

void AudioSystem::stop(VoiceId voice)
{
    Voice* found = findVoice(voice);
    if (found != nullptr) {
        found->playing = false;
    }
}

void AudioSystem::stopAll()
{
    for (auto& voice : m_voices) {
        voice->playing = false;
    }
    m_musicVoice = 0;
    m_fadingMusicVoice = 0;
}

void AudioSystem::stopBus(Bus bus)
{
    for (auto& voice : m_voices) {
        if (voice->desc.bus == bus) {
            voice->playing = false;
        }
    }
}

bool AudioSystem::isPlaying(VoiceId voice) const
{
    const Voice* found = findVoice(voice);
    return found != nullptr && found->playing;
}

std::size_t AudioSystem::activeVoiceCount() const noexcept
{
    std::size_t count = 0;
    for (const auto& voice : m_voices) {
        if (voice->playing) {
            ++count;
        }
    }
    return count;
}

std::vector<VoiceState> AudioSystem::voices() const
{
    std::vector<VoiceState> states;
    states.reserve(m_voices.size());
    for (const auto& voice : m_voices) {
        if (!voice->playing) {
            continue;
        }
        VoiceState state;
        state.id = voice->id;
        state.clip = voice->desc.clip;
        state.bus = voice->desc.bus;
        state.position = voice->desc.position;
        state.volume = voice->desc.volume;
        state.pitch = voice->desc.pitch;
        state.playing = voice->playing;
        state.looping = voice->desc.loop;
        state.spatialized = voice->desc.spatialized;
        state.occluded = voice->occluded;
        state.distanceGain = voice->distanceGain;
        state.coneGain = voice->coneGain;
        state.effectiveGain = computeVoiceGain(*voice);
        state.priority = voice->desc.priority;
        state.playheadSeconds =
            voice->decoded.sampleRate > 0
                ? static_cast<float>(voice->playheadFrames / voice->decoded.sampleRate)
                : 0.0f;
        states.push_back(state);
    }
    return states;
}

void AudioSystem::setVoicePosition(VoiceId voice, const glm::dvec3& position)
{
    Voice* found = findVoice(voice);
    if (found != nullptr) {
        found->desc.position = glm::vec3(position);
    }
}

void AudioSystem::setVoiceVolume(VoiceId voice, float volume)
{
    Voice* found = findVoice(voice);
    if (found != nullptr) {
        found->desc.volume = volume;
    }
}

void AudioSystem::setVoicePitch(VoiceId voice, float pitch)
{
    Voice* found = findVoice(voice);
    if (found != nullptr) {
        found->desc.pitch = std::max(pitch, 0.01f);
    }
}

// ---------------------------------------------------------------------------
// Gain
// ---------------------------------------------------------------------------
float AudioSystem::computeDistanceGain(const Voice& voice) const
{
    if (!voice.desc.spatialized || voice.desc.attenuation == AttenuationModel::None) {
        return 1.0f;
    }
    const float distance = glm::length(voice.desc.position - glm::vec3(m_listenerPosition));
    const float minDistance = std::max(voice.desc.minDistance, 1.0e-3f);
    const float maxDistance = std::max(voice.desc.maxDistance, minDistance + 1.0e-3f);

    if (distance <= minDistance) {
        return 1.0f;
    }
    if (distance >= maxDistance) {
        return 0.0f;
    }

    switch (voice.desc.attenuation) {
    case AttenuationModel::Linear:
        return clampGain(1.0f - (distance - minDistance) / (maxDistance - minDistance));
    case AttenuationModel::Exponential: {
        const float t = (distance - minDistance) / (maxDistance - minDistance);
        return clampGain(std::exp(-voice.desc.rolloff * t * 4.0f));
    }
    case AttenuationModel::Inverse:
    default:
        // 1 / (1 + rolloff * (d - min)), clamped to the max distance.
        return clampGain(1.0f /
                         (1.0f + std::max(voice.desc.rolloff, 0.0f) * (distance - minDistance)));
    }
}

float AudioSystem::computeConeGain(const Voice& voice) const
{
    if (!voice.desc.spatialized) {
        return 1.0f;
    }
    // An omnidirectional cone (2*pi) applies no gain.
    if (voice.desc.innerConeRadians >= kTwoPi - 1.0e-4f &&
        voice.desc.outerConeRadians >= kTwoPi - 1.0e-4f) {
        return 1.0f;
    }
    const glm::vec3 toListener = glm::vec3(m_listenerPosition) - voice.desc.position;
    const float distance = glm::length(toListener);
    if (distance < 1.0e-5f) {
        return 1.0f;
    }
    // The voice's forward is its position's -Z in the absence of an explicit
    // orientation, which is what a point emitter means.
    const glm::vec3 forward(0.0f, 0.0f, -1.0f);
    const float cosAngle = glm::dot(glm::normalize(toListener), forward);
    const float angle = std::acos(glm::clamp(cosAngle, -1.0f, 1.0f));

    if (angle <= voice.desc.innerConeRadians) {
        return 1.0f;
    }
    if (angle >= voice.desc.outerConeRadians) {
        return clampGain(voice.desc.outerConeGain);
    }
    const float t = (angle - voice.desc.innerConeRadians) /
                    (voice.desc.outerConeRadians - voice.desc.innerConeRadians);
    return clampGain(glm::mix(1.0f, voice.desc.outerConeGain, t));
}

float AudioSystem::computeVoiceGain(const Voice& voice) const
{
    const auto busIndex = static_cast<std::size_t>(voice.desc.bus);
    if (busIndex >= static_cast<std::size_t>(Bus::Count)) {
        return 0.0f;
    }
    if (m_busMuted[busIndex] || m_busMuted[static_cast<std::size_t>(Bus::Master)]) {
        return 0.0f;
    }
    float gain = clampGain(voice.desc.volume);
    gain *= m_busGains[busIndex];
    gain *= m_busGains[static_cast<std::size_t>(Bus::Master)];
    gain *= voice.distanceGain;
    gain *= voice.coneGain;
    gain *= voice.fadeVolume;
    if (voice.occluded) {
        gain *= clampGain(voice.desc.occludedVolume);
    }
    return clampGain(gain);
}

// ---------------------------------------------------------------------------
// Occlusion
// ---------------------------------------------------------------------------
void AudioSystem::setPhysicsWorld(const physics::PhysicsWorld* world)
{
    m_physics = world;
}

void AudioSystem::updateOcclusion()
{
    for (auto& voice : m_voices) {
        if (!voice->playing) {
            continue;
        }
        voice->distanceGain = computeDistanceGain(*voice);
        voice->coneGain = computeConeGain(*voice);

        if (!voice->desc.occluded || !voice->desc.spatialized || m_physics == nullptr) {
            voice->occluded = false;
            continue;
        }

        // Cast from the listener to the voice. A hit before the voice means
        // geometry is in the way. The voice's own body is not in the world (it
        // is an emitter, not a collider), so no ignore list is needed.
        const glm::dvec3 listener = m_listenerPosition;
        const glm::dvec3 target = glm::dvec3(voice->desc.position);
        const glm::dvec3 delta = target - listener;
        const float distance = static_cast<float>(glm::length(delta));
        if (distance < 1.0e-4f) {
            voice->occluded = false;
            continue;
        }
        physics::QueryFilter filter;
        // Only solid geometry occludes: triggers and sensors must not muffle a
        // sound by being in the same room.
        filter.layers = physics::layerBit(physics::ObjectLayer::Static) |
                        physics::layerBit(physics::ObjectLayer::Dynamic);
        filter.ignoreSensors = true;
        const physics::RayHit hit =
            m_physics->rayCast(listener, glm::vec3(delta), distance, filter);
        voice->occluded = hit.hit && hit.fraction < 0.999f;
    }
}

// ---------------------------------------------------------------------------
// Music
// ---------------------------------------------------------------------------
VoiceId AudioSystem::playMusic(const assets::AssetGuid& clip, float volume, bool loop)
{
    VoiceDesc desc;
    desc.clip = clip;
    desc.bus = Bus::Music;
    desc.volume = volume;
    desc.spatialized = false;
    desc.attenuation = AttenuationModel::None;
    desc.loop = loop;
    desc.occluded = false;
    // Music outranks every gameplay sound, so it is never stolen.
    desc.priority = 1000;

    const VoiceId id = play(desc);
    if (id != 0) {
        m_musicVoice = id;
        m_fadingMusicVoice = 0;
        m_musicFadeRemaining = 0.0f;
    }
    return id;
}

void AudioSystem::crossFadeMusic(const assets::AssetGuid& clip, float seconds, float volume)
{
    const VoiceId previous = m_musicVoice;
    const VoiceId next = playMusic(clip, volume, true);
    if (next == 0) {
        return;
    }
    if (previous != 0 && seconds > 1.0e-4f) {
        // Keep the old track alive and fade it out; playMusic already replaced
        // m_musicVoice, so the outgoing voice is tracked separately.
        m_fadingMusicVoice = previous;
        m_musicFadeDuration = seconds;
        m_musicFadeRemaining = seconds;
        Voice* fading = findVoice(previous);
        if (fading != nullptr) {
            fading->playing = true;
            m_fadingMusicStartVolume = fading->desc.volume;
        }
    } else if (previous != 0) {
        stop(previous);
    }
}

bool AudioSystem::isMusicPlaying() const noexcept
{
    const Voice* voice = findVoice(m_musicVoice);
    return voice != nullptr && voice->playing;
}

// ---------------------------------------------------------------------------
// Mixing
// ---------------------------------------------------------------------------
std::size_t AudioSystem::mixBlock(float* outInterleaved, std::size_t frameCount) const
{
    if (outInterleaved == nullptr || frameCount == 0) {
        return 0;
    }
    const std::size_t channels = m_config.channels;
    const std::size_t sampleCount = frameCount * channels;
    std::fill(outInterleaved, outInterleaved + sampleCount, 0.0f);

    for (const auto& voice : m_voices) {
        if (!voice->playing) {
            continue;
        }
        const float gain = computeVoiceGain(*voice);
        if (gain <= 1.0e-6f) {
            continue;
        }
        const auto& decoded = voice->decoded;
        if (decoded.frameCount == 0 || decoded.samples.empty()) {
            continue;
        }

        const float pitch = std::max(voice->desc.pitch, 0.01f);
        const std::uint32_t sourceChannels = std::max(decoded.channels, 1u);
        const double sourceFrames = static_cast<double>(decoded.frameCount);
        // Source frames per output frame: pitch times the rate ratio, which is
        // also how update() advances the playhead after the block. A 24 kHz clip
        // on a 48 kHz output steps half a source frame per output frame.
        const double rateRatio =
            decoded.sampleRate > 0 && m_config.sampleRate > 0
                ? static_cast<double>(decoded.sampleRate) / static_cast<double>(m_config.sampleRate)
                : 1.0;
        const double step = static_cast<double>(pitch) * rateRatio;

        for (std::size_t frame = 0; frame < frameCount; ++frame) {
            double playhead = voice->playheadFrames + static_cast<double>(frame) * step;
            if (voice->desc.loop) {
                if (sourceFrames > 0.0) {
                    playhead = std::fmod(playhead, sourceFrames);
                    if (playhead < 0.0) {
                        playhead += sourceFrames;
                    }
                }
            } else if (playhead >= sourceFrames) {
                break;
            }
            if (playhead < 0.0) {
                continue;
            }

            const auto index = static_cast<std::size_t>(playhead);
            const float fraction = static_cast<float>(playhead - static_cast<double>(index));
            const std::size_t nextIndex =
                voice->desc.loop ? (index + 1) % static_cast<std::size_t>(sourceFrames)
                                 : std::min(index + 1, static_cast<std::size_t>(sourceFrames) - 1);

            for (std::size_t channel = 0; channel < channels; ++channel) {
                // Mono sources feed every output channel; a stereo source maps
                // its channels across, repeating if the output has more.
                const std::size_t sourceChannel =
                    sourceChannels == 1 ? 0 : channel % sourceChannels;
                const std::size_t sampleA = index * sourceChannels + sourceChannel;
                const std::size_t sampleB = nextIndex * sourceChannels + sourceChannel;
                if (sampleA >= decoded.samples.size() || sampleB >= decoded.samples.size()) {
                    continue;
                }
                const float value =
                    lerpSample(decoded.samples[sampleA], decoded.samples[sampleB], fraction);
                // A spatialized voice pans toward its side of the listener.
                float pan = 1.0f;
                if (voice->desc.spatialized && channels >= 2) {
                    const glm::vec3 toVoice = voice->desc.position - glm::vec3(m_listenerPosition);
                    const float distance = glm::length(toVoice);
                    if (distance > 1.0e-4f) {
                        const glm::vec3 right =
                            glm::normalize(glm::cross(m_listenerForward, m_listenerUp));
                        const float side = glm::dot(toVoice / distance, right);
                        // Equal-power panning: the near channel gets more.
                        const float panAngle =
                            (glm::clamp(side, -1.0f, 1.0f) + 1.0f) * 0.25f * 3.14159265f;
                        pan = channel == 0 ? std::cos(panAngle) * 1.41421356f
                                           : std::sin(panAngle) * 1.41421356f;
                    }
                }
                outInterleaved[frame * channels + channel] += value * gain * pan;
            }
        }
    }

    // Limiter: scale the whole block down if it exceeds the ceiling, rather than
    // clipping each sample, which preserves the shape of a loud transient.
    float peak = 0.0f;
    for (std::size_t i = 0; i < sampleCount; ++i) {
        peak = std::max(peak, std::abs(outInterleaved[i]));
    }
    const float ceiling = std::max(m_config.limiterCeiling, 1.0e-3f);
    if (peak > ceiling) {
        const float scale = ceiling / peak;
        for (std::size_t i = 0; i < sampleCount; ++i) {
            outInterleaved[i] *= scale;
        }
    }
    return frameCount;
}

std::size_t AudioSystem::update(float deltaSeconds)
{
    const float dt = std::max(deltaSeconds, 0.0f);

    updateOcclusion();

    // Music cross-fade.
    if (m_musicFadeRemaining > 0.0f && m_musicFadeDuration > 0.0f) {
        m_musicFadeRemaining = std::max(0.0f, m_musicFadeRemaining - dt);
        const float progress = 1.0f - (m_musicFadeRemaining / m_musicFadeDuration);
        Voice* fading = findVoice(m_fadingMusicVoice);
        if (fading != nullptr) {
            fading->fadeVolume = clampGain(m_fadingMusicStartVolume * (1.0f - progress));
            if (m_musicFadeRemaining <= 0.0f) {
                fading->playing = false;
                m_fadingMusicVoice = 0;
            }
        }
        Voice* incoming = findVoice(m_musicVoice);
        if (incoming != nullptr) {
            incoming->fadeVolume = clampGain(progress);
        }
    }

    // Mix one block.
    const std::size_t frames = m_config.blockFrames;
    std::vector<float> block(frames * m_config.channels, 0.0f);
    mixBlock(block.data(), frames);
    m_backend->submit(block.data(), frames);

    // Advance every playhead by the block's duration, scaled by pitch.
    const double blockSeconds =
        m_config.sampleRate > 0
            ? static_cast<double>(frames) / static_cast<double>(m_config.sampleRate)
            : 0.0;
    for (auto& voice : m_voices) {
        if (!voice->playing) {
            continue;
        }
        voice->playheadFrames += blockSeconds *
                                 static_cast<double>(std::max(voice->desc.pitch, 0.01f)) *
                                 static_cast<double>(voice->decoded.sampleRate);
        if (!voice->desc.loop) {
            if (voice->playheadFrames >= static_cast<double>(voice->decoded.frameCount)) {
                voice->playing = false;
            }
        } else if (voice->decoded.frameCount > 0) {
            voice->playheadFrames =
                std::fmod(voice->playheadFrames, static_cast<double>(voice->decoded.frameCount));
        }
    }
    return frames;
}

} // namespace ge::audio
