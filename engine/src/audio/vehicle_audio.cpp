// engine/src/audio/vehicle_audio.cpp
#include "audio/vehicle_audio.h"

#include "physics/vehicle.h"

#include <algorithm>
#include <cmath>

namespace ge::audio
{

bool VehicleAudioEmitter::start(AudioSystem& audio, const VehicleAudioConfig& config,
                                const glm::dvec3& position)
{
    stop(audio);
    m_config = config;
    if (!m_config.engineLoop.valid() && !m_config.tyreLoop.valid()) {
        return false;
    }

    VoiceDesc engine;
    engine.clip = m_config.engineLoop;
    engine.bus = m_config.engineBus;
    engine.position = glm::vec3(position);
    engine.loop = true;
    engine.spatialized = true;
    engine.attenuation = AttenuationModel::Inverse;
    engine.minDistance = 4.0f;
    engine.maxDistance = 120.0f;
    engine.rolloff = 1.0f;
    engine.volume = m_config.engineBaseVolume;
    engine.pitch = m_config.engineBasePitch;
    engine.priority = 20;
    engine.occluded = false;
    m_engineVoice = m_config.engineLoop.valid() ? audio.play(engine) : 0;

    VoiceDesc tyre;
    tyre.clip = m_config.tyreLoop;
    tyre.bus = m_config.tyreBus;
    tyre.position = glm::vec3(position);
    tyre.loop = true;
    tyre.spatialized = true;
    tyre.attenuation = AttenuationModel::Inverse;
    tyre.minDistance = 3.0f;
    tyre.maxDistance = 80.0f;
    tyre.volume = 0.0f;
    tyre.pitch = m_config.tyreBasePitch;
    tyre.priority = 10;
    tyre.occluded = false;
    m_tyreVoice = m_config.tyreLoop.valid() ? audio.play(tyre) : 0;
    m_active = m_engineVoice != 0 || m_tyreVoice != 0;
    return m_active;
}

void VehicleAudioEmitter::update(AudioSystem& audio, const physics::VehicleState& vehicle,
                                 const glm::dvec3& position, float /*deltaSeconds*/)
{
    if (!m_active) {
        return;
    }
    const float rpm = vehicle.spawned ? vehicle.engineRpm : 0.0f;
    const float rpmNormalized =
        vehicle.spawned ? std::clamp((rpm - 700.0f) / 6500.0f, 0.0f, 1.0f) : 0.0f;
    m_enginePitch = m_config.engineBasePitch + m_config.enginePitchRange * rpmNormalized;
    m_engineVolume = m_config.engineBaseVolume + m_config.engineVolumeRange * rpmNormalized;

    const float slip = vehicle.spawned
                           ? std::clamp(std::max({std::abs(vehicle.wheels[0].longitudinalSlip),
                                                  std::abs(vehicle.wheels[1].longitudinalSlip),
                                                  std::abs(vehicle.wheels[2].longitudinalSlip),
                                                  std::abs(vehicle.wheels[3].longitudinalSlip),
                                                  std::abs(vehicle.wheels[2].lateralSlip),
                                                  std::abs(vehicle.wheels[3].lateralSlip)}),
                                        0.0f, 1.0f)
                           : 0.0f;
    m_skidding = slip > 0.18f || vehicle.wheels[2].skidding || vehicle.wheels[3].skidding;
    m_tyreVolume = m_config.tyreBaseVolume +
                   m_config.tyreVolumeRange * (m_skidding ? std::min(1.0f, slip * 1.5f) : 0.0f);

    if (m_engineVoice != 0) {
        audio.setVoicePosition(m_engineVoice, position);
        audio.setVoiceVolume(m_engineVoice, m_engineVolume);
        audio.setVoicePitch(m_engineVoice, m_enginePitch);
    }
    if (m_tyreVoice != 0) {
        audio.setVoicePosition(m_tyreVoice, position);
        audio.setVoiceVolume(m_tyreVoice, m_tyreVolume);
        audio.setVoicePitch(m_tyreVoice, m_config.tyreBasePitch + m_config.tyrePitchRange * slip);
    }
}

void VehicleAudioEmitter::stop(AudioSystem& audio)
{
    if (m_engineVoice != 0) {
        audio.stop(m_engineVoice);
    }
    if (m_tyreVoice != 0) {
        audio.stop(m_tyreVoice);
    }
    m_engineVoice = 0;
    m_tyreVoice = 0;
    m_active = false;
    m_skidding = false;
    m_engineVolume = 0.0f;
    m_tyreVolume = 0.0f;
}

} // namespace ge::audio
