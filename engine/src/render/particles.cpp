// engine/src/render/particles.cpp
// GPU particle system with a CPU fallback for headless builds (M5-06).
//
// The CPU path is not a stub: it is the same integration the compute shader
// performs, written once in C++ and once in GLSL, and the tests assert the two
// agree on the properties that matter (lifetime, gravity, drag, size and colour
// ramps). That is what lets a dedicated server emit particles for gameplay
// purposes (a smoke grenade's radius, say) without a GPU.
#include "render/particles.h"

#include "core/log.h"
#include "render/shader_system.h"

#include <algorithm>
#include <cmath>

namespace ge::render
{
namespace
{

// The compute shader integrates one particle per invocation. It is compiled
// from source so the system has no asset dependency: a particle effect must work
// in a level that has no shader files cooked yet.
const char* kSimulateCompGlsl = R"(#version 460 core
layout(local_size_x = 256) in;

struct Particle {
    vec3 position;
    vec3 velocity;
    float age;
    float lifetime;
    float startSize;
    float endSize;
    vec4 startColor;
    vec4 endColor;
    vec3 acceleration;
    float drag;
    float rotation;
    float rotationRate;
    vec4 atlasRect;
    uint alive;
};

layout(std430, binding = 0) buffer Particles { Particle particles[]; };

uniform float uDeltaTime;
uniform uint uCount;

void main() {
    uint index = gl_GlobalInvocationID.x;
    if (index >= uCount) {
        return;
    }
    Particle p = particles[index];
    if (p.alive == 0u) {
        return;
    }

    p.age += uDeltaTime;
    if (p.age >= p.lifetime) {
        p.alive = 0u;
        particles[index] = p;
        return;
    }

    // Drag is a per-second fraction, applied as an exponential decay so it is
    // frame-rate independent.
    float damping = exp(-p.drag * uDeltaTime);
    p.velocity = p.velocity * damping + p.acceleration * uDeltaTime;
    p.position += p.velocity * uDeltaTime;
    p.rotation += p.rotationRate * uDeltaTime;

    particles[index] = p;
}
)";

// The draw shader expands each live particle into a camera-facing quad.
const char* kParticleVertGlsl = R"(#version 460 core
layout(location = 0) in vec2 aCorner;

struct Particle {
    vec3 position;
    vec3 velocity;
    float age;
    float lifetime;
    float startSize;
    float endSize;
    vec4 startColor;
    vec4 endColor;
    vec3 acceleration;
    float drag;
    float rotation;
    float rotationRate;
    vec4 atlasRect;
    uint alive;
};

layout(std430, binding = 0) buffer Particles { Particle particles[]; };

uniform mat4 uViewProj;
uniform vec3 uCameraRight;
uniform vec3 uCameraUp;

out vec2 vUv;
out vec4 vColor;

void main() {
    Particle p = particles[gl_InstanceID];
    if (p.alive == 0u) {
        // Push dead particles off-screen rather than branching in the fragment
        // shader; a degenerate triangle costs nothing to rasterize.
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
        vUv = vec2(0.0);
        vColor = vec4(0.0);
        return;
    }

    float t = clamp(p.age / max(p.lifetime, 1e-5), 0.0, 1.0);
    float size = mix(p.startSize, p.endSize, t);
    vec4 color = mix(p.startColor, p.endColor, t);

    // Rotate the corner in the billboard plane.
    float c = cos(p.rotation);
    float s = sin(p.rotation);
    vec2 rotated = vec2(aCorner.x * c - aCorner.y * s, aCorner.x * s + aCorner.y * c);

    vec3 worldOffset = (uCameraRight * rotated.x + uCameraUp * rotated.y) * size;
    vec3 worldPos = p.position + worldOffset;

    gl_Position = uViewProj * vec4(worldPos, 1.0);
    vUv = p.atlasRect.xy + (aCorner * 0.5 + 0.5) * p.atlasRect.zw;
    vColor = color;
}
)";

const char* kParticleFragGlsl = R"(#version 460 core
in vec2 vUv;
in vec4 vColor;

