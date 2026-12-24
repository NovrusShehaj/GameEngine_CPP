// tests/m3_cpu_renderer_tests.cpp
// M3-01..M3-08 CPU & MockDevice unit suite (no display or GPU context required):
//  - Include-graph check: zero OpenGL / glad headers outside `engine/src/rhi/gl46/`
//  - ShaderSystem `#include` expansion, cycle/escape rejection, permutations, hot reload
//  - FrameGraph dead-pass culling & transient texture lifetime pooling/aliasing
//  - MeshBuilder MikkTSpace orthonormal tangents & LOD simplification
//  - KtxLoader BC7 Mode-6 / BC5 UNORM encoding & Basis Universal KTX2 transcoding
//  - GltfImporter glTF 2.0 hierarchy, mesh, PBR material, and punctual light import
//  - ShadowRenderer texel-snapped directional CSM cascade stability
//  - JobSystem parallel-for & RenderWorld double-precision camera-relative extraction
#include "core/Scene.h"
#include "core/asset_path.h"
#include "core/job_system.h"
#include "importers/gltf_importer.h"
#include "importers/image_import.h"
#include "render/frame_graph.h"
#include "render/mesh.h"
#include "render/render_world.h"
#include "render/shader_system.h"
#include "render/shadow_renderer.h"
#include "rhi/rhi_device.h"
#include "testing_framework.h"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <regex>
#include <string>
#include <thread>
#include <vector>

using namespace ge;

namespace
{

struct ScratchAssetDir {
    std::filesystem::path dir;
    explicit ScratchAssetDir(const std::string& suffix)
    {
        dir = std::filesystem::temp_directory_path() / ("ge_m3_cpu_" + suffix);
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        std::filesystem::create_directories(dir, ec);
        AssetRoot::set(dir);
    }
    ~ScratchAssetDir()
    {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        AssetRoot::set({});
    }
    ScratchAssetDir(const ScratchAssetDir&) = delete;
    ScratchAssetDir& operator=(const ScratchAssetDir&) = delete;
    ScratchAssetDir(ScratchAssetDir&&) = delete;
    ScratchAssetDir& operator=(ScratchAssetDir&&) = delete;
};

void writeTextFile(const std::filesystem::path& p, const std::string& content)
{
    std::error_code ec;
    std::filesystem::create_directories(p.parent_path(), ec);
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(content.data(), static_cast<std::streamsize>(content.size()));
}

} // namespace

TEST_CASE("no source or header outside rhi/gl46 includes OpenGL or glad headers (M3-01, D-03)")
{
#ifdef GE_SOURCE_ROOT_DIR
    const std::filesystem::path root(GE_SOURCE_ROOT_DIR);
    const std::regex forbiddenGlInclude(
        R"(^\s*#\s*include\s*[<"](GL/|GLES|OpenGL/|glad/glad\.h|glad\.h|KHR/khrplatform\.h))");

    std::size_t scannedFiles = 0;
    std::size_t violations = 0;

    for (const char* sub : {"engine/include", "engine/src", "games", "tests"}) {
        const std::filesystem::path subPath = root / sub;
        if (!std::filesystem::exists(subPath)) {
            continue;
        }
        for (const auto& entry : std::filesystem::recursive_directory_iterator(subPath)) {
            if (!entry.is_regular_file()) {
                continue;
            }
            const std::filesystem::path p = entry.path();
            const std::string ext = p.extension().string();
            if (ext != ".h" && ext != ".hpp" && ext != ".inl" && ext != ".cpp" && ext != ".c") {
                continue;
            }
            const std::string generic = p.generic_string();
            if (generic.find("engine/src/rhi/gl46/") != std::string::npos) {
                continue; // rhi/gl46 is the sole permitted backend boundary
            }

            ++scannedFiles;
            std::ifstream in(p);
            std::string line;
            while (std::getline(in, line)) {
                if (std::regex_search(line, forbiddenGlInclude)) {
                    std::fprintf(stderr, "Forbidden GL include in %s: %s\n", generic.c_str(),
                                 line.c_str());
                    ++violations;
                }
            }
        }
    }

    CHECK(scannedFiles >= 30);
    CHECK(violations == 0);
#endif
}

