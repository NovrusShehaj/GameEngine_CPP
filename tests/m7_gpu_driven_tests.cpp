// tests/m7_gpu_driven_tests.cpp
// M7-05 multi-draw indirect, Hi-Z culling, and VRAM-budgeted streaming.
#include "core/job_system.h"
#include "render/environment_renderer.h"
#include "render/gpu_driven.h"
#include "render/mesh.h"
#include "render/shader_system.h"
#include "render/streaming.h"
#include "render/terrain_renderer.h"
#include "rhi/rhi_device.h"
#include "testing_framework.h"
#include "world/terrain.h"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

using namespace ge;
using namespace ge::render;

namespace
{

RenderCameraSnapshot cameraAtOrigin()
{
    RenderCameraSnapshot camera;
    camera.worldPosition = WorldPosition(0.0);
    camera.view = glm::mat4(1.0f);
    camera.unjitteredProj = glm::perspective(glm::radians(60.0f), 16.0f / 9.0f, 0.1f, 100.0f);
    camera.fovRadians = glm::radians(60.0f);
    camera.nearZ = 0.1f;
    camera.farZ = 100.0f;
    return camera;
}

} // namespace

TEST_CASE("M7-05 HiZ pyramid is conservative and detects occluded boxes")
{
    HiZPyramid hiZ;
    std::vector<float> depth(std::size_t{32} * 32, 0.2f);
    REQUIRE(hiZ.build(32, 32, depth));
    CHECK(hiZ.width() == 32);
    CHECK(hiZ.height() == 32);
    CHECK(hiZ.levelCount() > 1);
    CHECK(hiZ.level(0)[0] == 0.2f);

    const glm::mat4 viewProj = glm::perspective(glm::radians(60.0f), 1.0f, 0.1f, 100.0f);
    // A box at depth 10 is behind the 0.2 depth surface (.2 corresponds to a
    // point just in front of the near plane): it is occluded.
    const bool visibleBehind =
        hiZ.testAABB(glm::vec3(-0.1f, -0.1f, -10.1f), glm::vec3(0.1f, 0.1f, -9.9f), viewProj);
    CHECK(!visibleBehind);

    std::fill(depth.begin(), depth.end(), 0.0f);
    REQUIRE(hiZ.build(32, 32, depth));
    // With a far clear depth the same box is visible.
    const bool visibleClear =
        hiZ.testAABB(glm::vec3(-0.1f, -0.1f, -10.1f), glm::vec3(0.1f, 0.1f, -9.9f), viewProj);
    CHECK(!visibleClear); // clear depth is 0.0 => an occluder, still occluded

    std::fill(depth.begin(), depth.end(), 1.0f);
    REQUIRE(hiZ.build(32, 32, depth));
    CHECK(hiZ.testAABB(glm::vec3(-0.1f, -0.1f, -10.1f), glm::vec3(0.1f, 0.1f, -9.9f), viewProj));
    CHECK(hiZ.testCount() >= 1);
}

TEST_CASE("M7-05 GPU-driven renderer builds indirect commands and culls")
{
    JobSystem jobs(2);
    rhi::MockDeviceState state;
    auto device = rhi::createMockDevice(&state);
    ShaderSystem shaders(*device);
    GpuDrivenRenderer renderer(*device, jobs, shaders);

    auto cube = MeshBuilder::createCube(*device, 0.5f);
    REQUIRE(cube != nullptr);
    const std::uint32_t meshId = renderer.addMesh(cube);
    REQUIRE(meshId != 0xFFFFFFFFu);

    std::vector<GpuDrivenInstance> instances;
    GpuDrivenInstance front;
    front.world = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, -5.0f));
    front.mesh = meshId;
    instances.push_back(front);
    GpuDrivenInstance behind = front;
    behind.world = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, 5.0f));
    instances.push_back(behind);
    renderer.setInstances(instances);

    renderer.update(cameraAtOrigin(), nullptr);
    CHECK(renderer.stats().residentInstances == 2);
    CHECK(renderer.stats().visibleInstances == 1);
    CHECK(renderer.stats().culledFrustum == 1);
    CHECK(!renderer.commands().empty());
    CHECK(renderer.stats().drawCalls >= 1);
    CHECK(renderer.stats().indirectCommands >= 1);
    CHECK(renderer.commands()[0].instanceCount >= 1);

    rhi::ICommandList& cmd = device->immediateCommandList();
    rhi::RenderPassClearDesc pass;
    pass.width = 64;
    pass.height = 64;
    cmd.beginRenderPass(pass);
    renderer.record(cmd);
    cmd.endRenderPass();
    CHECK(state.drawCalls >= 1);
    REQUIRE(renderer.instanceBuffer() != nullptr);
    glm::mat4 model(1.0f);
    renderer.instanceBuffer()->download(0, sizeof(glm::mat4), &model);
    CHECK(std::abs(std::abs(model[3][2]) - 5.0f) < 0.1f);
    CHECK(renderer.stats().instanceBufferBytes > 0);
    bool sawIndirect = false;
    for (const std::string& command : state.recordedCommands) {
        sawIndirect = sawIndirect || command == "drawIndexedIndirect";
    }
    CHECK(sawIndirect);

    // Occlude the front cube with a zero-depth Hi-Z surface.
    HiZPyramid hiZ;
    std::vector<float> depth(std::size_t{32} * 32, 0.0f);
    REQUIRE(hiZ.build(32, 32, depth));
    renderer.update(cameraAtOrigin(), &hiZ);
    CHECK(renderer.stats().visibleInstances == 0);
    CHECK(renderer.stats().culledHiZ == 1);
}

