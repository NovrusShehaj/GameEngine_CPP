// engine/include/render/effects.h
// CPU-side effects: projected decals, tracers, muzzle flashes and screen
// effects (M5-06).
//
// These are separate from the GPU particle system because they are cheap and
// stateful in ways a compute simulation is bad at: a decal has to be projected
// onto geometry and remembered, a tracer is a segment with a lifetime, a muzzle
// flash is a light plus a quad, and a screen effect is a full-screen pass. All
// of them are deterministic and testable without a GPU, which is what the
// headless build needs (D-10).
#pragma once

#include "rhi/rhi_device.h"

#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace ge::render
{

// A decal projected onto a surface. The projection is a box in the surface's
// tangent frame: `normal` is the surface normal, `tangent` the surface tangent,
// and the decal's quad is `size` metres across in that frame.
struct Decal {
    glm::vec3 position{0.0f};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    glm::vec3 tangent{1.0f, 0.0f, 0.0f};
    glm::vec2 size{0.25f, 0.25f};
    // Depth of the projection box, along the normal.
    float depth = 0.1f;
    glm::vec4 color{1.0f, 1.0f, 1.0f, 1.0f};
    // Seconds remaining; 0 means permanent (a level decal).
    float lifetime = 0.0f;
    float age = 0.0f;
    // Which atlas sub-rect to use.
    glm::vec4 atlasRect{0.0f, 0.0f, 1.0f, 1.0f};
    // Rotation about the normal, radians.
    float rotation = 0.0f;
    // Fade out over the last `fadeSeconds` of its life.
    float fadeSeconds = 0.5f;
    // Which surface layers this decal was placed on, for filtering.
    std::uint32_t surfaceLayer = 0;
};

// A tracer: a short-lived line from a muzzle to an impact.
struct Tracer {
    glm::vec3 from{0.0f};
    glm::vec3 to{0.0f};
    glm::vec4 color{1.0f, 0.85f, 0.4f, 1.0f};
    float width = 0.02f;
    float lifetime = 0.08f;
    float age = 0.0f;
    // The tracer's head travels at this speed; 0 means the whole segment is
    // visible immediately.
    float speed = 0.0f;
};

// A muzzle flash: a short-lived point light plus a billboard.
struct MuzzleFlash {
    glm::vec3 position{0.0f};
    glm::vec3 direction{0.0f, 0.0f, 1.0f};
    glm::vec4 color{1.0f, 0.8f, 0.4f, 1.0f};
    float radius = 0.15f;
    float lightIntensity = 8.0f;
    float lightRange = 6.0f;
    float lifetime = 0.05f;
    float age = 0.0f;
};

// A full-screen effect. Each kind is a post-process the renderer applies.
enum class ScreenEffectKind : std::uint8_t {
    None = 0,
    DamageFlash,  // red vignette pulse
    HitMarker,    // brief crosshair flash
    PickupFlash,  // brief white/green pulse
    LowHealth,    // persistent edge desaturation
    SpeedBlur,    // radial blur scaled by speed
    Count,
};

// One active screen effect with its intensity and remaining time.
struct ScreenEffect {
    ScreenEffectKind kind = ScreenEffectKind::None;
    // 0..1, scaled by the effect's own envelope.
    float intensity = 0.0f;
    float duration = 0.0f;
    float age = 0.0f;
    glm::vec4 color{1.0f, 0.0f, 0.0f, 1.0f};
};

// The renderer-facing description of the screen effects for one frame.
struct ScreenEffectState {
    float damageFlash = 0.0f;
    float hitMarker = 0.0f;
    float pickupFlash = 0.0f;
    float lowHealth = 0.0f;
    float speedBlur = 0.0f;
    glm::vec4 damageColor{0.8f, 0.05f, 0.05f, 1.0f};
    glm::vec4 pickupColor{0.4f, 1.0f, 0.5f, 1.0f};
};

struct EffectsConfig {
    std::size_t maxDecals = 512;
    std::size_t maxTracers = 256;
    std::size_t maxMuzzleFlashes = 32;
    // When the decal pool is full, the oldest is recycled.
    bool recycleOldestDecal = true;
};

// The effects manager. Owns the pools and advances them; the renderer reads the
// pools and draws them.
class Effects
{
public:
    explicit Effects(const EffectsConfig& config = {});
    ~Effects();

    Effects(const Effects&) = delete;
    Effects& operator=(const Effects&) = delete;
    Effects(Effects&&) = delete;
    Effects& operator=(Effects&&) = delete;

    // --- Decals -----------------------------------------------------------
    // Places a decal. Returns its index, or the recycled index when the pool is
    // full, or npos when it was dropped.
    static constexpr std::size_t kNoIndex = static_cast<std::size_t>(-1);
    std::size_t addDecal(const Decal& decal);
    std::size_t decalCount() const noexcept
    {
        return m_decals.size();
    }
    const std::vector<Decal>& decals() const noexcept
    {
        return m_decals;
    }
    void clearDecals()
    {
        m_decals.clear();
    }

    // --- Tracers ----------------------------------------------------------
    std::size_t addTracer(const Tracer& tracer);
    std::size_t tracerCount() const noexcept
    {
        return m_tracers.size();
    }
    const std::vector<Tracer>& tracers() const noexcept
    {
        return m_tracers;
    }
    // The visible head of a tracer at its current age, in [0, 1] along the
    // segment. 1 means fully drawn.
    static float tracerHead(const Tracer& tracer) noexcept;

    // --- Muzzle flashes ---------------------------------------------------
    std::size_t addMuzzleFlash(const MuzzleFlash& flash);
    std::size_t muzzleFlashCount() const noexcept
    {
        return m_muzzleFlashes.size();
    }
    const std::vector<MuzzleFlash>& muzzleFlashes() const noexcept
    {
        return m_muzzleFlashes;
    }
    // Total light intensity from every active flash, which the renderer adds to
    // the frame's light list.
    float muzzleFlashLightIntensity() const noexcept;

    // --- Screen effects ---------------------------------------------------
    void triggerScreenEffect(ScreenEffectKind kind, float intensity = 1.0f,
                             float duration = 0.25f, const glm::vec4& color = glm::vec4(0.0f));
    // Sets a persistent effect's intensity directly (low health, speed blur).
    void setPersistentScreenEffect(ScreenEffectKind kind, float intensity);
    ScreenEffectState screenEffects() const;
    std::size_t activeScreenEffectCount() const noexcept
    {
        return m_screenEffects.size();
    }

    // --- Update -----------------------------------------------------------
    // Ages every effect and removes the expired ones.
    void update(float deltaSeconds);
    void clear();

    // --- Diagnostics ------------------------------------------------------
    std::uint64_t decalsDropped() const noexcept
    {
        return m_decalsDropped;
    }

private:
    EffectsConfig m_config;
    std::vector<Decal> m_decals;
    std::vector<Tracer> m_tracers;
    std::vector<MuzzleFlash> m_muzzleFlashes;
    std::vector<ScreenEffect> m_screenEffects;
    // Persistent effects, indexed by kind. Negative means "not set".
    float m_persistent[static_cast<std::size_t>(ScreenEffectKind::Count)] = {};
    bool m_persistentSet[static_cast<std::size_t>(ScreenEffectKind::Count)] = {};
    std::uint64_t m_decalsDropped = 0;
};

} // namespace ge::render
