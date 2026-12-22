// engine/include/render/particles.h
// GPU particle system (M5-06).
//
// Simulation runs in a compute shader over a persistently-mapped particle
// buffer; the CPU only emits and never touches per-particle state. That is what
// makes tens of thousands of particles affordable, and it is the reason this is
// a separate system from the CPU-side effects (tracers, decals) that are cheap
// enough to keep on the CPU.
//
// The CPU-side surface is deliberately small and deterministic: emit() writes
// spawn parameters into a ring buffer, update() dispatches the simulation, and
// draw() issues one instanced draw. A headless build compiles the same class
// with the simulation stepping on the CPU instead, so gameplay code that emits
// particles still runs on a dedicated server without a GPU (D-10).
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

class ShaderSystem;

// One particle's spawn parameters. The GPU simulation integrates from these.
struct ParticleSpawn {
    glm::vec3 position{0.0f};
    glm::vec3 velocity{0.0f};
    // Seconds before the particle disappears.
    float lifetime = 1.0f;
    // Base size in world units.
    float startSize = 0.1f;
    float endSize = 0.0f;
    // Colour at birth and at death; the shader lerps between them.
    glm::vec4 startColor{1.0f, 1.0f, 1.0f, 1.0f};
    glm::vec4 endColor{1.0f, 1.0f, 1.0f, 0.0f};
    // Acceleration applied every step (gravity, wind, drag).
    glm::vec3 acceleration{0.0f, -9.81f, 0.0f};
    // Exponential velocity damping rate, per second. 1 halves the speed in
    // about 0.7 s; 0 disables drag. Applied as exp(-drag*dt) so it is
    // frame-rate independent.
    float drag = 0.0f;
    // Rotation of the billboard, radians, and its rate.
    float rotation = 0.0f;
    float rotationRate = 0.0f;
    // Which of the atlas's sub-rectangles to use, in [0, 1] UV space.
    glm::vec4 atlasRect{0.0f, 0.0f, 1.0f, 1.0f};
};

// A particle's live state. The GPU keeps this; the CPU mirrors it only in a
// headless build, where the simulation runs on the CPU.
// The layout matches the std430 `Particle` struct in the simulation and draw
// shaders, where vec3 and vec4 members are 16-byte aligned. The padding members
// keep the C++ offsets equal to the GPU ones (particles.cpp checks them).
struct ParticleState {
    glm::vec3 position{0.0f};
    float padding0 = 0.0f;
    glm::vec3 velocity{0.0f};
    float age = 0.0f;
    float lifetime = 1.0f;
    float startSize = 0.1f;
    float endSize = 0.0f;
    float padding1 = 0.0f;
    glm::vec4 startColor{1.0f, 1.0f, 1.0f, 1.0f};
    glm::vec4 endColor{1.0f, 1.0f, 1.0f, 0.0f};
    glm::vec3 acceleration{0.0f, -9.81f, 0.0f};
    float drag = 0.0f;
    float rotation = 0.0f;
    float rotationRate = 0.0f;
    float padding2[2] = {0.0f, 0.0f};
    glm::vec4 atlasRect{0.0f, 0.0f, 1.0f, 1.0f};
    // 0 when the slot is free.
    std::uint32_t alive = 0;
    std::uint32_t padding3[3] = {0u, 0u, 0u};
};

// A named emitter: a spawn rate, a spawn volume and a spawn parameter template.
struct ParticleEmitter {
    std::string name;
    // Particles per second.
    float rate = 0.0f;
    // A burst emitted once when the emitter is triggered.
    std::uint32_t burst = 0;
    bool looping = true;
    bool enabled = true;
    // Spawn volume: a box centred on the emitter's position.
    glm::vec3 halfExtents{0.0f};
    // Random speed range along a direction.
    glm::vec3 direction{0.0f, 1.0f, 0.0f};
    float speedMin = 1.0f;
    float speedMax = 2.0f;
    // Random spread cone half-angle, radians.
    float spreadRadians = 0.3f;
    // Per-particle parameter template.
    ParticleSpawn templateSpawn;
    // Seconds accumulated toward the next spawn.
    float accumulator = 0.0f;
    // Deterministic RNG state, so a headless replay emits identically.
    std::uint32_t rngState = 0x9E3779B9u;
};

struct ParticleSystemConfig {
    std::size_t maxParticles = 16384;
    // Workgroup size must match the compute shader.
    std::uint32_t workgroupSize = 256;
    // When true the simulation runs on the CPU (headless, tests). When false it
    // runs in a compute shader.
    bool cpuSimulation = false;
};

class ParticleSystem
{
public:
    // `device` may be null in a headless build, in which case the system runs
    // CPU-only and never creates GPU resources.
    ParticleSystem(rhi::IDevice* device, ShaderSystem* shaders,
                   const ParticleSystemConfig& config = {});
    ~ParticleSystem();

    ParticleSystem(const ParticleSystem&) = delete;
    ParticleSystem& operator=(const ParticleSystem&) = delete;
    ParticleSystem(ParticleSystem&&) = delete;
    ParticleSystem& operator=(ParticleSystem&&) = delete;

    const ParticleSystemConfig& config() const noexcept
    {
        return m_config;
    }
    std::size_t maxParticles() const noexcept
    {
        return m_config.maxParticles;
    }
    std::size_t aliveCount() const noexcept;

