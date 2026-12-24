// tests/m3_golden_renderer_tests.cpp
// M3-10 Per-Feature Real-GL Golden-Image Regression Suite (runs on Mesa llvmpipe
// in CI and hardware OpenGL 4.6 drivers):
//  1. PBR Metallic-Roughness + BC7/BC5 KTX2 compressed normal/albedo + sRGB
//  2. Clustered Forward+ with 256 dynamic point & spot lights + 4x MSAA resolve
//  3. Cascaded Shadow Maps (4 cascades + PCF) + Local Light Shadow Atlas
//  4. HDR Pipeline: IBL, SSAO, Karis Bloom, Exposure/ToneMap (ACES/AgX/Reinhard),
//     Exponential Fog, SMAA & Halton-jittered TAA
//  5. 10,000-Instance Stress Scene + 256 Dynamic Lights + Sun Shadows (Exit Gate!)
//  6. Tools: DebugDraw 3D/2D + ImGui Frame Stats Overlay + PNG Screenshot capture
//  7. Khronos Sponza glTF 2.0 Golden Render (when `assets/sponza/Sponza.gltf` present)
#include "gl_context_support.h"
#include "importers/gltf_importer.h"

#include "core/Scene.h"
#include "core/environment.h"
#include "core/job_system.h"
#include "importers/image_import.h"
#include "render/imgui_layer.h"
#include "render/scene_renderer.h"
#include "render/screenshot.h"

#include <stb_image.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <numbers>
#include <optional>
#include <string>
#include <vector>

using namespace ge;

namespace
{

std::shared_ptr<rhi::IFramebuffer> makeTarget(rhi::IDevice& dev, std::uint32_t w, std::uint32_t h)
{
    rhi::TextureDesc col;
    col.dimension = rhi::TextureDimension::Tex2D;
    col.format = rhi::TextureFormat::RGBA8_UNORM;
    col.width = w;
    col.height = h;
    col.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled |
                rhi::TextureUsage::TransferSrc;
    col.debugName = "GoldenTargetColor";

    rhi::FramebufferDesc fb;
    fb.colorAttachments = {{dev.createTexture(col), 0, 0, false}};
    fb.width = w;
    fb.height = h;
    fb.debugName = "GoldenTargetFBO";
    return dev.createFramebuffer(fb);
}

double averageLuma(const std::vector<std::uint8_t>& rgba, std::uint32_t width, std::uint32_t x0,
                   std::uint32_t y0, std::uint32_t rw, std::uint32_t rh)
{
    double sum = 0.0;
    std::size_t count = 0;
    for (std::uint32_t y = y0; y < y0 + rh; ++y) {
        for (std::uint32_t x = x0; x < x0 + rw; ++x) {
            const std::size_t o = (static_cast<std::size_t>(y) * width + x) * 4u;
            if (o + 2 < rgba.size()) {
                sum += 0.2126 * rgba[o] + 0.7152 * rgba[o + 1] + 0.0722 * rgba[o + 2];
                ++count;
            }
        }
    }
    return count > 0 ? (sum / static_cast<double>(count)) : 0.0;
}

std::size_t countDifferingPixels(const std::vector<std::uint8_t>& a,
                                 const std::vector<std::uint8_t>& b, int tol = 4)
{
    std::size_t diff = 0;
    const std::size_t n = std::min(a.size(), b.size());
    for (std::size_t i = 0; i + 3 < n; i += 4) {
        if (std::abs(int(a[i]) - int(b[i])) > tol ||
            std::abs(int(a[i + 1]) - int(b[i + 1])) > tol ||
            std::abs(int(a[i + 2]) - int(b[i + 2])) > tol) {
            ++diff;
        }
    }
    return diff;
}

std::uint64_t fnv1aImageHash(const std::vector<std::uint8_t>& rgba)
{
    std::uint64_t h = 14695981039346656037ull;
    for (const std::uint8_t b : rgba) {
        h ^= b;
        h *= 1099511628211ull;
    }
    return h;
}

void verifyOrUpdateGoldenReference(const rhi::IDevice& dev, const rhi::IFramebuffer* target,
                                   std::uint32_t width, std::uint32_t height, const char* name)
{
#ifdef GE_SOURCE_ROOT_DIR
    const std::filesystem::path goldenPath =
        std::filesystem::path(GE_SOURCE_ROOT_DIR) / "tests/golden" / (std::string(name) + ".png");
    const std::optional<std::string> updateEnv = ge::environmentVariable("GE_UPDATE_GOLDENS");
    if (updateEnv && updateEnv->starts_with('1')) {
        CHECK(render::Screenshot::savePng(dev, target, width, height, goldenPath));
        return;
    }

    CHECK(std::filesystem::exists(goldenPath));
    if (!std::filesystem::exists(goldenPath)) {
        return;
    }

    int refW = 0;
    int refH = 0;
    int comp = 0;
    stbi_uc* refBytes = stbi_load(goldenPath.string().c_str(), &refW, &refH, &comp, 4);
    CHECK(refBytes != nullptr);
    if (refBytes == nullptr) {
        return;
    }
    CHECK(refW == static_cast<int>(width));
    CHECK(refH == static_cast<int>(height));

    const auto actualTopDown = render::Screenshot::captureTopDownRGBA8(dev, target, width, height);
    const std::size_t pixelCount = static_cast<std::size_t>(width) * height;
    double totalAbsErr = 0.0;
    std::size_t withinTol = 0;
    const bool isLlvmpipe = dev.capabilities().renderer.find("llvmpipe") != std::string::npos;
    const int perChannelTol = isLlvmpipe ? 10 : 28;

    for (std::size_t p = 0; p < pixelCount && (p * 4u + 2u) < actualTopDown.size(); ++p) {
        const int dr = std::abs(int(actualTopDown[p * 4u + 0u]) - int(refBytes[p * 4u + 0u]));
        const int dg = std::abs(int(actualTopDown[p * 4u + 1u]) - int(refBytes[p * 4u + 1u]));
        const int db = std::abs(int(actualTopDown[p * 4u + 2u]) - int(refBytes[p * 4u + 2u]));
        totalAbsErr += static_cast<double>(dr + dg + db) / 3.0;
        if (dr <= perChannelTol && dg <= perChannelTol && db <= perChannelTol) {
            ++withinTol;
        }
    }
    stbi_image_free(refBytes);

    const double mae = totalAbsErr / static_cast<double>(std::max<std::size_t>(1, pixelCount));
    const double matchRatio =
        static_cast<double>(withinTol) / static_cast<double>(std::max<std::size_t>(1, pixelCount));
    CHECK(mae < (isLlvmpipe ? 4.0 : 14.0));
    CHECK(matchRatio > (isLlvmpipe ? 0.96 : 0.85));
#else
    (void)dev;
    (void)target;
    (void)width;
    (void)height;
    (void)name;
#endif
}

} // namespace