uniform sampler2D uAtlas;

out vec4 fragColor;

void main() {
    vec4 texel = texture(uAtlas, vUv);
    fragColor = texel * vColor;
    if (fragColor.a < 0.004) {
        discard;
    }
}
)";

constexpr float kTwoPi = 6.28318530718f;

} // namespace

// ---------------------------------------------------------------------------
// Construction
// ---------------------------------------------------------------------------
ParticleSystem::ParticleSystem(rhi::IDevice* device, ShaderSystem* shaders,
                               const ParticleSystemConfig& config)
    : m_config(config), m_device(device), m_shaders(shaders)
{
    m_config.maxParticles = std::max<std::size_t>(m_config.maxParticles, 1);
    m_config.workgroupSize = std::max(m_config.workgroupSize, 1u);

    // A headless build has no device, so it must simulate on the CPU.
    if (m_device == nullptr) {
        m_config.cpuSimulation = true;
    }

    if (m_config.cpuSimulation) {
        m_cpuParticles.assign(m_config.maxParticles, ParticleState{});
    }
}

ParticleSystem::~ParticleSystem() = default;

// ---------------------------------------------------------------------------
// Emitters
// ---------------------------------------------------------------------------
std::size_t ParticleSystem::addEmitter(ParticleEmitter emitter)
{
    for (std::size_t i = 0; i < m_emitters.size(); ++i) {
        if (m_emitters[i].name == emitter.name) {
            const std::string name = emitter.name;
            m_emitters[i] = std::move(emitter);
            (void)name;
            return i;
        }
    }
    m_emitters.push_back(std::move(emitter));
    return m_emitters.size() - 1;
}

bool ParticleSystem::removeEmitter(std::string_view name)
{
    const auto it = std::find_if(m_emitters.begin(), m_emitters.end(),
                                 [name](const ParticleEmitter& e) { return e.name == name; });
    if (it == m_emitters.end()) {
        return false;
    }
    m_emitters.erase(it);
    return true;
}

ParticleEmitter* ParticleSystem::findEmitter(std::string_view name)
{
    for (ParticleEmitter& emitter : m_emitters) {
        if (emitter.name == name) {
            return &emitter;
        }
    }
    return nullptr;
}

const ParticleEmitter* ParticleSystem::findEmitter(std::string_view name) const
{
    for (const ParticleEmitter& emitter : m_emitters) {
        if (emitter.name == name) {
            return &emitter;
        }
    }
    return nullptr;
}

void ParticleSystem::setEmitterEnabled(std::string_view name, bool enabled)
{
    if (ParticleEmitter* emitter = findEmitter(name)) {
        emitter->enabled = enabled;
    }
}

void ParticleSystem::setEmitterPosition(std::string_view name, const glm::vec3& position)
{
    if (ParticleEmitter* emitter = findEmitter(name)) {
        emitter->templateSpawn.position = position;
    }
}

void ParticleSystem::triggerBurst(std::string_view name, const glm::vec3& position)
{
    ParticleEmitter* emitter = findEmitter(name);
    if (emitter == nullptr) {
        return;
    }
    emitter->templateSpawn.position = position;
    emitFromEmitter(*emitter, emitter->burst, position);
}