    // --- Emitters ---------------------------------------------------------
    // Registers an emitter and returns its index. Re-registering the same name
    // replaces it.
    std::size_t addEmitter(ParticleEmitter emitter);
    bool removeEmitter(std::string_view name);
    ParticleEmitter* findEmitter(std::string_view name);
    const ParticleEmitter* findEmitter(std::string_view name) const;
    std::size_t emitterCount() const noexcept
    {
        return m_emitters.size();
    }
    void setEmitterEnabled(std::string_view name, bool enabled);
    // Moves an emitter (a muzzle attached to a moving weapon).
    void setEmitterPosition(std::string_view name, const glm::vec3& position);
    // Fires an emitter's burst immediately.
    void triggerBurst(std::string_view name, const glm::vec3& position);

    // --- Emission ---------------------------------------------------------
    // Emits one particle. Returns false when the pool is full.
    bool emit(const ParticleSpawn& spawn);
    // Emits `count` particles from an emitter's template, with its spread.
    std::size_t emitFromEmitter(ParticleEmitter& emitter, std::uint32_t count,
                                const glm::vec3& position);

    // --- Simulation -------------------------------------------------------
    // Advances every particle and every emitter by `deltaSeconds`. On the GPU
    // path this dispatches the compute shader; on the CPU path it integrates
    // here.
    void update(float deltaSeconds);
    // Clears every particle.
    void clear();

    // --- Rendering --------------------------------------------------------
    // Issues the particle draw. Particle positions are in world space;
    // `viewProj` is camera-relative (D-13), so the shader subtracts
    // `cameraPosition` before projecting.
    void draw(rhi::ICommandList& cmd, const glm::mat4& viewProj, const glm::vec3& cameraRight,
              const glm::vec3& cameraUp, const glm::vec3& cameraPosition);
    // Sets the texture atlas the particles sample.
    void setAtlas(std::shared_ptr<rhi::ITexture> atlas, std::shared_ptr<rhi::ISampler> sampler);

    // --- CPU mirror (headless and tests) ----------------------------------
    // The live particle state. On the GPU path this is empty; on the CPU path it
    // is the authoritative simulation state.
    const std::vector<ParticleState>& cpuParticles() const noexcept
    {
        return m_cpuParticles;
    }

    // --- Diagnostics ------------------------------------------------------
    std::uint64_t emittedTotal() const noexcept
    {
        return m_emittedTotal;
    }
    std::uint64_t droppedTotal() const noexcept
    {
        return m_droppedTotal;
    }
    const std::string& lastError() const noexcept
    {
        return m_lastError;
    }

private:
    void updateCpu(float deltaSeconds);
    void updateEmitters(float deltaSeconds);
    bool ensureGpuResources();
    std::size_t findFreeSlot() const;
    // Deterministic xorshift, so a headless replay is reproducible.
    static std::uint32_t nextRandom(std::uint32_t& state) noexcept;
    static float randomFloat(std::uint32_t& state) noexcept;
    static glm::vec3 randomInCone(std::uint32_t& state, const glm::vec3& direction,
                                  float spreadRadians) noexcept;
    static glm::vec3 randomInBox(std::uint32_t& state, const glm::vec3& halfExtents) noexcept;

    ParticleSystemConfig m_config;
    rhi::IDevice* m_device = nullptr;
    ShaderSystem* m_shaders = nullptr;

    std::vector<ParticleEmitter> m_emitters;
    std::vector<ParticleState> m_cpuParticles;
    std::size_t m_aliveCount = 0;

    // GPU resources.
    std::shared_ptr<rhi::IBuffer> m_particleBuffer;
    std::shared_ptr<rhi::IBuffer> m_counterBuffer;
    std::shared_ptr<rhi::IPipeline> m_simulatePipeline;
    std::shared_ptr<rhi::IPipeline> m_drawPipeline;
    std::int32_t m_locCount = -1;
    std::int32_t m_locDeltaTime = -1;
    std::int32_t m_locViewProj = -1;
    std::int32_t m_locCameraRight = -1;
    std::int32_t m_locCameraUp = -1;
    std::int32_t m_locCameraPosition = -1;
    // GPU-path slot bookkeeping. The particle buffer is mapped write-only, so
    // the CPU never reads it back; instead it ages each slot exactly as the
    // compute shader does. A slot that expires waits kSlotReuseDelay updates
    // before reuse, so a dispatch still in flight cannot overwrite a new spawn.
    struct GpuSlot {
        float age = 0.0f;
        float lifetime = 0.0f;
        bool alive = false;
        std::uint8_t reuseDelay = 0;
    };
    static constexpr std::uint8_t kSlotReuseDelay = 2;
    std::vector<GpuSlot> m_gpuSlots;
    std::shared_ptr<rhi::ITexture> m_atlas;
    std::shared_ptr<rhi::ISampler> m_atlasSampler;
    // Sampled when no atlas is set, so untextured particles draw in their
    // colour instead of black.
    std::shared_ptr<rhi::ITexture> m_whiteTexture;
    std::shared_ptr<rhi::ISampler> m_whiteSampler;
    bool m_gpuReady = false;

    std::uint64_t m_emittedTotal = 0;
    std::uint64_t m_droppedTotal = 0;
    std::string m_lastError;
};

} // namespace ge::render