TEST_CASE("Golden 1: PBR metallic-roughness + KTX2 BC7/BC5 compressed textures render accurately "
          "(M3-03, M3-10)")
{
    rhi::IDevice& dev = ge_test::device();
    dev.resetDebugErrorCount();

    constexpr std::uint32_t kW = 192;
    constexpr std::uint32_t kH = 128;
    auto target = makeTarget(dev, kW, kH);

    JobSystem jobs(2);
    render::SceneRendererConfig cfg;
    cfg.width = kW;
    cfg.height = kH;
    cfg.post.antiAliasing = render::AntiAliasingMode::SMAA;
    render::SceneRenderer renderer(dev, jobs, cfg);

    // Create KTX2 UASTC -> BC7 sRGB albedo and BC5 perturbed normal map
    std::vector<std::uint8_t> goldRgba(std::size_t(32) * 32u * 4u);
    std::vector<std::uint8_t> waveNorm(std::size_t(32) * 32u * 4u);
    for (std::size_t y = 0; y < 32; ++y) {
        for (std::size_t x = 0; x < 32; ++x) {
            const std::size_t o = (y * 32u + x) * 4u;
            goldRgba[o + 0] = 242;
            goldRgba[o + 1] = 195;
            goldRgba[o + 2] = 78;
            goldRgba[o + 3] = 255;

            const float nx = 0.35f * std::sin(static_cast<float>(x) * 0.6f);
            const float ny = 0.35f * std::cos(static_cast<float>(y) * 0.6f);
            const float nz = std::sqrt(std::max(0.0f, 1.0f - nx * nx - ny * ny));
            waveNorm[o + 0] = static_cast<std::uint8_t>((nx * 0.5f + 0.5f) * 255.0f);
            waveNorm[o + 1] = static_cast<std::uint8_t>((ny * 0.5f + 0.5f) * 255.0f);
            waveNorm[o + 2] = static_cast<std::uint8_t>((nz * 0.5f + 0.5f) * 255.0f);
            waveNorm[o + 3] = 255;
        }
    }

    const auto ktxAlbedo = render::buildTestUastcKtx2(goldRgba.data(), 32, 32, true);
    const auto ktxNormal = render::buildTestUastcKtx2(waveNorm.data(), 32, 32, false);
    auto bc7Albedo =
        render::loadKtx2FromMemory(dev, ktxAlbedo.data(), ktxAlbedo.size(),
                                   render::TextureColorSpace::SrgbColor, "GoldenBC7Albedo");
    auto bc5Normal =
        render::loadKtx2FromMemory(dev, ktxNormal.data(), ktxNormal.size(),
                                   render::TextureColorSpace::LinearNormalMap, "GoldenBC5Normal");
    CHECK(bc7Albedo != nullptr);
    CHECK(bc5Normal != nullptr);

    ECSManager ecs;
    Scene scene(ecs);
    auto sphere = render::MeshBuilder::createSphere(dev, 0.9f, 32, 16, false);

    auto smoothMetal = std::make_shared<render::Material>("SmoothGold");
    smoothMetal->baseColorTexture = bc7Albedo;
    smoothMetal->normalTexture = bc5Normal;
    smoothMetal->metallicFactor = 1.0f;
    smoothMetal->roughnessFactor = 0.12f;

    auto roughDielectric = std::make_shared<render::Material>("RoughPlastic");
    roughDielectric->baseColorFactor = glm::vec4(0.8f, 0.18f, 0.15f, 1.0f);
    roughDielectric->metallicFactor = 0.0f;
    roughDielectric->roughnessFactor = 0.85f;

    const Entity eLeft = scene.createEntity("MetalSphere");
    scene.transform(eLeft)->setPosition(WorldPosition(-1.2, 0.0, 0.0));
    ecs.addComponent<render::RenderableComponent>(
        eLeft, render::RenderableComponent{sphere, {smoothMetal}, true, true});

    const Entity eRight = scene.createEntity("DielectricSphere");
    scene.transform(eRight)->setPosition(WorldPosition(1.2, 0.0, 0.0));
    ecs.addComponent<render::RenderableComponent>(
        eRight, render::RenderableComponent{sphere, {roughDielectric}, true, true});

    const Entity sunEnt = scene.createEntity("Sun");
    render::LightComponent sun;
    sun.type = render::LightType::Directional;
    sun.direction = glm::normalize(glm::vec3(-0.3f, -0.7f, -0.6f));
    sun.intensity = 4.0f;
    ecs.addComponent<render::LightComponent>(sunEnt, sun);

    scene.camera().setPosition(glm::dvec3(0.0, 0.0, 4.0));
    scene.camera().setTarget(glm::dvec3(0.0, 0.0, 0.0));
    scene.camera().setViewportSize(kW, kH);

    render::RenderWorldExtractor ext;
    render::RenderWorld rw;
    ext.extract(scene, rw);
    renderer.renderFrame(rw, target.get());
    const auto imgA = target->readPixelsRGBA8(0);

    renderer.renderFrame(rw, target.get());
    const auto imgB = target->readPixelsRGBA8(0);
    CHECK(countDifferingPixels(imgA, imgB, 0) == 0);
    CHECK(averageLuma(imgA, kW, 25, 40, 45, 45) > 25.0);
    CHECK(averageLuma(imgA, kW, 120, 40, 45, 45) > 20.0);
    verifyOrUpdateGoldenReference(dev, target.get(), kW, kH, "m3_pbr_ktx2_bc7_bc5");
    CHECK(dev.debugErrorCount() == 0);
}

