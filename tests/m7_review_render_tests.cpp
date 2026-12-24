// tests/m7_review_render_tests.cpp
// Regressions found in review of the M7 branch that need the renderer but not
// a GPU: the terrain content hash per render.
#include "render/shader_system.h"
#include "render/terrain_renderer.h"
#include "rhi/rhi_device.h"
#include "testing_framework.h"
#include "world/terrain.h"

#include <glm/gtc/matrix_transform.hpp>

#include <array>
#include <cmath>

using namespace ge;
using namespace ge::render;

TEST_CASE("terrain hashes its content once per render, not once per patch")
{
    rhi::MockDeviceState state;
    auto device = rhi::createMockDevice(&state);
    ShaderSystem shaders(*device);
    TerrainRenderer terrainRenderer(*device, shaders);

    world::TerrainConfig config;
    config.sampleCount = 129;
    config.sampleSpacing = 2.0f;
    config.origin = glm::dvec3(-128.0, 0.0, -128.0);
    world::TerrainData terrain(config);
    for (std::uint32_t z = 0; z < 129; ++z) {
        for (std::uint32_t x = 0; x < 129; ++x) {
            terrain.setHeightAtSample(x, z, std::sin(static_cast<float>(x) * 0.1f) * 2.0f);
        }
    }
    RenderCameraSnapshot camera;
    camera.worldPosition = glm::dvec3(0.0, 50.0, 0.0);
    camera.view = glm::mat4(1.0f);
    camera.unjitteredProj = glm::perspective(glm::radians(60.0f), 16.0f / 9.0f, 0.5f, 2000.0f);
    world::TerrainLodConfig lod;
    lod.maxLod = 3;
    lod.maxScreenErrorPixels = 3.0f;
    std::array<rhi::ITexture*, 4> textures{};
    rhi::ICommandList& cmd = device->immediateCommandList();
    rhi::RenderPassClearDesc pass;
    pass.width = 1280;
    pass.height = 720;
    for (int frame = 0; frame < 2; ++frame) {
        cmd.beginRenderPass(pass);
        terrainRenderer.render(cmd, terrain, lod, camera, textures, 720);
        cmd.endRenderPass();
        REQUIRE(terrainRenderer.stats().drawCalls > 1);
        // The hash walks every sample; per patch it was the dominant cost.
        CHECK(terrainRenderer.stats().contentHashes == 1u);
    }
    CHECK(terrainRenderer.stats().cacheHits > 1);
}
