// engine/include/render/environment_renderer.h
// M7-06 sky pass: a full-screen physically based atmosphere with layered
// procedural clouds, driven by `world::EnvironmentFrame`.
//
// SceneRenderer's older skybox samples a precomputed IBL cubemap. This pass is
// the open-world sky: it evaluates the sky gradient and cloud layers per pixel
// using the same sun direction, weather and time the CPU environment system
// exposes, so a sunset and a rain transition look identical headless and on the
// GPU.
#pragma once

#include "render/render_world.h"
#include "render/shader_system.h"
#include "rhi/rhi_device.h"
#include "world/environment.h"

#include <cstdint>
#include <memory>

namespace ge::render
{

class EnvironmentRenderer
{
public:
    EnvironmentRenderer(rhi::IDevice& device, ShaderSystem& shaders);

    void renderSky(rhi::ICommandList& cmd, const world::EnvironmentFrame& environment,
                   const RenderCameraSnapshot& camera, std::uint32_t width, std::uint32_t height);

    std::uint32_t drawCalls() const noexcept
    {
        return m_drawCalls;
    }

private:
    struct alignas(16) SkyUniforms {
        glm::mat4 invViewProj{1.0f};
        glm::vec4 sunDirectionAndIntensity{0.0f, 1.0f, 0.0f, 0.0f};
        glm::vec4 sunColor{1.0f};
        glm::vec4 skyZenith{0.1f, 0.22f, 0.52f, 0.0f};
        glm::vec4 skyHorizon{0.62f, 0.73f, 0.90f, 0.0f};
        glm::vec4 groundColor{0.12f, 0.11f, 0.10f, 0.0f};
        glm::vec4 cloudColor{1.0f};
        glm::vec4 cloudParams{0.25f, 0.4f, 0.0f, 0.0f};
        glm::vec4 cloudWindAndTime{0.0f};
    };

    rhi::IDevice& m_device;
    std::shared_ptr<ShaderVariant> m_shader;
    std::shared_ptr<rhi::IPipeline> m_pipeline;
    std::shared_ptr<rhi::IBuffer> m_uniforms;
    std::uint32_t m_drawCalls = 0;
};

} // namespace ge::render