TEST_CASE("M7-05 HiZ compute culler dispatches and binds its resources")
{
    rhi::MockDeviceState state;
    auto device = rhi::createMockDevice(&state);
    ShaderSystem shaders(*device);
    HiZCuller culler(*device, shaders);

    rhi::TextureDesc depthDesc;
    depthDesc.format = rhi::TextureFormat::R32F;
    depthDesc.width = 64;
    depthDesc.height = 64;
    depthDesc.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::Storage;
    auto depth = device->createTexture(depthDesc);
    rhi::BufferDesc boundsDesc;
    boundsDesc.size = std::size_t{64} * 2 * sizeof(glm::vec4); // min and max per instance
    boundsDesc.usage = rhi::BufferUsage::Storage;
    auto bounds = device->createBuffer(boundsDesc);
    rhi::BufferDesc visibilityDesc;
    visibilityDesc.size = 64 * sizeof(std::uint32_t);
    visibilityDesc.usage = rhi::BufferUsage::Storage;
    auto visibility = device->createBuffer(visibilityDesc);

    rhi::ICommandList& cmd = device->immediateCommandList();
    culler.dispatch(cmd, depth.get(), bounds.get(), visibility.get(), 64, glm::mat4(1.0f));
    CHECK(culler.dispatchCount() == 1);
    CHECK(state.computeDispatches == 1);
    bool sawBarrier = false;
    for (const std::string& command : state.recordedCommands) {
        sawBarrier = sawBarrier || command == "memoryBarrier";
    }
    CHECK(sawBarrier);
}

TEST_CASE("M7-05 texture streaming respects the VRAM budget and evicts LRU")
{
    StreamingConfig config;
    config.vramBudgetBytes = 1000;
    config.maxUploadsPerFrame = 4;
    config.graceSeconds = 10.0;
    TextureStreamer streamer(config);

    TextureStreamDesc a;
    a.guid = assets::AssetGuid::fromPathDeterministic("textures/a.getex");
    a.width = 256;
    a.height = 256;
    a.baseBytes = 600;
    a.mipCount = 5;
    TextureStreamDesc b = a;
    b.guid = assets::AssetGuid::fromPathDeterministic("textures/b.getex");
    b.baseBytes = 600;
    REQUIRE(streamer.registerTexture(a));
    REQUIRE(streamer.registerTexture(b));

    streamer.request(a.guid, 0, 1, 0.0);
    streamer.request(b.guid, 0, 1, 0.0);
    auto uploads = streamer.tick(1.0);
    // Only one 600-byte texture fits in the 1000-byte budget.
    CHECK(uploads.size() == 1);
    CHECK(streamer.stats().bytesResident == 600);
    CHECK(streamer.stats().budgetRejections >= 1);
    CHECK(streamer.residentMip(a.guid) == 0 || streamer.residentMip(b.guid) == 0);

    // Raise the budget; the rejected request is reissued.
    streamer.setBudget(2000);
    streamer.request(a.guid, 0, 1, 2.0);
    streamer.request(b.guid, 0, 1, 2.0);
    uploads = streamer.tick(3.0);
    CHECK(uploads.size() == 1);
    CHECK(streamer.stats().bytesResident == 1200);

    // A tighter budget evicts the oldest unpinned texture.
    streamer.setBudget(800);
    CHECK(streamer.stats().bytesResident <= 800);
    CHECK(streamer.stats().evictions >= 1);

    // Mip requests use a smaller footprint.
    const std::size_t mip2 = streamer.estimatedBytes(a.guid, 2);
    CHECK(mip2 == 37); // 600 >> 4, with the integer shift
    streamer.request(a.guid, 2, 0, 4.0);
    uploads = streamer.tick(5.0);
    CHECK(!uploads.empty());
    CHECK(streamer.residentMip(a.guid) == 2);
}