TEST_CASE("ShaderSystem expands #include, injects permutations, reflects, and hot-reloads (M3-02)")
{
    ScratchAssetDir scratch("shaders");
    auto device = rhi::createMockDevice();
    render::ShaderSystem shaders(*device);

    writeTextFile(scratch.dir / "shaders/common/math.glsl",
                  "float applyGain(float x) { return x * float(GAIN_FACTOR); }\n");
    writeTextFile(scratch.dir / "shaders/test.vert",
                  "#version 460 core\n"
                  "#include \"common/math.glsl\"\n"
                  "layout(std140, binding = 0) uniform FrameBlock { mat4 uVP; };\n"
                  "uniform float uScale;\n"
                  "void main() { gl_Position = uVP * vec4(applyGain(uScale)); }\n");
    writeTextFile(scratch.dir / "shaders/test.frag", "#version 460 core\n"
                                                     "uniform vec4 uColor;\n"
                                                     "out vec4 FragColor;\n"
                                                     "void main() { FragColor = uColor; }\n");

    render::ShaderPermutationSet permA;
    permA.setInt("GAIN_FACTOR", 2);
    render::ShaderPermutationSet permB;
    permB.setInt("GAIN_FACTOR", 4);

    auto varA = shaders.loadGraphics("shaders/test.vert", "shaders/test.frag", permA);
    auto varB = shaders.loadGraphics("shaders/test.vert", "shaders/test.frag", permB);
    CHECK(varA != nullptr);
    CHECK(varB != nullptr);
    CHECK(varA != varB);
    CHECK(shaders.cachedVariantCount() == 2);

    // Cached reflection (zero string queries needed at draw time)
    CHECK(varA->uniformLocation("uScale") >= 0);
    CHECK(varA->uniformLocation("uColor") >= 0);
    CHECK(varA->uniformBlock("FrameBlock") != nullptr);
    CHECK(varA->reloadRevision() == 1);

    // Cyclic #include must throw deterministically
    writeTextFile(scratch.dir / "shaders/cycle_a.glsl", "#include \"cycle_b.glsl\"\n");
    writeTextFile(scratch.dir / "shaders/cycle_b.glsl", "#include \"cycle_a.glsl\"\n");
    bool cycleThrew = false;
    try {
        (void)render::ShaderPreprocessor::preprocessAsset("shaders/cycle_a.glsl");
    } catch (const std::runtime_error&) {
        cycleThrew = true;
    }
    CHECK(cycleThrew);

    // Traversal in #include must be rejected
    bool escapeThrew = false;
    try {
        (void)render::ShaderPreprocessor::preprocessSource("#include \"../../etc/passwd\"\n",
                                                           "shaders/test.vert");
    } catch (const std::runtime_error&) {
        escapeThrew = true;
    }
    CHECK(escapeThrew);

    // Hot reload: modifying an #included header triggers in-place recompilation!
    const auto oldTime = std::filesystem::last_write_time(scratch.dir / "shaders/common/math.glsl");
    writeTextFile(scratch.dir / "shaders/common/math.glsl",
                  "float applyGain(float x) { return x * float(GAIN_FACTOR) + 1.0; }\n");
    std::filesystem::last_write_time(scratch.dir / "shaders/common/math.glsl",
                                     oldTime + std::chrono::seconds(5));

    const std::size_t reloaded = shaders.reloadModified();
    CHECK(reloaded == 2);
    CHECK(varA->reloadRevision() == 2);
    CHECK(varB->reloadRevision() == 2);
}