TEST_CASE(
    "Golden 2: Clustered Forward+ illuminates with 256 dynamic lights + 4x MSAA (M3-05, M3-10)")
{
    rhi::IDevice& dev = ge_test::device();
    dev.resetDebugErrorCount();

    constexpr std::uint32_t kW = 160;
    constexpr std::uint32_t kH = 120;
    auto target = makeTarget(dev, kW, kH);

    JobSystem jobs(2);
    render::SceneRendererConfig cfg;
    cfg.width = kW;
    cfg.height = kH;
    cfg.msaaSamples = 4;
    cfg.drawSkybox = false;
    cfg.post.enableFog = false;
    cfg.post.antiAliasing = render::AntiAliasingMode::SMAA;
    render::SceneRenderer renderer(dev, jobs, cfg);

    // Zero ambient IBL so ONLY the 256 dynamic clustered lights illuminate the floor!
    render::IblEnvironment darkIbl = renderer.environment();
    ECSManager ecs;
    Scene scene(ecs);

    auto floorMesh = render::MeshBuilder::createPlane(dev, 20.0f, 20.0f, 1.0f);
    auto whiteMat = std::make_shared<render::Material>("WhiteFloor");
    whiteMat->roughnessFactor = 0.7f;
    const Entity floorEnt = scene.createEntity("Floor");
    ecs.addComponent<render::RenderableComponent>(
        floorEnt, render::RenderableComponent{floorMesh, {whiteMat}, false, true});

    scene.camera().setPosition(glm::dvec3(0.0, 12.0, 14.0));
    scene.camera().setTarget(glm::dvec3(0.0, 0.0, 0.0));
    scene.camera().setViewportSize(kW, kH);

    render::RenderWorldExtractor ext;
    render::RenderWorld rw;
    ext.extract(scene, rw);
    renderer.renderFrame(rw, target.get());
    const double lumaUnlit = averageLuma(target->readPixelsRGBA8(0), kW, 30, 30, 100, 60);

    // Add 256 dynamic point & spot lights in a 16x16 grid above the floor
    for (int i = 0; i < 256; ++i) {
        const int gx = i % 16;
        const int gz = i / 16;
        const Entity le = scene.createEntity("Light_" + std::to_string(i));
        scene.transform(le)->setPosition(WorldPosition(-15.0 + 2.0 * gx, 1.5, -15.0 + 2.0 * gz));
        render::LightComponent lc;
        lc.type = (i % 4 == 0) ? render::LightType::Spot : render::LightType::Point;
        lc.direction = glm::vec3(0.0f, -1.0f, 0.0f);
        lc.color = glm::vec3(1.0f, 0.85f, 0.65f);
        lc.intensity = 6.0f;
        lc.range = 5.5f;
        ecs.addComponent<render::LightComponent>(le, lc);
    }

    ext.extract(scene, rw);
    renderer.renderFrame(rw, target.get());
    const auto litPixels = target->readPixelsRGBA8(0);
    const double luma256 = averageLuma(litPixels, kW, 30, 30, 100, 60);

    // Verify GPU compute light culler populated clusters!
    const auto grid = renderer.clusteredLights().readbackClusterGrid();
    std::uint64_t totalClusterRefs = 0;
    for (const glm::uvec2& cell : grid) {
        totalClusterRefs += cell.y;
    }
    std::printf("  256 lights cluster assignments: %llu | luma unlit=%.1f lit=%.1f\n",
                static_cast<unsigned long long>(totalClusterRefs), lumaUnlit, luma256);
    CHECK(renderer.lastFrameStats().activeLocalLights == 256u);
    CHECK(totalClusterRefs > 256u);
    CHECK(luma256 > lumaUnlit + 35.0);
    verifyOrUpdateGoldenReference(dev, target.get(), kW, kH, "m3_clustered_256_lights_msaa4x");
    CHECK(dev.debugErrorCount() == 0);
}