TEST_CASE("M7-05 mesh LOD streaming cascades residency and budgets")
{
    StreamingConfig config;
    config.vramBudgetBytes = 900;
    config.maxUploadsPerFrame = 4;
    config.graceSeconds = 0.0;
    MeshLodStreamer streamer(config);
    MeshLodStreamDesc mesh;
    mesh.guid = assets::AssetGuid::fromPathDeterministic("meshes/city.gemesh");
    mesh.lodBytes = {400, 400, 400};
    REQUIRE(streamer.registerMesh(mesh));

    streamer.request(mesh.guid, 2, 1, 0.0);
    auto uploads = streamer.tick(1.0);
    CHECK(uploads.size() == 2); // 900-byte budget fits two 400-byte LODs
    CHECK(streamer.residentLod(mesh.guid) == 1);
    CHECK(streamer.stats().bytesResident == 800);

    streamer.setBudget(2000);
    streamer.request(mesh.guid, 2, 1, 2.0);
    uploads = streamer.tick(3.0);
    CHECK(uploads.size() == 1);
    CHECK(streamer.residentLod(mesh.guid) == 2);

    streamer.setBudget(500);
    CHECK(streamer.stats().bytesResident <= 500);
    CHECK(streamer.stats().evictions >= 1);
}

TEST_CASE("M7-03 terrain renderer extracts camera-relative patches and draws them")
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
    cmd.beginRenderPass(pass);
    terrainRenderer.render(cmd, terrain, lod, camera, textures, 720);
    cmd.endRenderPass();
    CHECK(terrainRenderer.stats().patches > 0);
    CHECK(terrainRenderer.stats().drawCalls > 0);
    CHECK(terrainRenderer.stats().triangles > 0);
    CHECK(state.drawCalls > 0);

    // A second frame reuses cached patch buffers.
    cmd.beginRenderPass(pass);
    terrainRenderer.render(cmd, terrain, lod, camera, textures, 720);
    cmd.endRenderPass();
    CHECK(terrainRenderer.stats().cacheHits > 0);
}

TEST_CASE("M7-06 sky pass draws from the environment frame and accepts weather changes")
{
    rhi::MockDeviceState state;
    auto device = rhi::createMockDevice(&state);
    ShaderSystem shaders(*device);
    EnvironmentRenderer sky(*device, shaders);
    world::EnvironmentConfig config;
    config.startingHour = 18.5f;
    world::EnvironmentSystem environment(config);
    environment.setWeatherPreset("Storm", 0.0f);
    environment.update(0.1f);
    RenderCameraSnapshot camera;
    camera.worldPosition = glm::dvec3(0.0);
    camera.view = glm::mat4(1.0f);
    camera.unjitteredProj = glm::perspective(glm::radians(60.0f), 16.0f / 9.0f, 0.1f, 1000.0f);
    rhi::ICommandList& cmd = device->immediateCommandList();
    rhi::RenderPassClearDesc pass;
    pass.width = 320;
    pass.height = 180;
    cmd.beginRenderPass(pass);
    sky.renderSky(cmd, environment.frame(), camera, 320, 180);
    cmd.endRenderPass();
    CHECK(sky.drawCalls() == 1);
    CHECK(state.drawCalls == 1);
}

TEST_CASE("M7-04 foliage visible instances feed the GPU-driven indirect path")
{
    rhi::MockDeviceState state;
    auto device = rhi::createMockDevice(&state);
    JobSystem jobs(1);
    ShaderSystem shaders(*device);
    GpuDrivenRenderer renderer(*device, jobs, shaders);
    auto cube = MeshBuilder::createCube(*device, 0.5f);
    const std::uint32_t meshId = renderer.addMesh(cube);
    REQUIRE(meshId != 0xFFFFFFFFu);

    world::FoliageSystem foliage;
    world::FoliageSpecies species;
    species.cullDistance = 1000.0f;
    foliage.addSpecies(species);
    world::FoliageCell cell;
    for (int i = 0; i < 5; ++i) {
        world::FoliageInstance instance;
        instance.position = glm::dvec3(static_cast<double>(i) * 2.0, 0.0, -8.0);
        cell.instances.push_back(instance);
    }
    foliage.addCell(cell);
    const glm::mat4 proj = glm::perspective(glm::radians(60.0f), 16.0f / 9.0f, 0.1f, 1000.0f);
    foliage.update(glm::dvec3(0.0), proj);
    REQUIRE(foliage.visibleInstances().size() == 5);

    std::vector<GpuDrivenInstance> instances;
    const std::array<std::uint32_t, 1> speciesMeshes{meshId};
    appendFoliageInstances(foliage, speciesMeshes, glm::dvec3(0.0), instances);
    CHECK(instances.size() == 5);
    CHECK(instances[0].mesh == meshId);
    renderer.setInstances(instances);
    renderer.update(cameraAtOrigin(), nullptr);
    CHECK(renderer.stats().visibleInstances == 5);
    CHECK(renderer.stats().drawCalls >= 1);
}