TEST_CASE("FrameGraph culls dead passes and aliases transient textures across lifetimes (M3-04)")
{
    rhi::MockDeviceState mockState{};
    auto device = rhi::createMockDevice(&mockState);
    render::TransientResourcePool pool(*device);
    render::FrameGraph graph(*device, pool);

    rhi::TextureDesc desc;
    desc.width = 512;
    desc.height = 512;
    desc.format = rhi::TextureFormat::RGBA16F;
    desc.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled;

    bool deadPassRan = false;
    std::uint32_t texHandlePass1 = 0;
    std::uint32_t texHandlePass3 = 0;

    render::FrameGraphResourceHandle t1{};
    graph.addPass(
        "Pass1_ProduceA",
        [&](render::FrameGraphBuilder& b) { t1 = b.createTexture("TransientA", desc); },
        [&](const render::FrameGraphResources& res, rhi::ICommandList&) {
            texHandlePass1 = res.getTexture(t1)->nativeHandle();
        });

    render::FrameGraphResourceHandle tDead{};
    graph.addPass(
        "DeadPass_Unused",
        [&](render::FrameGraphBuilder& b) { tDead = b.createTexture("DeadTex", desc); },
        [&](const render::FrameGraphResources&, rhi::ICommandList&) { deadPassRan = true; });

    render::FrameGraphResourceHandle t2{};
    graph.addPass(
        "Pass2_ConsumeA_ProduceB",
        [&](render::FrameGraphBuilder& b) {
            b.read(t1); // t1 dies at the end of Pass2!
            rhi::TextureDesc diffDesc = desc;
            diffDesc.format = rhi::TextureFormat::RGBA8_UNORM;
            t2 = b.createTexture("TransientB", diffDesc);
        },
        [&](const render::FrameGraphResources&, rhi::ICommandList&) {});

    render::FrameGraphResourceHandle t3{};
    graph.addPass(
        "Pass3_ReuseDescriptorOfA",
        [&](render::FrameGraphBuilder& b) {
            b.read(t2);
            // Same `desc` as `t1`, whose lifetime ended at Pass2 -> MUST alias t1's texture!
            t3 = b.createTexture("TransientC_Aliased", desc);
            b.setSideEffect(true);
        },
        [&](const render::FrameGraphResources& res, rhi::ICommandList&) {
            texHandlePass3 = res.getTexture(t3)->nativeHandle();
        });

    graph.compile();
    CHECK(graph.compiledPassCount() == 3); // DeadPass culled!

    graph.execute(device->immediateCommandList());
    CHECK(!deadPassRan);
    CHECK(texHandlePass1 != 0);
    CHECK(texHandlePass1 == texHandlePass3); // Transient resource memory aliased!
    CHECK(pool.totalAllocatedTextures() == 2);
    CHECK(graph.passTimings().size() == 4);
    CHECK(graph.passTimings()[1].culled);
}

TEST_CASE("MeshBuilder computes orthonormal MikkTSpace tangents and LOD chains (M3-03, M3-08)")
{
    auto device = rhi::createMockDevice();
    auto sphere = render::MeshBuilder::createSphere(*device, 1.0f, 32, 16, true);
    CHECK(sphere->lodCount() == 3);
    CHECK(sphere->lod(0).indexCount > sphere->lod(1).indexCount);
    CHECK(sphere->lod(1).indexCount > sphere->lod(2).indexCount);

    // Distance-based LOD selection transitions cleanly from LOD0 -> LOD1 -> LOD2
    const float baseR = sphere->boundingRadius();
    CHECK(sphere->selectLod(10.0f, baseR) == 0u);
    CHECK(sphere->selectLod(80.0f, baseR) == 1u);
    CHECK(sphere->selectLod(180.0f, baseR) == 2u);

    std::vector<render::Vertex> verts = {
        {{-1.0f, 0.0f, -1.0f}, {0.0f, 1.0f, 0.0f}, {}, {0.0f, 0.0f}},
        {{1.0f, 0.0f, -1.0f}, {0.0f, 1.0f, 0.0f}, {}, {1.0f, 0.0f}},
        {{1.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f}, {}, {1.0f, 1.0f}},
        {{-1.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f}, {}, {0.0f, 1.0f}},
    };
    const std::vector<std::uint32_t> indices = {0, 2, 1, 0, 3, 2};
    render::MeshBuilder::computeMikkTSpaceTangents(verts, indices);
    for (const auto& v : verts) {
        const glm::vec3 t(v.tangent);
        CHECK(std::abs(glm::length(t) - 1.0f) < 1e-4f);
        CHECK(std::abs(glm::dot(t, v.normal)) < 1e-4f);
        CHECK(std::abs(std::abs(v.tangent.w) - 1.0f) < 1e-4f);
    }
}

TEST_CASE("KTX2 Basis Universal transcoder decodes UASTC to BC7 sRGB and BC5 normal maps (M3-03)")
{
    auto device = rhi::createMockDevice();
    std::vector<std::uint8_t> rgba(std::size_t(16) * 16u * 4u, 0u);
    for (std::size_t i = 0; i < std::size_t(16) * 16u; ++i) {
        rgba[i * 4 + 0] = 200;
        rgba[i * 4 + 1] = 128;
        rgba[i * 4 + 2] = 255;
        rgba[i * 4 + 3] = 255;
    }

    const auto ktxSrgb = render::buildTestUastcKtx2(rgba.data(), 16, 16, true);
    std::string err;
    auto bc7Tex =
        render::loadKtx2FromMemory(*device, ktxSrgb.data(), ktxSrgb.size(),
                                   render::TextureColorSpace::SrgbColor, "TestBC7Srgb", &err);
    CHECK(bc7Tex != nullptr);
    if (bc7Tex != nullptr) {
        CHECK(bc7Tex->format() == rhi::TextureFormat::BC7_SRGB);
        CHECK(bc7Tex->desc().mipLevels == 5);
    }

    const auto ktxNorm = render::buildTestUastcKtx2(rgba.data(), 16, 16, false);
    auto bc5Tex =
        render::loadKtx2FromMemory(*device, ktxNorm.data(), ktxNorm.size(),
                                   render::TextureColorSpace::LinearNormalMap, "TestBC5Norm", &err);
    CHECK(bc5Tex != nullptr);
    if (bc5Tex != nullptr) {
        CHECK(bc5Tex->format() == rhi::TextureFormat::BC5_UNORM);
        CHECK(bc5Tex->desc().mipLevels == 5);
    }
}