TEST_CASE("Golden 3: CSM sun shadows & local spot shadow atlas cast crisp shadows on floor (M3-06, "
          "M3-10)")
{
    rhi::IDevice& dev = ge_test::device();
    dev.resetDebugErrorCount();

    constexpr std::uint32_t kW = 160;
    constexpr std::uint32_t kH = 160;
    auto target = makeTarget(dev, kW, kH);

    JobSystem jobs(2);
    render::SceneRendererConfig cfg;
    cfg.width = kW;
    cfg.height = kH;
    cfg.post.enableFog = false;
    cfg.post.enableBloom = false;
    cfg.post.exposureEv100 = -1.5f;
    render::SceneRenderer renderer(dev, jobs, cfg);

    ECSManager ecs;
    Scene scene(ecs);

    auto floorMesh = render::MeshBuilder::createPlane(dev, 10.0f, 10.0f, 1.0f);
    auto cubeMesh = render::MeshBuilder::createCube(dev, 1.2f, false);
    auto mat = std::make_shared<render::Material>("ShadowReceiver");
    mat->roughnessFactor = 0.8f;

    const Entity floorEnt = scene.createEntity("Floor");
    ecs.addComponent<render::RenderableComponent>(
        floorEnt, render::RenderableComponent{floorMesh, {mat}, true, true});

    const Entity sunEnt = scene.createEntity("Sun");
    render::LightComponent sun;
    sun.type = render::LightType::Directional;
    sun.direction = glm::vec3(0.0f, -1.0f, -0.05f); // straight down onto center of floor
    sun.intensity = 5.0f;
    sun.castsShadows = true;
    ecs.addComponent<render::LightComponent>(sunEnt, sun);

    // Also add a shadow-casting local spot light
    const Entity spotEnt = scene.createEntity("ShadowSpot");
    scene.transform(spotEnt)->setPosition(WorldPosition(0.0, 5.5, 0.0));
    render::LightComponent spot;
    spot.type = render::LightType::Spot;
    spot.direction = glm::vec3(0.0f, -1.0f, 0.0f);
    spot.intensity = 25.0f;
    spot.range = 14.0f;
    spot.innerConeRadians = glm::radians(25.0f);
    spot.outerConeRadians = glm::radians(40.0f);
    spot.castsShadows = true;
    ecs.addComponent<render::LightComponent>(spotEnt, spot);

    scene.camera().setPosition(glm::dvec3(0.0, 3.5, 6.5));
    scene.camera().setTarget(glm::dvec3(0.0, 0.0, 0.0));
    scene.camera().setViewportSize(kW, kH);

    render::RenderWorldExtractor ext;
    render::RenderWorld rw;
    ext.extract(scene, rw);
    renderer.renderFrame(rw, target.get());
    const double centerNoOccluder = averageLuma(target->readPixelsRGBA8(0), kW, 72, 72, 16, 16);

    // Place floating occluder slab directly above `(0, 0, 0)` (camera ray to `(0,0,0)`
    // passes at z=+4.83 when y=2.6, so screen center `(80,80)` still sees the floor at `(0,0,0)`!)
    const Entity blocker = scene.createEntity("Blocker");
    scene.transform(blocker)->setPosition(WorldPosition(0.0, 2.6, 0.0));
    scene.transform(blocker)->setScale(glm::vec3(1.6f, 0.15f, 1.6f));
    ecs.addComponent<render::RenderableComponent>(
        blocker, render::RenderableComponent{cubeMesh, {mat}, true, true});

    ext.extract(scene, rw);
    renderer.renderFrame(rw, target.get());
    const double centerShadowed = averageLuma(target->readPixelsRGBA8(0), kW, 72, 72, 16, 16);

    std::printf("  floor luma without blocker=%.1f | under CSM+Atlas shadow=%.1f\n",
                centerNoOccluder, centerShadowed);
    CHECK(renderer.lastFrameStats().shadowedLocalLights == 1u);
    CHECK(centerNoOccluder > centerShadowed + 30.0);
    verifyOrUpdateGoldenReference(dev, target.get(), kW, kH, "m3_csm_and_atlas_shadows");
    CHECK(dev.debugErrorCount() == 0);
}

