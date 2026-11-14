// engine/src/render/effects.cpp
// CPU-side effects: decals, tracers, muzzle flashes, screen effects (M5-06).
#include "render/effects.h"

#include "core/log.h"

#include <algorithm>
#include <cmath>

namespace ge::render
{
namespace
{

constexpr float kTwoPi = 6.28318530718f;

// The envelope a one-shot screen effect follows: fade in fast, hold, fade out.
float effectEnvelope(const ScreenEffect& effect) noexcept
{
    if (effect.duration <= 1.0e-5f) {
        return 0.0f;
    }
    const float t = glm::clamp(effect.age / effect.duration, 0.0f, 1.0f);
    // A quick rise over the first 15%, then a smooth fall.
    if (t < 0.15f) {
        return t / 0.15f;
    }
    const float fall = 1.0f - (t - 0.15f) / 0.85f;
    return glm::clamp(fall, 0.0f, 1.0f);
}

} // namespace

Effects::Effects(const EffectsConfig& config) : m_config(config)
{
    m_config.maxDecals = std::max<std::size_t>(m_config.maxDecals, 1);
    m_config.maxTracers = std::max<std::size_t>(m_config.maxTracers, 1);
    m_config.maxMuzzleFlashes = std::max<std::size_t>(m_config.maxMuzzleFlashes, 1);
    m_decals.reserve(m_config.maxDecals);
    m_tracers.reserve(m_config.maxTracers);
    m_muzzleFlashes.reserve(m_config.maxMuzzleFlashes);
}

Effects::~Effects() = default;

// ---------------------------------------------------------------------------
// Decals
// ---------------------------------------------------------------------------
std::size_t Effects::addDecal(const Decal& decal)
{
    if (m_decals.size() >= m_config.maxDecals) {
        if (!m_config.recycleOldestDecal) {
            ++m_decalsDropped;
            return kNoIndex;
        }
        // Recycle the oldest (largest age) decal, which is the one the player is
        // least likely to notice disappearing.
        std::size_t oldest = 0;
        for (std::size_t i = 1; i < m_decals.size(); ++i) {
            if (m_decals[i].age > m_decals[oldest].age) {
                oldest = i;
            }
        }
        m_decals[oldest] = decal;
        m_decals[oldest].age = 0.0f;
        ++m_decalsDropped;
        return oldest;
    }
    m_decals.push_back(decal);
    return m_decals.size() - 1;
}

// ---------------------------------------------------------------------------
// Tracers
// ---------------------------------------------------------------------------
std::size_t Effects::addTracer(const Tracer& tracer)
{
    if (m_tracers.size() >= m_config.maxTracers) {
        // Tracers are short-lived, so dropping the newest when full is fine:
        // the pool drains within a frame or two.
        std::size_t oldest = 0;
        for (std::size_t i = 1; i < m_tracers.size(); ++i) {
            if (m_tracers[i].age > m_tracers[oldest].age) {
                oldest = i;
            }
        }
        m_tracers[oldest] = tracer;
        m_tracers[oldest].age = 0.0f;
        return oldest;
    }
    m_tracers.push_back(tracer);
    return m_tracers.size() - 1;
}

float Effects::tracerHead(const Tracer& tracer) noexcept
{
    if (tracer.speed <= 0.0f) {
        return 1.0f;
    }
    const float length = glm::length(tracer.to - tracer.from);
    if (length <= 1.0e-5f) {
        return 1.0f;
    }
    // The head advances at `speed` metres per second, so it covers the segment
    // in length/speed seconds.
    const float travelled = tracer.speed * tracer.age;
    return glm::clamp(travelled / length, 0.0f, 1.0f);
}

// ---------------------------------------------------------------------------
// Muzzle flashes
// ---------------------------------------------------------------------------
std::size_t Effects::addMuzzleFlash(const MuzzleFlash& flash)
{
    if (m_muzzleFlashes.size() >= m_config.maxMuzzleFlashes) {
        std::size_t oldest = 0;
        for (std::size_t i = 1; i < m_muzzleFlashes.size(); ++i) {
            if (m_muzzleFlashes[i].age > m_muzzleFlashes[oldest].age) {
                oldest = i;
            }
        }
        m_muzzleFlashes[oldest] = flash;
        m_muzzleFlashes[oldest].age = 0.0f;
        return oldest;
    }
    m_muzzleFlashes.push_back(flash);
    return m_muzzleFlashes.size() - 1;
}

float Effects::muzzleFlashLightIntensity() const noexcept
{
    float total = 0.0f;
    for (const MuzzleFlash& flash : m_muzzleFlashes) {
        if (flash.lifetime <= 1.0e-5f) {
            continue;
        }
        const float t = glm::clamp(flash.age / flash.lifetime, 0.0f, 1.0f);
        // A flash is brightest at birth and decays quadratically, which reads as
        // a sharp pop rather than a fade.
        total += flash.lightIntensity * (1.0f - t) * (1.0f - t);
    }
    return total;
}

// ---------------------------------------------------------------------------
// Screen effects
// ---------------------------------------------------------------------------
void Effects::triggerScreenEffect(ScreenEffectKind kind, float intensity, float duration,
                                  const glm::vec4& color)
{
    if (kind == ScreenEffectKind::None || kind == ScreenEffectKind::Count) {
        return;
    }
    // Re-triggering the same effect refreshes it rather than stacking, so a
    // burst of damage does not multiply the flash.
    for (ScreenEffect& effect : m_screenEffects) {
        if (effect.kind == kind) {
            effect.intensity = glm::clamp(intensity, 0.0f, 1.0f);
            effect.duration = std::max(duration, 1.0e-4f);
            effect.age = 0.0f;
            if (color.a > 0.0f) {
                effect.color = color;
            }
            return;
        }
    }
    ScreenEffect effect;
    effect.kind = kind;
    effect.intensity = glm::clamp(intensity, 0.0f, 1.0f);
    effect.duration = std::max(duration, 1.0e-4f);
    effect.age = 0.0f;
    if (color.a > 0.0f) {
        effect.color = color;
    }
    m_screenEffects.push_back(effect);
}

void Effects::setPersistentScreenEffect(ScreenEffectKind kind, float intensity)
{
    const auto index = static_cast<std::size_t>(kind);
    if (index >= static_cast<std::size_t>(ScreenEffectKind::Count)) {
        return;
    }
    m_persistent[index] = glm::clamp(intensity, 0.0f, 1.0f);
    m_persistentSet[index] = true;
}

ScreenEffectState Effects::screenEffects() const
{
    ScreenEffectState state;
    for (const ScreenEffect& effect : m_screenEffects) {
        const float value = effect.intensity * effectEnvelope(effect);
        switch (effect.kind) {
        case ScreenEffectKind::DamageFlash:
            state.damageFlash = std::max(state.damageFlash, value);
            state.damageColor = effect.color;
            break;
        case ScreenEffectKind::HitMarker:
            state.hitMarker = std::max(state.hitMarker, value);
            break;
        case ScreenEffectKind::PickupFlash:
            state.pickupFlash = std::max(state.pickupFlash, value);
            state.pickupColor = effect.color;
            break;
        default:
            break;
        }
    }
    // Persistent effects are absolute, not additive.
    const auto lowHealthIndex = static_cast<std::size_t>(ScreenEffectKind::LowHealth);
    if (m_persistentSet[lowHealthIndex]) {
        state.lowHealth = m_persistent[lowHealthIndex];
    }
    const auto speedBlurIndex = static_cast<std::size_t>(ScreenEffectKind::SpeedBlur);
    if (m_persistentSet[speedBlurIndex]) {
        state.speedBlur = m_persistent[speedBlurIndex];
    }
    return state;
}

// ---------------------------------------------------------------------------
// Update
// ---------------------------------------------------------------------------
void Effects::update(float deltaSeconds)
{
    const float dt = std::max(deltaSeconds, 0.0f);

    // Decals: age, fade, and remove expired ones.
    for (Decal& decal : m_decals) {
        decal.age += dt;
    }
    m_decals.erase(std::remove_if(m_decals.begin(), m_decals.end(),
                                  [](const Decal& decal) {
                                      return decal.lifetime > 0.0f && decal.age >= decal.lifetime;
                                  }),
                   m_decals.end());

    // Tracers.
    for (Tracer& tracer : m_tracers) {
        tracer.age += dt;
    }
    m_tracers.erase(std::remove_if(m_tracers.begin(), m_tracers.end(),
                                   [](const Tracer& tracer) {
                                       return tracer.lifetime > 0.0f &&
                                              tracer.age >= tracer.lifetime;
                                   }),
                    m_tracers.end());

    // Muzzle flashes.
    for (MuzzleFlash& flash : m_muzzleFlashes) {
        flash.age += dt;
    }
    m_muzzleFlashes.erase(std::remove_if(m_muzzleFlashes.begin(), m_muzzleFlashes.end(),
                                         [](const MuzzleFlash& flash) {
                                             return flash.lifetime > 0.0f &&
                                                    flash.age >= flash.lifetime;
                                         }),
                          m_muzzleFlashes.end());

    // Screen effects.
    for (ScreenEffect& effect : m_screenEffects) {
        effect.age += dt;
    }
    m_screenEffects.erase(std::remove_if(m_screenEffects.begin(), m_screenEffects.end(),
                                         [](const ScreenEffect& effect) {
                                             return effect.age >= effect.duration;
                                         }),
                          m_screenEffects.end());
}

void Effects::clear()
{
    m_decals.clear();
    m_tracers.clear();
    m_muzzleFlashes.clear();
    m_screenEffects.clear();
    for (std::size_t i = 0; i < static_cast<std::size_t>(ScreenEffectKind::Count); ++i) {
        m_persistentSet[i] = false;
        m_persistent[i] = 0.0f;
    }
}

} // namespace ge::render
