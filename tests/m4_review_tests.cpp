// tests/m4_review_tests.cpp
// Regressions found in review of the M3-M4 branch, run on the mock device:
// asset-table capacity, logicalPath under concurrent loads, a material whose
// textures are still loading, the scene binder dropping a cleared reference,
// light direction under a rotated parent, the masked depth-prepass alpha test,
// and TAA reprojection while the camera moves.
#include "assets/asset_database.h"
#include "assets/asset_system.h"
#include "core/Scene.h"
#include "core/job_system.h"
#include "core/log.h"
#include "ecs/ECSManager.h"
#include "gecook/cooker.h"
#include "render/material.h"
#include "render/mesh.h"
#include "render/model_asset.h"
#include "render/render_world.h"
#include "render/scene_asset_binder.h"
#include "render/scene_renderer.h"
#include "rhi/rhi_device.h"
#include "scene/components.h"
#include "scene/reflection.h"
#include "testing_framework.h"

#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <process.h>
#define GE_REVIEW_PID _getpid()
#else
#include <unistd.h>
#define GE_REVIEW_PID getpid()
#endif

using namespace ge;

namespace
{

struct ScratchDir {
    std::filesystem::path dir;
    explicit ScratchDir(const std::string& tag)
    {
        dir = std::filesystem::temp_directory_path() /
              ("ge_m4_review_" + tag + "_" + std::to_string(GE_REVIEW_PID));
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        std::filesystem::create_directories(dir, ec);
    }
    ~ScratchDir()
    {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
    ScratchDir(const ScratchDir&) = delete;
    ScratchDir& operator=(const ScratchDir&) = delete;
    ScratchDir(ScratchDir&&) = delete;
    ScratchDir& operator=(ScratchDir&&) = delete;
};

void writeText(const std::filesystem::path& path, const std::string& text)
{
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream(path, std::ios::binary) << text;
}

void writeTga(const std::filesystem::path& path, std::uint16_t width, std::uint16_t height)
{
    std::vector<std::uint8_t> bytes(18u + static_cast<std::size_t>(width) * height * 4u, 0u);
    bytes[2] = 2u;
    bytes[12] = static_cast<std::uint8_t>(width & 0xFFu);
    bytes[13] = static_cast<std::uint8_t>((static_cast<unsigned int>(width) >> 8u) & 0xFFu);
    bytes[14] = static_cast<std::uint8_t>(height & 0xFFu);
    bytes[15] = static_cast<std::uint8_t>((static_cast<unsigned int>(height) >> 8u) & 0xFFu);
    bytes[16] = 32u;
    for (std::size_t i = 18; i < bytes.size(); ++i) {
        bytes[i] = static_cast<std::uint8_t>(i * 7u);
    }
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream(path, std::ios::binary)
        .write(reinterpret_cast<const char*>(bytes.data()),
               static_cast<std::streamsize>(bytes.size()));
}

bool cookSources(const std::filesystem::path& source, const std::filesystem::path& cache)
{
    cook::CookOptions options{};
    options.sourceRoot = source;
    options.outputCacheRoot = cache;
    return cook::AssetCooker::execute(options).success;
}

assets::AssetGuid cookedGuid(const std::filesystem::path& cache, const std::string& logicalPath)
{
    assets::CookCache index(cache);
    if (!index.loadManifest()) {
        return {};
    }
    const assets::CookCacheEntry* entry = index.findByLogicalPath(logicalPath);
    return entry != nullptr ? entry->guid : assets::AssetGuid{};
}

const char* kCubeObj = "v -0.5 -0.5 -0.5\nv 0.5 -0.5 -0.5\nv 0.5 0.5 -0.5\nv -0.5 0.5 -0.5\n"
                       "v -0.5 -0.5 0.5\nv 0.5 -0.5 0.5\nv 0.5 0.5 0.5\nv -0.5 0.5 0.5\n"
                       "f 1 3 2\nf 1 4 3\nf 5 6 7\nf 5 7 8\nf 1 5 8\nf 1 8 4\nf 2 3 7\nf 2 7 6\n"
                       "f 1 2 6\nf 1 6 5\nf 4 8 7\nf 4 7 3\n";

bool matricesNear(const glm::mat4& a, const glm::mat4& b, float tolerance = 1e-4f)
{
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            if (std::abs(a[c][r] - b[c][r]) > tolerance * std::max(1.0f, std::abs(b[c][r]))) {
                return false;
            }
        }
    }
    return true;
}