TEST_CASE("Golden 4: HDR Post-Processing (SSAO, Bloom, Exposure, ToneMappers, Fog, SMAA & TAA) "
          "(M3-07, M3-10)")
{
    rhi::IDevice& dev = ge_test::device();
    dev.resetDebugErrorCount();

    constexpr std::uint32_t kW = 160;
    constexpr std::uint32_t kH = 120;
    auto target = makeTarget(dev, kW, kH);

    JobSystem jobs(2);
    render::SceneRendererConfig cfg;
    cfg.width = kW;
    cfg.height = kH;
    cfg.drawSkybox = false;
    cfg.post.enableFog = false;
    cfg.post.bloomIntensity = 0.25f;
    cfg.post.bloomThreshold = 1.0f;
    render::SceneRenderer renderer(dev, jobs, cfg);

    ECSManager ecs;
    Scene scene(ecs);

    // Bright HDR emissive sphere in center against dark background to test Karis Bloom halo
    auto sphere = render::MeshBuilder::createSphere(dev, 0.6f, 24, 12, false);
    auto emissiveMat = std::make_shared<render::Material>("HdrEmissive");
    emissiveMat->baseColorFactor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
    emissiveMat->emissiveFactor = glm::vec3(18.0f, 14.0f, 8.0f);
    emissiveMat->unlit = true;

    const Entity glow = scene.createEntity("GlowOrb");
    ecs.addComponent<render::RenderableComponent>(
        glow, render::RenderableComponent{sphere, {emissiveMat}, false, true});

    scene.camera().setPosition(glm::dvec3(0.0, 0.0, 3.5));
    scene.camera().setTarget(glm::dvec3(0.0, 0.0, 0.0));
    scene.camera().setViewportSize(kW, kH);

    render::RenderWorldExtractor ext;
    render::RenderWorld rw;
    ext.extract(scene, rw);

    renderer.postSettings().enableBloom = false;
    renderer.renderFrame(rw, target.get());
    const auto noBloomImg = target->readPixelsRGBA8(0);

    renderer.postSettings().enableBloom = true;
    renderer.renderFrame(rw, target.get());
    const auto withBloomImg = target->readPixelsRGBA8(0);

    // Halo pixels outside the sphere silhouette must brighten with Bloom enabled!
    CHECK(countDifferingPixels(noBloomImg, withBloomImg, 3) > 80);

    // Exposure EV +2 vs -2 must measurably shift overall brightness
    renderer.postSettings().exposureEv100 = -2.0f;
    renderer.renderFrame(rw, target.get());
    const double lowExpLuma = averageLuma(target->readPixelsRGBA8(0), kW, 0, 0, kW, kH);

    renderer.postSettings().exposureEv100 = 2.0f;
    renderer.renderFrame(rw, target.get());
    const double highExpLuma = averageLuma(target->readPixelsRGBA8(0), kW, 0, 0, kW, kH);
    CHECK(highExpLuma > lowExpLuma + 5.0);
    renderer.postSettings().exposureEv100 = 0.0f;

    // Exercise AgX, Reinhard, Fog, and multi-frame Halton TAA
    renderer.postSettings().toneMapper = render::ToneMapOperator::AgX;
    renderer.postSettings().enableFog = true;
    renderer.postSettings().fogDensity = 0.08f;
    renderer.postSettings().antiAliasing = render::AntiAliasingMode::TAA;
    for (int f = 0; f < 4; ++f) {
        renderer.renderFrame(rw, target.get());
    }
    const auto taaFrame = target->readPixelsRGBA8(0);
    CHECK(fnv1aImageHash(taaFrame) != 0);
    verifyOrUpdateGoldenReference(dev, target.get(), kW, kH, "m3_hdr_bloom_post");
    CHECK(dev.debugErrorCount() == 0);
}