TEST_CASE("GltfImporter loads glTF 2.0 meshes, PBR materials, hierarchy, and lights (M3-03)")
{
    ScratchAssetDir scratch("gltf");
    auto device = rhi::createMockDevice();

    // Minimal valid glTF 2.0 with embedded base64 triangle buffer, PBR material,
    // parent->child node hierarchy, and KHR_lights_punctual point light.
    // 3 vec3 positions (36 bytes): (0,0,0), (1,0,0), (0,1,0) -> base64:
    // AAAAAAAAAAAAAAAAAAAAPwAAAAAAAAAAAAAAAAAAgD8AAAAA
    const char* gltfJson = R"({
  "asset": { "version": "2.0" },
  "extensionsUsed": [ "KHR_lights_punctual" ],
  "extensions": {
    "KHR_lights_punctual": {
      "lights": [
        { "name": "Lamp", "type": "point", "color": [1.0, 0.8, 0.6], "intensity": 12.0, "range": 18.0 }
      ]
    }
  },
  "buffers": [
    {
      "byteLength": 36,
      "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAAAAPwAAAAAAAAAAAAAAAAAAgD8AAAAA"
    }
  ],
  "bufferViews": [
    { "buffer": 0, "byteOffset": 0, "byteLength": 36 }
  ],
  "accessors": [
    {
      "bufferView": 0,
      "componentType": 5126,
      "count": 3,
      "type": "VEC3",
      "min": [0.0, 0.0, 0.0],
      "max": [1.0, 1.0, 0.0]
    }
  ],
  "materials": [
    {
      "name": "GoldPBR",
      "pbrMetallicRoughness": {
        "baseColorFactor": [1.0, 0.78, 0.34, 1.0],
        "metallicFactor": 1.0,
        "roughnessFactor": 0.2
      }
    }
  ],
  "meshes": [
    {
      "name": "TriMesh",
      "primitives": [
        { "attributes": { "POSITION": 0 }, "material": 0 }
      ]
    }
  ],
  "nodes": [
    { "name": "RootNode", "translation": [2.0, 3.0, -4.0], "children": [1] },
    { "name": "ChildMeshAndLight", "translation": [0.0, 1.0, 0.0], "mesh": 0,
      "extensions": { "KHR_lights_punctual": { "light": 0 } } }
  ],
  "scenes": [ { "nodes": [0] } ],
  "scene": 0
})";

    writeTextFile(scratch.dir / "models/unit.gltf", gltfJson);

    std::string err;
    auto asset = render::GltfImporter::loadFromAsset(*device, "models/unit.gltf", {}, &err);
    CHECK(asset != nullptr);
    if (!asset) {
        std::fprintf(stderr, "glTF import error: %s\n", err.c_str());
        return;
    }

    CHECK(asset->meshes.size() == 1);
    CHECK(asset->materials.size() == 1);
    CHECK(std::abs(asset->materials[0]->metallicFactor - 1.0f) < 1e-5f);
    CHECK(std::abs(asset->materials[0]->roughnessFactor - 0.2f) < 1e-5f);
    CHECK(asset->lights.size() == 1);
    CHECK(asset->lights[0].type == render::LightType::Point);

    ECSManager ecs;
    Scene scene(ecs);
    const auto entities = asset->instantiateInto(scene);
    CHECK(entities.size() == 2);
    // Child world Y = Root(3.0) + Child(1.0) = 4.0
    CHECK(std::abs(scene.worldPosition(entities[1]).y - 4.0) < 1e-5);
}