// A scene with one masked cube in front of the camera and a shadow-casting sun.
struct MaskedScene {
    ECSManager ecs;
    Scene scene{ecs};
    std::shared_ptr<render::Material> material;

    MaskedScene(rhi::IDevice& device, float alphaFactor, bool shadows = true)
    {
        material = std::make_shared<render::Material>("Masked");
        material->alphaMode = render::AlphaMode::Mask;
        material->alphaCutoff = 0.5f;
        material->baseColorFactor = glm::vec4(1.0f, 1.0f, 1.0f, alphaFactor);
        const Entity cube = scene.createEntity("cube");
        ecs.addComponent<render::RenderableComponent>(
            cube,
            render::RenderableComponent{
                render::MeshBuilder::createCube(device, 0.5f, false), {material}, true, true});
        const Entity sunEntity = scene.createEntity("sun");
        LightComponent sun;
        sun.type = LightType::Directional;
        sun.intensity = 3.0f;
        sun.castsShadows = shadows;
        ecs.addComponent<LightComponent>(sunEntity, sun);
        scene.camera().setPosition(glm::dvec3(0.0, 1.0, 4.0));
        scene.camera().setTarget(glm::dvec3(0.0, 0.0, 0.0));
        scene.camera().setViewportSize(64, 64);
    }
};

render::SceneRendererConfig smallRendererConfig(render::AntiAliasingMode aa)
{
    render::SceneRendererConfig config;
    config.width = 64;
    config.height = 64;
    config.msaaSamples = 1;
    config.post.antiAliasing = aa;
    return config;
}

} // namespace

// --- Asset system --------------------------------------------------------------

TEST_CASE("a full mesh table does not block texture loads")
{
    // Every request below fails (nothing is cooked), which logs an error each;
    // keep the output readable.
    const LogLevel previous = Logger::level();
    Logger::setLevel(LogLevel::Off);

    JobSystem jobs(2);
    auto device = rhi::createMockDevice();
    assets::AssetSystem sys(*device, &jobs);
    std::vector<assets::MeshHandle> meshes;
    meshes.reserve(assets::AssetSystem::kMaxResidentAssets);
    std::size_t accepted = 0;
    for (std::size_t i = 0; i < assets::AssetSystem::kMaxResidentAssets; ++i) {
        meshes.push_back(sys.requestMeshAsync(
            assets::AssetGuid::fromPathDeterministic("missing/mesh_" + std::to_string(i))));
        accepted += meshes.back().valid() ? 1u : 0u;
    }
    sys.waitForAllAsyncLoads();
    CHECK(accepted == assets::AssetSystem::kMaxResidentAssets);

    // The mesh table is full and every entry is still held, so one more mesh
    // is refused. The texture table has its own limit and still has room.
    CHECK(!sys.requestMeshAsync(assets::AssetGuid::fromPathDeterministic("missing/one_more"))
               .valid());
    const assets::TextureHandle texture =
        sys.requestTextureAsync(assets::AssetGuid::fromPathDeterministic("missing/texture"));
    CHECK(texture.valid());
    sys.waitForAllAsyncLoads();
    Logger::setLevel(previous);
}

TEST_CASE("logicalPath of a GUID load is filled in and safe to read while it loads")
{
    ScratchDir tmp("logical_path");
    writeTga(tmp.dir / "src/textures/a.tga", 64, 64);
    REQUIRE(cookSources(tmp.dir / "src", tmp.dir / "cache"));
    const assets::AssetGuid guid = cookedGuid(tmp.dir / "cache", "textures/a.tga");
    REQUIRE(guid.valid());

    JobSystem jobs(2);
    auto device = rhi::createMockDevice();
    assets::AssetSystem sys(*device, &jobs);
    REQUIRE(sys.setCookCacheRoot(tmp.dir / "cache"));

    const assets::TextureHandle texture = sys.requestTextureAsync(guid);
    // The worker fills the path in while this thread reads it. Returning a
    // reference to the string raced with that write (ThreadSanitizer reports
    // it); the accessor now copies under the entry's lock.
    std::atomic<bool> loaded{false};
    std::thread reader([&texture, &loaded] {
        while (!loaded.load(std::memory_order_acquire)) {
            const std::string path = texture.logicalPath();
            (void)path;
        }
    });
    sys.waitForAllAsyncLoads();
    loaded.store(true, std::memory_order_release);
    reader.join();
    CHECK(texture.isReady());
    CHECK(texture.logicalPath() == "textures/a.tga");
}