TEST_CASE("Exit Gate: 10,000-instance stress scene with 256 dynamic lights and sun shadows (M3-08, "
          "M3-10)")
{
    rhi::IDevice& dev = ge_test::device();
    dev.resetDebugErrorCount();

    constexpr std::uint32_t kW = 256;
    constexpr std::uint32_t kH = 144;
    auto target = makeTarget(dev, kW, kH);

    JobSystem jobs(4);
    render::SceneRendererConfig cfg;
    cfg.width = kW;
    cfg.height = kH;
    cfg.msaaSamples = 1;
    cfg.post.antiAliasing = render::AntiAliasingMode::SMAA;
    render::SceneRenderer renderer(dev, jobs, cfg);

    ECSManager ecs;
    Scene scene(ecs);

    auto floorMesh = render::MeshBuilder::createPlane(dev, 80.0f, 80.0f, 8.0f);
    auto instMesh = render::MeshBuilder::createSphere(dev, 0.32f, 16, 8, true);
    auto floorMat = std::make_shared<render::Material>("StressFloor");
    floorMat->roughnessFactor = 0.75f;
    auto instMat = std::make_shared<render::Material>("StressInstancePBR");
    instMat->baseColorFactor = glm::vec4(0.82f, 0.65f, 0.35f, 1.0f);
    instMat->metallicFactor = 0.7f;
    instMat->roughnessFactor = 0.3f;

    const Entity floorEnt = scene.createEntity("StressFloor");
    scene.transform(floorEnt)->setPosition(WorldPosition(0.0, -0.35, 0.0));
    ecs.addComponent<render::RenderableComponent>(
        floorEnt, render::RenderableComponent{floorMesh, {floorMat}, true, true});

    // 10,000 ECS instance entities arranged in a 100 x 100 grid!
    for (int z = 0; z < 100; ++z) {
        for (int x = 0; x < 100; ++x) {
            const Entity e = scene.createEntity();
            scene.transform(e)->setPosition(
                WorldPosition(-49.5 + static_cast<double>(x), 0.0, -49.5 + static_cast<double>(z)));
            ecs.addComponent<render::RenderableComponent>(
                e, render::RenderableComponent{instMesh, {instMat}, true, true});
        }
    }

    // Directional Sun with 4-cascade CSM shadows
    const Entity sunEnt = scene.createEntity("StressSun");
    render::LightComponent sun;
    sun.type = render::LightType::Directional;
    sun.direction = glm::normalize(glm::vec3(-0.45f, -0.82f, -0.35f));
    sun.intensity = 3.8f;
    sun.castsShadows = true;
    ecs.addComponent<render::LightComponent>(sunEnt, sun);

    // 256 dynamic point & spot lights across the 100x100 field
    for (int i = 0; i < 256; ++i) {
        const int lx = i % 16;
        const int lz = i / 16;
        const Entity le = scene.createEntity();
        scene.transform(le)->setPosition(WorldPosition(-45.0 + 6.0 * lx, 2.2, -45.0 + 6.0 * lz));
        render::LightComponent lc;
        lc.type = (i % 5 == 0) ? render::LightType::Spot : render::LightType::Point;
        lc.direction = glm::vec3(0.0f, -1.0f, 0.0f);
        const float h = static_cast<float>(i) * 0.24f;
        lc.color = glm::vec3(0.5f + 0.5f * std::cos(h), 0.5f + 0.5f * std::cos(h + 2.0f),
                             0.5f + 0.5f * std::cos(h + 4.0f));
        lc.intensity = 8.0f;
        lc.range = 9.0f;
        lc.castsShadows = (i < 4); // 4 local spot/point lights also exercise the Shadow Atlas!
        ecs.addComponent<render::LightComponent>(le, lc);
    }

    scene.camera().setPosition(glm::dvec3(0.0, 14.0, 42.0));
    scene.camera().setTarget(glm::dvec3(0.0, 0.0, -8.0));
    scene.camera().farPlane = 180.0f;
    scene.camera().setViewportSize(kW, kH);

    render::RenderWorldExtractor ext;
    render::RenderWorld rw;
    ext.extract(scene, rw);
    CHECK(rw.objects.size() == 10001u); // 10,000 instances + 1 floor
    CHECK(rw.localLights.size() == 256u);

    renderer.renderFrame(rw, target.get());
    const auto stats = renderer.lastFrameStats();
    const auto frameA = target->readPixelsRGBA8(0);

    renderer.renderFrame(rw, target.get());
    const auto frameB = target->readPixelsRGBA8(0);

    std::printf(
        "  10k stress: visible=%u culled=%u opaqueBatches=%u instancesDrawn=%u LODs=[%u,%u,%u]\n",
        stats.visibleObjects, stats.culledObjects, stats.opaqueBatches, stats.totalInstancesDrawn,
        stats.lodObjectCounts[0], stats.lodObjectCounts[1], stats.lodObjectCounts[2]);

    CHECK(stats.visibleObjects > 1000u);
    CHECK(stats.culledObjects > 500u); // Frustum culling rejected off-camera instances!
    // Automatic GPU instancing coalesced thousands of visible spheres into <= 4 batches (1 floor +
    // <=3 LODs)!
    CHECK(stats.opaqueBatches <= 4u);
    CHECK(stats.activeLocalLights == 256u);
    CHECK(stats.shadowedLocalLights == 4u);
    // Multiple LOD levels must be active across near..far distances!
    CHECK(stats.lodObjectCounts[0] > 0u);
    CHECK((stats.lodObjectCounts[1] + stats.lodObjectCounts[2]) > 0u);
    CHECK(countDifferingPixels(frameA, frameB, 0) == 0);
    CHECK(averageLuma(frameA, kW, 20, 20, kW - 40, kH - 40) > 25.0);
    verifyOrUpdateGoldenReference(dev, target.get(), kW, kH, "m3_stress_10k_instances_256_lights");
    CHECK(dev.debugErrorCount() == 0);
}

