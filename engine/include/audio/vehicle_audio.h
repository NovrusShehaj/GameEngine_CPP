// engine/include/audio/vehicle_audio.h
// M7-07 engine and tyre audio driven by the vehicle's simulated state.
//
// The car owns two looping voices: an engine loop pitched and levelled by RPM,
// and a tyre loop driven by slip. Both are ordinary AudioSystem voices, so they
// go through the same bus, attenuation, occlusion and voice-stealing rules as
// every other sound. The module is headless-safe: it compiles with the null
// backend and does nothing when no voices can be created.
#pragma once

#include "assets/asset_guid.h"
#include "audio/audio.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <memory>

namespace ge::physics
{
struct VehicleState;
}

namespace ge::audio
{

struct VehicleAudioConfig {
    assets::AssetGuid engineLoop{};
    assets::AssetGuid tyreLoop{};
    Bus engineBus = Bus::Sfx;
    Bus tyreBus = Bus::Sfx;
    float engineBaseVolume = 0.55f;
    float engineVolumeRange = 0.35f;
    float engineBasePitch = 0.62f;
    float enginePitchRange = 1.55f;
    float tyreBaseVolume = 0.0f;
    float tyreVolumeRange = 0.85f;
    float tyreBasePitch = 0.8f;
    float tyrePitchRange = 1.4f;
};

class VehicleAudioEmitter
{
public:
    VehicleAudioEmitter() = default;
    ~VehicleAudioEmitter() = default;
    VehicleAudioEmitter(const VehicleAudioEmitter&) = delete;
    VehicleAudioEmitter& operator=(const VehicleAudioEmitter&) = delete;

    bool start(AudioSystem& audio, const VehicleAudioConfig& config, const glm::dvec3& position);
    void update(AudioSystem& audio, const physics::VehicleState& vehicle,
                const glm::dvec3& position, float deltaSeconds);
    void stop(AudioSystem& audio);

    bool active() const noexcept
    {
        return m_active;
    }
    VoiceId engineVoice() const noexcept
    {
        return m_engineVoice;
    }
    VoiceId tyreVoice() const noexcept
    {
        return m_tyreVoice;
    }
    float enginePitch() const noexcept
    {
        return m_enginePitch;
    }
    float engineVolume() const noexcept
    {
        return m_engineVolume;
    }
    float tyreVolume() const noexcept
    {
        return m_tyreVolume;
    }
    bool skidding() const noexcept
    {
        return m_skidding;
    }

private:
    VehicleAudioConfig m_config{};
    bool m_active = false;
    bool m_skidding = false;
    VoiceId m_engineVoice = 0;
    VoiceId m_tyreVoice = 0;
    float m_enginePitch = 1.0f;
    float m_engineVolume = 0.0f;
    float m_tyreVolume = 0.0f;
};

} // namespace ge::audio