TEST_CASE("a material finalized while its texture still loads gets the texture")
{
    ScratchDir tmp("material_wait");
    // Large enough that the texture's decode is still running when the
    // material's finalizer is first queued.
    writeTga(tmp.dir / "src/textures/albedo.tga", 512, 512);
    writeText(tmp.dir / "src/materials/wall.mat",
              "name = WallMat\nbase_color_texture = ../textures/albedo.tga\n");
    REQUIRE(cookSources(tmp.dir / "src", tmp.dir / "cache"));

    JobSystem jobs(2);
    auto device = rhi::createMockDevice();
    assets::AssetSystem sys(*device, &jobs);
    REQUIRE(sys.setCookCacheRoot(tmp.dir / "cache"));

    const assets::MaterialHandle material = sys.requestMaterialAsync("materials/wall.mat");
    REQUIRE(material.valid());
    // Drain as soon as anything is queued, the way a frame would. Before the
    // fix, the material re-queued itself once, ran again in this same drain,
    // and completed with a null texture that nothing filled in later.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (sys.pendingGpuFinalizationCount() == 0u && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::yield();
    }
    sys.processMainThreadQueue(0);
    sys.waitForAllAsyncLoads();

    REQUIRE(material.isReady());
    const auto loaded = material.get();
    REQUIRE(loaded != nullptr);
    CHECK(loaded->baseColorTexture != nullptr);
}

// --- Scene binding and extraction -------------------------------------------------

TEST_CASE("clearing a mesh reference removes the renderable the binder added")
{
    ScratchDir tmp("binder_unbind");
    writeText(tmp.dir / "src/meshes/crate.obj", kCubeObj);
    REQUIRE(cookSources(tmp.dir / "src", tmp.dir / "cache"));
    const assets::AssetGuid mesh = cookedGuid(tmp.dir / "cache", "meshes/crate.obj");
    REQUIRE(mesh.valid());

    JobSystem jobs(2);
    auto device = rhi::createMockDevice();
    assets::AssetSystem sys(*device, &jobs);
    REQUIRE(sys.setCookCacheRoot(tmp.dir / "cache"));
    scene::ComponentRegistry registry;
    scene::registerBuiltinComponents(registry);
    render::SceneAssetBinder binder(sys, registry);

    ECSManager ecs;
    Scene scene(ecs);
    const Entity crate = scene.createEntity("crate");
    MeshRendererComponent renderer;
    renderer.mesh = mesh;
    ecs.addComponent<MeshRendererComponent>(crate, renderer);

    binder.update(scene);
    sys.waitForAllAsyncLoads();
    binder.update(scene);
    REQUIRE(ecs.hasComponent<render::RenderableComponent>(crate));

    // Cleared in the inspector: the old mesh must not stay on screen.
    ecs.tryGetComponent<MeshRendererComponent>(crate)->mesh = assets::AssetGuid{};
    binder.update(scene);
    CHECK(!ecs.hasComponent<render::RenderableComponent>(crate));
}

TEST_CASE("a directional light under a rotated parent points where the parent turns it")
{
    ECSManager ecs;
    Scene scene(ecs);
    const Entity rig = scene.createEntity("rig");
    scene.transform(rig)->setRotation(
        glm::angleAxis(glm::half_pi<float>(), glm::vec3(0.0f, 1.0f, 0.0f)));
    const Entity lamp = scene.createEntity("lamp");
    REQUIRE(scene.setParent(lamp, rig));
    LightComponent sun;
    sun.type = LightType::Directional;
    sun.intensity = 2.0f;
    ecs.addComponent<LightComponent>(lamp, sun);
    scene.updateTransforms();

    render::RenderWorldExtractor extractor;
    render::RenderWorld world;
    extractor.extract(scene, world);
    REQUIRE(world.sunLight.active);
    // The lamp's forward axis (-Z) turned 90 degrees about +Y points along -X.
    const glm::vec3 dir = world.sunLight.direction;
    CHECK(std::abs(dir.x + 1.0f) < 1e-4f);
    CHECK(std::abs(dir.y) < 1e-4f);
    CHECK(std::abs(dir.z) < 1e-4f);
}