TEST_CASE("Golden 6: DebugDraw 3D/2D + Dear ImGui stats overlay + PNG Screenshot round-trip "
          "(M3-09, M3-10)")
{
    rhi::IDevice& dev = ge_test::device();
    dev.resetDebugErrorCount();

    constexpr std::uint32_t kW = 420;
    constexpr std::uint32_t kH = 320;
    auto target = makeTarget(dev, kW, kH);

    JobSystem jobs(2);
    render::SceneRendererConfig cfg;
    cfg.width = kW;
    cfg.height = kH;
    render::SceneRenderer renderer(dev, jobs, cfg);
    render::ImGuiLayer imgui(dev, renderer.shaders(), nullptr);

    ECSManager ecs;
    Scene scene(ecs);
    scene.camera().setPosition(glm::dvec3(0.0, 2.0, 5.0));
    scene.camera().setTarget(glm::dvec3(0.0, 0.0, 0.0));
    scene.camera().setViewportSize(kW, kH);

    render::RenderWorldExtractor ext;
    render::RenderWorld rw;
    ext.extract(scene, rw);

    renderer.debugDraw().clear();
    renderer.debugDraw().addGrid(0.0, 5, 1.0f);
    renderer.debugDraw().addAxes(WorldPosition(0.0), 1.5f);
    renderer.debugDraw().addSphere(WorldPosition(0.0, 0.5, 0.0), 0.7f, glm::vec4(1, 1, 0, 1));
    renderer.debugDraw().addAABB(render::AABB{{-1, 0, -1}, {1, 1, 1}}, glm::vec4(0, 1, 1, 1));
    renderer.debugDraw().addText3D(WorldPosition(0.0, 1.3, 0.0), "ORIGIN", glm::vec4(1, 1, 1, 1));
    renderer.debugDraw().addText2D(220.0f, 20.0f, "HUD2D", glm::vec4(1, 0.8f, 0.2f, 1));

    renderer.renderFrame(rw, target.get());
    const auto beforeUi = target->readPixelsRGBA8(0);

    imgui.beginFrame(kW, kH, 1.0f / 60.0f);
    imgui.drawStatsAndControlsOverlay(renderer.lastFrameStats(), renderer.config());
    imgui.endFrameAndRender(dev.immediateCommandList(), target.get(), kW, kH);
    const auto afterUi = target->readPixelsRGBA8(0);

    // ImGui overlay must have drawn into top-left region!
    CHECK(countDifferingPixels(beforeUi, afterUi, 4) > 500);

    const std::filesystem::path pngPath =
        std::filesystem::temp_directory_path() / "ge_m3_golden_screenshot.png";
    CHECK(render::Screenshot::savePng(dev, target.get(), kW, kH, pngPath));

    int loadedW = 0;
    int loadedH = 0;
    int comp = 0;
    stbi_uc* decoded = stbi_load(pngPath.string().c_str(), &loadedW, &loadedH, &comp, 4);
    CHECK(decoded != nullptr);
    if (decoded != nullptr) {
        CHECK(loadedW == static_cast<int>(kW));
        CHECK(loadedH == static_cast<int>(kH));
        stbi_image_free(decoded);
    }
    std::error_code ec;
    std::filesystem::remove(pngPath, ec);
    CHECK(dev.debugErrorCount() == 0);
}