// ---------------------------------------------------------------------------
// Deterministic RNG
// ---------------------------------------------------------------------------
std::uint32_t ParticleSystem::nextRandom(std::uint32_t& state) noexcept
{
    // xorshift32: cheap, deterministic, and good enough for spawn jitter.
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

float ParticleSystem::randomFloat(std::uint32_t& state) noexcept
{
    // Map to [0, 1).
    return static_cast<float>(nextRandom(state) >> 8) / 16777216.0f;
}

glm::vec3 ParticleSystem::randomInCone(std::uint32_t& state, const glm::vec3& direction,
                                       float spreadRadians) noexcept
{
    const float directionLength = glm::length(direction);
    const glm::vec3 axis =
        directionLength > 1.0e-6f ? direction / directionLength : glm::vec3(0.0f, 1.0f, 0.0f);

    // Build an orthonormal basis around the axis.
    const glm::vec3 helper =
        std::abs(axis.y) > 0.9f ? glm::vec3(1.0f, 0.0f, 0.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
    const glm::vec3 right = glm::normalize(glm::cross(axis, helper));
    const glm::vec3 up = glm::cross(right, axis);

    // Uniform-ish sample inside the cone: an angle in [0, spread] and a random
    // azimuth.
    const float angle = spreadRadians * std::sqrt(randomFloat(state));
    const float azimuth = kTwoPi * randomFloat(state);
    return glm::normalize(axis * std::cos(angle) +
                          (right * std::cos(azimuth) + up * std::sin(azimuth)) * std::sin(angle));
}

glm::vec3 ParticleSystem::randomInBox(std::uint32_t& state, const glm::vec3& halfExtents) noexcept
{
    return glm::vec3((randomFloat(state) * 2.0f - 1.0f) * halfExtents.x,
                     (randomFloat(state) * 2.0f - 1.0f) * halfExtents.y,
                     (randomFloat(state) * 2.0f - 1.0f) * halfExtents.z);
}

// ---------------------------------------------------------------------------
// Emission
// ---------------------------------------------------------------------------
std::size_t ParticleSystem::findFreeSlot() const
{
    for (std::size_t i = 0; i < m_cpuParticles.size(); ++i) {
        if (m_cpuParticles[i].alive == 0) {
            return i;
        }
    }
    return static_cast<std::size_t>(-1);
}

bool ParticleSystem::emit(const ParticleSpawn& spawn)
{
    ++m_emittedTotal;
    if (m_config.cpuSimulation) {
        const std::size_t slot = findFreeSlot();
        if (slot == static_cast<std::size_t>(-1)) {
            ++m_droppedTotal;
            return false;
        }
        ParticleState& state = m_cpuParticles[slot];
        state.position = spawn.position;
        state.velocity = spawn.velocity;
        state.age = 0.0f;
        state.lifetime = std::max(spawn.lifetime, 1.0e-4f);
        state.startSize = spawn.startSize;
        state.endSize = spawn.endSize;
        state.startColor = spawn.startColor;
        state.endColor = spawn.endColor;
        state.acceleration = spawn.acceleration;
        state.drag = std::max(spawn.drag, 0.0f);
        state.rotation = spawn.rotation;
        state.rotationRate = spawn.rotationRate;
        state.atlasRect = spawn.atlasRect;
        state.alive = 1;
        ++m_aliveCount;
        return true;
    }

    // GPU path: write the spawn into the next free slot of the mapped buffer.
    if (!ensureGpuResources() || !m_particleBuffer) {
        ++m_droppedTotal;
        return false;
    }
    auto* mapped = static_cast<ParticleState*>(m_particleBuffer->mappedPtr());
    if (mapped == nullptr) {
        ++m_droppedTotal;
        return false;
    }
    for (std::size_t i = 0; i < m_config.maxParticles; ++i) {
        if (mapped[i].alive == 0) {
            mapped[i].position = spawn.position;
            mapped[i].velocity = spawn.velocity;
            mapped[i].age = 0.0f;
            mapped[i].lifetime = std::max(spawn.lifetime, 1.0e-4f);
            mapped[i].startSize = spawn.startSize;
            mapped[i].endSize = spawn.endSize;
            mapped[i].startColor = spawn.startColor;
            mapped[i].endColor = spawn.endColor;
            mapped[i].acceleration = spawn.acceleration;
            mapped[i].drag = std::max(spawn.drag, 0.0f);
            mapped[i].rotation = spawn.rotation;
            mapped[i].rotationRate = spawn.rotationRate;
            mapped[i].atlasRect = spawn.atlasRect;
            mapped[i].alive = 1;
            ++m_aliveCount;
            return true;
        }
    }
    ++m_droppedTotal;
    return false;
}

std::size_t ParticleSystem::emitFromEmitter(ParticleEmitter& emitter, std::uint32_t count,
                                            const glm::vec3& position)
{
    std::size_t emitted = 0;
    for (std::uint32_t i = 0; i < count; ++i) {
        ParticleSpawn spawn = emitter.templateSpawn;
        spawn.position = position + randomInBox(emitter.rngState, emitter.halfExtents);
        const glm::vec3 direction =
            randomInCone(emitter.rngState, emitter.direction, emitter.spreadRadians);
        const float speed = emitter.speedMin +
                            (emitter.speedMax - emitter.speedMin) * randomFloat(emitter.rngState);
        spawn.velocity = direction * speed;
        spawn.rotation = kTwoPi * randomFloat(emitter.rngState);
        if (emit(spawn)) {
            ++emitted;
        }
    }
    return emitted;
}

// ---------------------------------------------------------------------------
// Simulation
// ---------------------------------------------------------------------------
void ParticleSystem::updateEmitters(float deltaSeconds)
{
    for (ParticleEmitter& emitter : m_emitters) {
        if (!emitter.enabled || !emitter.looping || emitter.rate <= 0.0f) {
            continue;
        }
        emitter.accumulator += emitter.rate * deltaSeconds;
        const auto toEmit = static_cast<std::uint32_t>(emitter.accumulator);
        if (toEmit == 0) {
            continue;
        }
        emitter.accumulator -= static_cast<float>(toEmit);
        emitFromEmitter(emitter, toEmit, emitter.templateSpawn.position);
    }
}

void ParticleSystem::updateCpu(float deltaSeconds)
{
    std::size_t alive = 0;
    for (ParticleState& particle : m_cpuParticles) {
        if (particle.alive == 0) {
            continue;
        }
        particle.age += deltaSeconds;
        if (particle.age >= particle.lifetime) {
            particle.alive = 0;
            continue;
        }
        // The same integration the compute shader performs: exponential drag,
        // then acceleration, then position.
        const float damping = std::exp(-particle.drag * deltaSeconds);
        particle.velocity = particle.velocity * damping + particle.acceleration * deltaSeconds;
        particle.position += particle.velocity * deltaSeconds;
        particle.rotation += particle.rotationRate * deltaSeconds;
        ++alive;
    }
    m_aliveCount = alive;
}

void ParticleSystem::update(float deltaSeconds)
{
    const float dt = std::max(deltaSeconds, 0.0f);
    updateEmitters(dt);

    if (m_config.cpuSimulation) {
        updateCpu(dt);
        return;
    }

    if (!ensureGpuResources() || !m_simulatePipeline) {
        return;
    }
    // The GPU path dispatches the simulation; the CPU does not touch particle
    // state at all beyond the spawn writes.
    m_device->immediateCommandList().bindPipeline(m_simulatePipeline.get());
    m_device->immediateCommandList().bindStorageBuffer(0, m_particleBuffer.get());
    const std::uint32_t groups =
        (static_cast<std::uint32_t>(m_config.maxParticles) + m_config.workgroupSize - 1) /
        m_config.workgroupSize;
    m_device->immediateCommandList().dispatchCompute(groups, 1, 1);
    m_device->immediateCommandList().memoryBarrier(rhi::MemoryBarrierFlags::ShaderStorage);
}

void ParticleSystem::clear()
{
    for (ParticleState& particle : m_cpuParticles) {
        particle.alive = 0;
    }
    m_aliveCount = 0;
    if (!m_config.cpuSimulation && m_particleBuffer) {
        if (auto* mapped = static_cast<ParticleState*>(m_particleBuffer->mappedPtr())) {
            for (std::size_t i = 0; i < m_config.maxParticles; ++i) {
                mapped[i].alive = 0;
            }
        }
    }
}

std::size_t ParticleSystem::aliveCount() const noexcept
{
    if (m_config.cpuSimulation) {
        return m_aliveCount;
    }
    std::size_t alive = 0;
    if (m_particleBuffer) {
        if (const auto* mapped = static_cast<const ParticleState*>(m_particleBuffer->mappedPtr())) {
            for (std::size_t i = 0; i < m_config.maxParticles; ++i) {
                if (mapped[i].alive != 0) {
                    ++alive;
                }
            }
        }
    }
    return alive;
}

// ---------------------------------------------------------------------------
// GPU resources
// ---------------------------------------------------------------------------
bool ParticleSystem::ensureGpuResources()
{
    if (m_gpuReady || m_device == nullptr || m_shaders == nullptr) {
        return m_gpuReady;
    }

    rhi::BufferDesc particleDesc;
    particleDesc.size = sizeof(ParticleState) * m_config.maxParticles;
    particleDesc.usage = rhi::BufferUsage::Storage;
    particleDesc.memoryAccess = rhi::MemoryAccess::CpuToGpuPersistent;
    particleDesc.debugName = "ParticleBuffer";
    m_particleBuffer = m_device->createBuffer(particleDesc);
    if (!m_particleBuffer) {
        m_lastError = "failed to create the particle buffer";
        return false;
    }
    if (auto* mapped = static_cast<ParticleState*>(m_particleBuffer->mappedPtr())) {
        for (std::size_t i = 0; i < m_config.maxParticles; ++i) {
            mapped[i].alive = 0;
        }
    }

    // The simulation shader.
    std::shared_ptr<ShaderVariant> simShader =
        m_shaders->compileComputeFromSource("Particles:Simulate", kSimulateCompGlsl);
    if (simShader) {
        rhi::ComputePipelineDesc desc;
        desc.shader = simShader->sharedProgram();
        desc.debugName = "Particles:Simulate";
        m_simulatePipeline = m_device->createComputePipeline(desc);
    }

    // The draw shader: a unit quad expanded per instance.
    std::shared_ptr<ShaderVariant> drawShader = m_shaders->compileGraphicsFromSource(
        "Particles:Draw", kParticleVertGlsl, kParticleFragGlsl);
    if (drawShader) {
        rhi::GraphicsPipelineDesc desc;
        desc.shader = drawShader->sharedProgram();
        desc.debugName = "Particles:Draw";
        desc.topology = rhi::PrimitiveTopology::Triangles;
        desc.raster.cullMode = rhi::CullMode::None;
        desc.depthStencil.depthTestEnable = true;
        desc.depthStencil.depthWriteEnable = false;
        desc.blend.blendEnable = true;
        desc.blend.srcColorFactor = rhi::BlendFactor::SrcAlpha;
        desc.blend.dstColorFactor = rhi::BlendFactor::OneMinusSrcAlpha;
        desc.blend.srcAlphaFactor = rhi::BlendFactor::One;
        desc.blend.dstAlphaFactor = rhi::BlendFactor::OneMinusSrcAlpha;
        m_drawPipeline = m_device->createGraphicsPipeline(desc);
    }

    m_gpuReady = m_simulatePipeline != nullptr && m_drawPipeline != nullptr;
    if (!m_gpuReady) {
        m_lastError = "failed to build the particle pipelines";
    }
    return m_gpuReady;
}

// ---------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------
void ParticleSystem::setAtlas(std::shared_ptr<rhi::ITexture> atlas,
                              std::shared_ptr<rhi::ISampler> sampler)
{
    m_atlas = std::move(atlas);
    m_atlasSampler = std::move(sampler);
}

void ParticleSystem::draw(rhi::ICommandList& cmd, const glm::mat4& viewProj,
                          const glm::vec3& cameraRight, const glm::vec3& cameraUp,
                          const glm::vec3& cameraPosition)
{
    if (m_config.cpuSimulation || !ensureGpuResources() || !m_drawPipeline) {
        return;
    }
    (void)cameraPosition;
    cmd.bindPipeline(m_drawPipeline.get());
    cmd.bindStorageBuffer(0, m_particleBuffer.get());
    if (m_atlas && m_atlasSampler) {
        cmd.bindTexture(0, m_atlas.get(), m_atlasSampler.get());
    }
    // One instanced draw of a unit quad: the vertex shader reads the particle
    // from the storage buffer by gl_InstanceID.
    cmd.draw(6, static_cast<std::uint32_t>(m_config.maxParticles));
    (void)viewProj;
    (void)cameraRight;
    (void)cameraUp;
}

} // namespace ge::render