TEST_CASE("directional CSM cascades snap to world texel increments without shimmer (M3-06)")
{
    auto device = rhi::createMockDevice();
    render::ShaderSystem shaders(*device);
    render::ShadowConfig scfg;
    scfg.csmResolution = 1024;
    scfg.maxShadowDistance = 80.0f;
    render::ShadowRenderer shadows(*device, shaders, scfg);

    Camera cam;
    cam.setPosition(glm::dvec3(10.0, 5.0, 20.0));
    cam.setTarget(glm::dvec3(10.0, 5.0, 0.0));
    const glm::vec3 sunDir = glm::normalize(glm::vec3(-0.35f, -0.85f, -0.4f));

    // Fixed world test point projected into cascade 0 UV space before & after
    // sub-texel camera translation: world-anchored texel coordinates must match
    // modulo integer texel shifts!
    const glm::dvec3 fixedWorldPoint(10.25, 0.0, 12.5);

    const auto c0 =
        shadows.computeDirectionalCascades(cam.position(), cam.viewMatrix(), cam.fovRadians,
                                           cam.aspectRatio, cam.nearPlane, cam.farPlane, sunDir);
    const glm::vec3 relA = cam.relativeToCamera(fixedWorldPoint);
    const glm::vec4 uvA = c0[0].shadowUvMatrix * glm::vec4(relA, 1.0f);

    // Pan camera by an arbitrary sub-texel fraction without rotating
    cam.setPosition(glm::dvec3(10.0037, 5.0019, 20.0041));
    cam.setTarget(glm::dvec3(10.0037, 5.0019, 0.0041));
    const auto c1 =
        shadows.computeDirectionalCascades(cam.position(), cam.viewMatrix(), cam.fovRadians,
                                           cam.aspectRatio, cam.nearPlane, cam.farPlane, sunDir);
    const glm::vec3 relB = cam.relativeToCamera(fixedWorldPoint);
    const glm::vec4 uvB = c1[0].shadowUvMatrix * glm::vec4(relB, 1.0f);

    const float texelX_A = uvA.x * 1024.0f;
    const float texelX_B = uvB.x * 1024.0f;
    const float fracDiffX =
        std::abs((texelX_A - std::floor(texelX_A)) - (texelX_B - std::floor(texelX_B)));
    const float wrappedDiffX = std::min(fracDiffX, 1.0f - fracDiffX);
    CHECK(wrappedDiffX < 1e-2f);
}

TEST_CASE("JobSystem parallelFor and RenderWorld extraction isolate simulation state (M3-08, D-13)")
{
    JobSystem jobs(4);
    std::vector<std::uint64_t> squares(10000, 0);
    jobs.parallelFor(squares.size(), 64, [&](std::size_t begin, std::size_t end) {
        for (std::size_t i = begin; i < end; ++i) {
            squares[i] = i * i;
        }
    });
    CHECK(squares[0] == 0);
    CHECK(squares[9999] == 9999ull * 9999ull);

    auto device = rhi::createMockDevice();
    auto mesh = render::MeshBuilder::createCube(*device, 0.5f, false);

    ECSManager ecs;
    Scene scene(ecs);
    // Place camera and entity 250 km from origin to exercise D-13 double precision!
    scene.camera().setPosition(glm::dvec3(250000.0, 10.0, -180000.0));
    scene.camera().setTarget(glm::dvec3(250000.0, 10.0, -180010.0));

    const Entity ent = scene.createEntity("FarCube");
    scene.transform(ent)->setPosition(glm::dvec3(250001.25, 10.5, -180004.75));
    ecs.addComponent<render::RenderableComponent>(
        ent, render::RenderableComponent{mesh, {}, true, true});

    render::RenderWorldExtractor extractor;
    render::RenderWorld rw;
    extractor.extract(scene, rw);
    CHECK(rw.objects.size() == 1);
    CHECK(std::abs(rw.objects[0].cameraRelativeModel[3][0] - 1.25f) < 1e-5f);
    CHECK(std::abs(rw.objects[0].cameraRelativeModel[3][1] - 0.5f) < 1e-5f);
    CHECK(std::abs(rw.objects[0].cameraRelativeModel[3][2] - (-4.75f)) < 1e-5f);

    // Mutate scene AFTER extraction: RenderWorld snapshot must remain unchanged!
    scene.transform(ent)->setPosition(glm::dvec3(0.0, -999.0, 0.0));
    scene.updateTransforms();
    CHECK(std::abs(rw.objects[0].cameraRelativeModel[3][1] - 0.5f) < 1e-5f);
}