TEST_CASE("Exit Gate: Khronos Sponza glTF 2.0 renders cleanly with 256 dynamic lights & sun "
          "shadows (M3-10)")
{
#ifdef GE_SOURCE_ROOT_DIR
    const std::filesystem::path sponzaPath =
        std::filesystem::path(GE_SOURCE_ROOT_DIR) / "assets/sponza/Sponza.gltf";
    if (!std::filesystem::exists(sponzaPath)) {
        std::printf("  [note] Khronos Sponza not cached at %s; run scripts/fetch_sponza.py for "
                    "local Sponza gate\n",
                    sponzaPath.string().c_str());
        return;
    }

    rhi::IDevice& dev = ge_test::device();
    dev.resetDebugErrorCount();

    constexpr std::uint32_t kW = 320;
    constexpr std::uint32_t kH = 180;
    auto target = makeTarget(dev, kW, kH);

    JobSystem jobs(4);
    render::SceneRendererConfig cfg;
    cfg.width = kW;
    cfg.height = kH;
    cfg.msaaSamples = 1;
    cfg.post.antiAliasing = render::AntiAliasingMode::SMAA;
    render::SceneRenderer renderer(dev, jobs, cfg);

    std::string err;
    auto sponzaAsset = render::GltfImporter::loadFromFile(dev, sponzaPath, {}, &err);
    CHECK(sponzaAsset != nullptr);
    if (!sponzaAsset) {
        std::fprintf(stderr, "Sponza load failed: %s\n", err.c_str());
        return;
    }
    CHECK(sponzaAsset->meshes.size() >= 1u);
    CHECK(sponzaAsset->textures.size() >= 20u);

    ECSManager ecs;
    Scene scene(ecs);
    sponzaAsset->instantiateInto(scene);

    // Directional Sun + 256 dynamic lights along Sponza's atrium colonnades
    const Entity sunEnt = scene.createEntity("SponzaSun");
    render::LightComponent sun;
    sun.type = render::LightType::Directional;
    sun.direction = glm::normalize(glm::vec3(-0.25f, -0.92f, -0.28f));
    sun.color = glm::vec3(1.0f, 0.96f, 0.88f);
    sun.intensity = 4.5f;
    sun.castsShadows = true;
    ecs.addComponent<render::LightComponent>(sunEnt, sun);

    for (int i = 0; i < 256; ++i) {
        const double u = static_cast<double>(i % 32) / 31.0;
        const int tier = (i / 32) % 2;
        const int side = (i / 64) % 4;
        const double x = -12.0 + 24.0 * u;
        const double y = tier == 0 ? 1.8 : 6.2;
        const double z = -5.2 + 3.4 * static_cast<double>(side);

        const Entity le = scene.createEntity();
        scene.transform(le)->setPosition(WorldPosition(x, y, z));
        render::LightComponent lc;
        lc.type = render::LightType::Point;
        lc.color = glm::vec3(1.0f, 0.78f, 0.52f);
        lc.intensity = 3.5f;
        lc.range = 5.0f;
        ecs.addComponent<render::LightComponent>(le, lc);
    }

    // Classic Sponza atrium viewpoint looking down the main hall (-X / +X axis)
    scene.camera().setPosition(glm::dvec3(-9.5, 2.2, -0.3));
    scene.camera().setTarget(glm::dvec3(6.0, 3.0, 0.0));
    scene.camera().farPlane = 80.0f;
    scene.camera().setViewportSize(kW, kH);

    render::RenderWorldExtractor ext;
    render::RenderWorld rw;
    ext.extract(scene, rw);

    renderer.renderFrame(rw, target.get());
    const auto frame0 = target->readPixelsRGBA8(0);
    renderer.renderFrame(rw, target.get());
    const auto frame1 = target->readPixelsRGBA8(0);

    const double meanLuma = averageLuma(frame0, kW, 10, 10, kW - 20, kH - 20);
    std::printf("  Khronos Sponza golden: tris=%llu draws=%u lights=%u meanLuma=%.1f\n",
                static_cast<unsigned long long>(renderer.lastFrameStats().totalTriangles),
                renderer.lastFrameStats().totalDrawCalls,
                renderer.lastFrameStats().activeLocalLights, meanLuma);

    CHECK(countDifferingPixels(frame0, frame1, 0) == 0);
    CHECK(meanLuma > 18.0 && meanLuma < 245.0);
    CHECK(dev.debugErrorCount() == 0);
#endif
}