TEST_CASE("a glTF instantiated with an offset and scale hangs its nodes under a group root")
{
    render::GltfSceneAsset asset;
    render::GltfNodeTemplate root;
    root.name = "Root";
    root.translation = glm::dvec3(2.0, 3.0, -4.0);
    render::GltfNodeTemplate child;
    child.name = "Child";
    child.parentIndex = 0;
    child.translation = glm::dvec3(0.0, 1.0, 0.0);
    asset.nodes = {root, child};

    ECSManager ecs;
    Scene scene(ecs);
    const std::vector<Entity> entities =
        asset.instantiateInto(scene, WorldPosition(10.0, 0.0, 0.0), 2.0f);
    REQUIRE(entities.size() == 3u);
    // The group root first, then the nodes in order, each under its parent.
    const std::vector<EntityIndex> rootChain = scene.ancestors(entities[1]);
    const std::vector<EntityIndex> childChain = scene.ancestors(entities[2]);
    CHECK(rootChain.size() == 1u && rootChain.front() == entities[0].index());
    CHECK(childChain.size() == 2u && childChain.front() == entities[1].index());
    // Child world = offset + scale * (root + child) = (10,0,0) + 2 * (2,4,-4).
    const glm::dvec3 world = scene.worldPosition(entities[2]);
    CHECK(glm::length(world - glm::dvec3(14.0, 8.0, -8.0)) < 1e-5);
}

// --- Renderer (mock device) -----------------------------------------------------------

TEST_CASE("the masked depth prepass and shadow pass include the material's alpha factor")
{
    // 0.3125 is exact in binary and set by nothing else, so each occurrence
    // is a pass handing the alpha factor to its alpha test.
    const auto factorUses = [](bool shadows) {
        rhi::MockDeviceState state;
        auto device = rhi::createMockDevice(&state);
        JobSystem jobs(2);
        render::SceneRenderer renderer(*device, jobs,
                                       smallRendererConfig(render::AntiAliasingMode::None));
        MaskedScene masked(*device, 0.3125f, shadows);
        render::RenderWorldExtractor extractor;
        render::RenderWorld world;
        extractor.extract(masked.scene, world);
        renderer.renderFrame(world);
        return std::count(state.uniformFloats.begin(), state.uniformFloats.end(), 0.3125f);
    };
    // Without shadows only the depth prepass draws the masked cube.
    const auto prepassOnly = factorUses(false);
    CHECK(prepassOnly >= 1);
    // With a shadow-casting sun, the shadow cascades use it too.
    CHECK(factorUses(true) > prepassOnly);
}

TEST_CASE("TAA reprojects with the camera's movement since the previous frame")
{
    rhi::MockDeviceState state;
    auto device = rhi::createMockDevice(&state);
    JobSystem jobs(2);
    render::SceneRenderer renderer(*device, jobs,
                                   smallRendererConfig(render::AntiAliasingMode::TAA));
    MaskedScene masked(*device, 1.0f);
    render::RenderWorldExtractor extractor;

    render::RenderWorld first;
    extractor.extract(masked.scene, first);
    renderer.renderFrame(first);

    // Translate the camera without turning it: the camera-relative view matrix
    // is unchanged, so only the origin moves.
    masked.scene.camera().setPosition(glm::dvec3(2.0, 1.0, 4.0));
    masked.scene.camera().setTarget(glm::dvec3(2.0, 0.0, 0.0));
    render::RenderWorld second;
    extractor.extract(masked.scene, second);
    REQUIRE(matricesNear(first.camera.view, second.camera.view));
    state.uniformMat4s.clear();
    renderer.renderFrame(second);

    const glm::mat4 previous = first.camera.unjitteredProj * first.camera.view;
    const glm::vec3 moved(second.camera.worldPosition - first.camera.worldPosition);
    const glm::mat4 expected = previous * glm::translate(glm::mat4(1.0f), moved);
    REQUIRE(!matricesNear(expected, previous)); // the camera really moved
    const bool reprojected =
        std::any_of(state.uniformMat4s.begin(), state.uniformMat4s.end(),
                    [&expected](const glm::mat4& m) { return matricesNear(m, expected); });
    CHECK(reprojected);
}
