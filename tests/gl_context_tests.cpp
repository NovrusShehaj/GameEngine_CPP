// tests/gl_context_tests.cpp
// Real OpenGL 4.6 Core RHI context tests (M1-08, M1-09, M1-14, M3-01).
//
// Zero raw OpenGL headers or `gl*` calls — everything runs through `ge::rhi`.
#include "gl_context_support.h"

#include "render/mesh.h"
#include "render/scene_renderer.h"
#include "render/shader_system.h"

#include "assets/asset_system.h"
#include "gecook/cooker.h"
#include <glm/glm.hpp>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <vector>

using namespace ge;

namespace
{

const char* kVertexShader = R"(#version 460 core
layout(location = 0) in vec3 aPosition;
layout(location = 3) in vec2 aUV;
out vec2 vUV;
void main() {
    vUV = aUV;
    gl_Position = vec4(aPosition * 2.0, 1.0);
}
)";

const char* kFragmentShader = R"(#version 460 core
in vec2 vUV;
out vec4 FragColor;
void main() {
    FragColor = vec4(1.0, 0.0, 0.0, 1.0);
}
)";

std::shared_ptr<rhi::IFramebuffer> makeOffscreenTarget(rhi::IDevice& dev, std::uint32_t width,
                                                       std::uint32_t height)
{
    rhi::TextureDesc colDesc;
    colDesc.dimension = rhi::TextureDimension::Tex2D;
    colDesc.format = rhi::TextureFormat::RGBA8_UNORM;
    colDesc.width = width;
    colDesc.height = height;
    colDesc.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled |
                    rhi::TextureUsage::TransferSrc;
    colDesc.debugName = "TestOffscreenColor";

    rhi::TextureDesc depDesc;
    depDesc.dimension = rhi::TextureDimension::Tex2D;
    depDesc.format = rhi::TextureFormat::DEPTH32F;
    depDesc.width = width;
    depDesc.height = height;
    depDesc.usage = rhi::TextureUsage::DepthStencilAttachment;
    depDesc.debugName = "TestOffscreenDepth";

    rhi::FramebufferDesc fbDesc;
    fbDesc.colorAttachments = {{dev.createTexture(colDesc), 0, 0, false}};
    fbDesc.hasDepth = true;
    fbDesc.depthAttachment = {dev.createTexture(depDesc), 0, 0, false};
    fbDesc.width = width;
    fbDesc.height = height;
    fbDesc.debugName = "TestOffscreenFBO";
    return dev.createFramebuffer(fbDesc);
}

} // namespace

TEST_CASE("a real OpenGL 4.6 Core RHI context is available (M3-01, D-02)")
{
    CHECK(ge_test::hasContext());
    const auto& caps = ge_test::device().capabilities();
    std::printf("  RHI Backend: %s (%s)\n", caps.version.c_str(), caps.renderer.c_str());
    CHECK(caps.backend == rhi::BackendType::OpenGL46);
    CHECK(caps.majorVersion == 4 && caps.minorVersion >= 6);
    CHECK(caps.supportsCompute);
    CHECK(caps.supportsPersistentMapping);
}

TEST_CASE("a clear through RHI produces the requested colour (M1-14, M3-01)")
{
    rhi::IDevice& dev = ge_test::device();
    auto target = makeOffscreenTarget(dev, ge_test::targetWidth(), ge_test::targetHeight());
    CHECK(target->complete());

    rhi::RenderPassClearDesc rp;
    rp.framebuffer = target.get();
    rp.width = target->width();
    rp.height = target->height();
    rp.colorLoadOp = rhi::LoadOp::Clear;
    rp.clearColor = glm::vec4(0.0f, 1.0f, 0.0f, 1.0f);
    rp.depthLoadOp = rhi::LoadOp::Clear;
    dev.immediateCommandList().beginRenderPass(rp);
    dev.immediateCommandList().endRenderPass();

    const auto pixels = target->readPixelsRGBA8(0);
    const std::size_t centre =
        (static_cast<std::size_t>(target->height()) / 2u * target->width() + target->width() / 2u) *
        4u;
    CHECK(pixels[centre + 1] > 200);
    CHECK(pixels[centre + 0] < 60);
}

TEST_CASE("a shader compiles, links, and reflects uniforms on a real 4.6 driver (M3-02)")
{
    rhi::IDevice& dev = ge_test::device();
    render::ShaderSystem shaders(dev);
    auto variant = shaders.compileGraphicsFromSource(
        "RealDriverReflect",
        "#version 460 core\nlayout(std140, binding = 0) uniform FrameBlock { mat4 uVP; };\n"
        "uniform float uScale;\nvoid main() { gl_Position = uVP * vec4(uScale); }",
        "#version 460 core\nout vec4 FragColor;\nvoid main() { FragColor = vec4(1.0); }");
    CHECK(variant != nullptr);
    CHECK(variant->uniformLocation("uScale") >= 0);
    CHECK(variant->uniformLocation("uNonExistent") == -1);
    const auto* block = variant->uniformBlock("FrameBlock");
    CHECK(block != nullptr);
    if (block != nullptr) {
        CHECK(block->binding == 0u);
        CHECK(block->byteSize >= 64u);
    }
}

TEST_CASE("a quad draws into an RHI DSA framebuffer (M1-14, M3-01)")
{
    rhi::IDevice& dev = ge_test::device();
    auto target = makeOffscreenTarget(dev, ge_test::targetWidth(), ge_test::targetHeight());
    CHECK(target->complete());

    render::ShaderSystem shaders(dev);
    auto shader = shaders.compileGraphicsFromSource("RedQuad", kVertexShader, kFragmentShader);
    auto quad = render::MeshBuilder::createQuad(dev, 0.5f);

    rhi::GraphicsPipelineDesc pd;
    pd.shader = shader->sharedProgram();
    pd.vertexLayout = render::Vertex::layout();
    pd.raster.cullMode = rhi::CullMode::None;
    pd.depthStencil.depthTestEnable = false;
    pd.depthStencil.depthWriteEnable = false;
    auto pipe = dev.createGraphicsPipeline(pd);

    rhi::ICommandList& cmd = dev.immediateCommandList();
    rhi::RenderPassClearDesc rp;
    rp.framebuffer = target.get();
    rp.width = target->width();
    rp.height = target->height();
    rp.clearColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
    cmd.beginRenderPass(rp);
    cmd.bindPipeline(pipe.get());
    cmd.bindVertexBuffer(0, quad->lod(0).vertexBuffer.get(), 0, sizeof(render::Vertex));
    cmd.bindIndexBuffer(quad->lod(0).indexBuffer.get());
    cmd.drawIndexed(quad->lod(0).indexCount, 1);
    cmd.endRenderPass();

    const auto pixels = target->readPixelsRGBA8(0);
    const std::size_t centre =
        (static_cast<std::size_t>(target->height()) / 2u * target->width() + target->width() / 2u) *
        4u;
    CHECK(pixels[centre + 0] > 200);
    CHECK(pixels[centre + 1] < 60);
}

TEST_CASE("alpha blending is correct when a fresh state cache first binds an opaque pipeline "
          "(M3-01 state cache; found by the M6 replay HUD)")
{
    // GL's default blend function is ONE/ZERO, but a fresh command list's
    // cache started from BlendState{} (SrcAlpha/OneMinusSrcAlpha) and only
    // wrote the factors while blending was enabled. If the first pipeline
    // bound had blending off, the cached factors were never sent to GL, and a
    // later standard alpha pipeline matched the stale cache: no
    // glBlendFuncSeparate, so GL blended ONE/ZERO, i.e. not at all.
    const char* halfRed = R"(#version 460 core
in vec2 vUV;
out vec4 FragColor;
void main() {
    FragColor = vec4(1.0, 0.0, 0.0, 0.5);
}
)";
    // Leave the shared context's blend function at ONE/ZERO (GL's default).
    {
        rhi::IDevice& shared = ge_test::device();
        auto t = makeOffscreenTarget(shared, 8, 8);
        render::ShaderSystem s(shared);
        auto sh = s.compileGraphicsFromSource("OneZero", kVertexShader, halfRed);
        auto q = render::MeshBuilder::createQuad(shared, 0.5f);
        rhi::GraphicsPipelineDesc pd;
        pd.shader = sh->sharedProgram();
        pd.vertexLayout = render::Vertex::layout();
        pd.raster.cullMode = rhi::CullMode::None;
        pd.depthStencil.depthTestEnable = false;
        pd.blend.blendEnable = true;
        pd.blend.srcColorFactor = rhi::BlendFactor::One;
        pd.blend.dstColorFactor = rhi::BlendFactor::Zero;
        pd.blend.srcAlphaFactor = rhi::BlendFactor::One;
        pd.blend.dstAlphaFactor = rhi::BlendFactor::Zero;
        auto p = shared.createGraphicsPipeline(pd);
        rhi::ICommandList& c = shared.immediateCommandList();
        rhi::RenderPassClearDesc rp;
        rp.framebuffer = t.get();
        rp.width = 8;
        rp.height = 8;
        c.beginRenderPass(rp);
        c.bindPipeline(p.get());
        c.bindVertexBuffer(0, q->lod(0).vertexBuffer.get(), 0, sizeof(render::Vertex));
        c.bindIndexBuffer(q->lod(0).indexBuffer.get());
        c.drawIndexed(q->lod(0).indexCount, 1);
        c.endRenderPass();
        shared.invalidateStateCache(); // the shared cache no longer knows what we leave behind
    }

    // A second device on the same context has a fresh state cache.
    rhi::DeviceConfig cfg;
    cfg.enableDebugCallback = false;
    auto fresh = rhi::createGl46Device(ge_test::procAddress(), cfg);
    auto target = makeOffscreenTarget(*fresh, 16, 16);
    render::ShaderSystem shaders(*fresh);
    auto opaqueShader = shaders.compileGraphicsFromSource("Opaque", kVertexShader, kFragmentShader);
    auto blendShader = shaders.compileGraphicsFromSource("HalfRed", kVertexShader, halfRed);
    auto quad = render::MeshBuilder::createQuad(*fresh, 0.5f);
    rhi::GraphicsPipelineDesc opaque;
    opaque.shader = opaqueShader->sharedProgram();
    opaque.vertexLayout = render::Vertex::layout();
    opaque.raster.cullMode = rhi::CullMode::None;
    opaque.depthStencil.depthTestEnable = false;
    rhi::GraphicsPipelineDesc blended = opaque;
    blended.shader = blendShader->sharedProgram();
    blended.blend.blendEnable = true; // the default factors: standard alpha blending
    auto opaquePipe = fresh->createGraphicsPipeline(opaque);
    auto blendPipe = fresh->createGraphicsPipeline(blended);

    rhi::ICommandList& cmd = fresh->immediateCommandList();
    rhi::RenderPassClearDesc rp;
    rp.framebuffer = target.get();
    rp.width = 16;
    rp.height = 16;
    rp.clearColor = glm::vec4(0.0f, 1.0f, 0.0f, 1.0f);
    cmd.beginRenderPass(rp);
    cmd.bindPipeline(opaquePipe.get()); // first bind: blending off
    cmd.bindPipeline(blendPipe.get());
    cmd.bindVertexBuffer(0, quad->lod(0).vertexBuffer.get(), 0, sizeof(render::Vertex));
    cmd.bindIndexBuffer(quad->lod(0).indexBuffer.get());
    cmd.drawIndexed(quad->lod(0).indexCount, 1);
    cmd.endRenderPass();
    const auto pixels = target->readPixelsRGBA8(0);
    const std::size_t centre = (std::size_t{8} * 16 + 8) * 4;
    std::printf("  blended centre %u %u %u\n", pixels[centre], pixels[centre + 1],
                pixels[centre + 2]);
    // Half red over green: about (128, 128, 0). Unblended would be (255, 0, 0).
    CHECK(pixels[centre + 0] > 100 && pixels[centre + 0] < 160);
    CHECK(pixels[centre + 1] > 100 && pixels[centre + 1] < 160);
    ge_test::device().invalidateStateCache(); // the fresh device changed shared GL state
}

TEST_CASE("two identical RHI frames produce identical pixels (M1-14)")
{
    rhi::IDevice& dev = ge_test::device();
    auto renderOnce = [&]() {
        auto target = makeOffscreenTarget(dev, ge_test::targetWidth(), ge_test::targetHeight());
        rhi::RenderPassClearDesc rp;
        rp.framebuffer = target.get();
        rp.width = target->width();
        rp.height = target->height();
        rp.clearColor = glm::vec4(0.2f, 0.4f, 0.6f, 1.0f);
        dev.immediateCommandList().beginRenderPass(rp);
        dev.immediateCommandList().endRenderPass();
        return target->readPixelsRGBA8(0);
    };

    CHECK(renderOnce() == renderOnce());
}

TEST_CASE("an invalid backend call is reported through KHR_debug / error counter (M1-09, M3-01)")
{
    rhi::IDevice& dev = ge_test::device();
    dev.resetDebugErrorCount();
    dev.setErrorChecking(true);

    dev.injectInvalidApiCallForTesting();

    CHECK(dev.debugErrorCount() >= 1);
    dev.setErrorChecking(false);
    dev.resetDebugErrorCount();
}

TEST_CASE(
    "cooked mesh, BC7 texture, material, and shader load and render on real OpenGL 4.6 (M4-02)")
{
    rhi::IDevice& dev = ge_test::device();
    dev.resetDebugErrorCount();

    const std::filesystem::path root =
        std::filesystem::temp_directory_path() / "ge_m4_real_gl_cooked";
    const std::filesystem::path src = root / "src";
    const std::filesystem::path cache = root / "cache";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(src, ec);

    {
        std::ofstream obj(src / "quad.obj", std::ios::binary);
        obj << "v -1.0 -1.0 0.0\n"
               "v  1.0 -1.0 0.0\n"
               "v  1.0  1.0 0.0\n"
               "v -1.0  1.0 0.0\n"
               "vt 0.0 0.0\n"
               "vt 1.0 0.0\n"
               "vt 1.0 1.0\n"
               "vt 0.0 1.0\n"
               "f 1/1 2/2 3/3 4/4\n";
    }
    {
        std::vector<std::uint8_t> tga(std::size_t{18 + 64}, 0u);
        tga[2] = 2u;
        tga[12] = 4u;
        tga[14] = 4u;
        tga[16] = 32u;
        for (std::size_t i = 0; i < 16u; ++i) {
            tga[18u + i * 4u + 0u] = 40u;  // B
            tga[18u + i * 4u + 1u] = 220u; // G
            tga[18u + i * 4u + 2u] = 30u;  // R
            tga[18u + i * 4u + 3u] = 255u; // A
        }
        std::ofstream f(src / "green.tga", std::ios::binary);
        f.write(reinterpret_cast<const char*>(tga.data()),
                static_cast<std::streamsize>(tga.size()));
    }
    {
        std::ofstream v(src / "cooked_quad.vert", std::ios::binary);
        v << "#version 460 core\n"
             "layout(location = 0) in vec3 aPos;\n"
             "layout(location = 3) in vec2 aUV;\n"
             "out vec2 vUV;\n"
             "void main() { vUV = aUV; gl_Position = vec4(aPos, 1.0); }\n";
        std::ofstream f(src / "cooked_quad.frag", std::ios::binary);
        f << "#version 460 core\n"
             "in vec2 vUV;\n"
             "layout(binding = 0) uniform sampler2D uTex;\n"
             "out vec4 FragColor;\n"
             "void main() { FragColor = texture(uTex, vUV); }\n";
    }
    {
        std::ofstream m(src / "quad.mat", std::ios::binary);
        m << "name = QuadMat\nbase_color_texture = green.tga\n";
    }

    cook::CookOptions opts{};
    opts.sourceRoot = src;
    opts.outputCacheRoot = cache;
    const cook::CookSummary sum = cook::AssetCooker::execute(opts);
    CHECK(sum.success);

    JobSystem jobs(2);
    assets::AssetSystem sys(dev, &jobs);
    CHECK(sys.setCookCacheRoot(cache));
    auto meshH = sys.loadMesh("quad.obj");
    auto texH = sys.loadTexture("green.tga");
    auto matH = sys.loadMaterial("quad.mat");
    auto shdH = sys.loadShader("cooked_quad.vert");
    auto mesh = meshH.get();
    auto mat = matH.get();
    auto shd = shdH.get();
    CHECK(mesh != nullptr);
    CHECK(mat != nullptr);
    CHECK(shd != nullptr);

    if (mesh && mat && mat->baseColorTexture && shd) {
        auto target = makeOffscreenTarget(dev, 64, 64);
        rhi::SamplerDesc sd{};
        auto sampler = dev.createSampler(sd);

        rhi::GraphicsPipelineDesc pd{};
        pd.shader = shd->sharedProgram();
        pd.vertexLayout = render::Vertex::layout();
        pd.depthStencil.depthTestEnable = false;
        pd.depthStencil.depthWriteEnable = false;
        pd.raster.cullMode = rhi::CullMode::None;
        auto pipe = dev.createGraphicsPipeline(pd);

        auto drawWithMatTex = [&]() {
            auto& cmd = dev.immediateCommandList();
            rhi::RenderPassClearDesc rp{};
            rp.framebuffer = target.get();
            rp.width = 64;
            rp.height = 64;
            rp.clearColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
            cmd.beginRenderPass(rp);
            cmd.bindPipeline(pipe.get());
            cmd.bindTexture(0, mat->baseColorTexture.get(), sampler.get());
            cmd.bindVertexBuffer(0, mesh->lod(0).vertexBuffer.get(), 0, sizeof(render::Vertex));
            cmd.bindIndexBuffer(mesh->lod(0).indexBuffer.get());
            cmd.drawIndexed(mesh->lod(0).indexCount, 1);
            cmd.endRenderPass();
            return target->readPixelsRGBA8(0);
        };

        const auto pxBefore = drawWithMatTex();
        const std::size_t mid = (std::size_t{32} * 64u + 32u) * 4u;
        CHECK(pxBefore[mid + 1] > 180u); // Green
        CHECK(pxBefore[mid + 2] < 80u);

        // M4-03 Live Hot Reload: edit texture to bright Blue, recook, pollHotReload, re-render!
        const auto reloadT0 = std::chrono::steady_clock::now();
        {
            std::vector<std::uint8_t> blueTga(std::size_t{18 + 64}, 0u);
            blueTga[2] = 2u;
            blueTga[12] = 4u;
            blueTga[14] = 4u;
            blueTga[16] = 32u;
            for (std::size_t i = 0; i < 16u; ++i) {
                blueTga[18u + i * 4u + 0u] = 235u; // B
                blueTga[18u + i * 4u + 1u] = 35u;  // G
                blueTga[18u + i * 4u + 2u] = 25u;  // R
                blueTga[18u + i * 4u + 3u] = 255u; // A
            }
            std::ofstream f(src / "green.tga", std::ios::binary | std::ios::trunc);
            f.write(reinterpret_cast<const char*>(blueTga.data()),
                    static_cast<std::streamsize>(blueTga.size()));
        }
        CHECK(cook::AssetCooker::execute(opts).success);
        CHECK(sys.pollHotReload() >= 1u);
        const double reloadSecs =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - reloadT0).count();
        CHECK(reloadSecs < 2.0);
        CHECK(texH.revision() >= 2u);

        const auto pxAfter = drawWithMatTex();
        CHECK(pxAfter[mid + 2] > 180u); // Blue on the existing Material without rebuilding!
        CHECK(pxAfter[mid + 1] < 80u);
    }

    CHECK(dev.debugErrorCount() == 0);
    std::filesystem::remove_all(root, ec);
}

TEST_CASE("cold load of cooked Khronos Sponza from .gepak archive completes in < 3 s and renders "
          "cleanly (M4-03)")
{
#ifdef GE_SOURCE_ROOT_DIR
    const std::filesystem::path sponzaSrcDir =
        std::filesystem::path(GE_SOURCE_ROOT_DIR) / "assets/sponza";
    const std::filesystem::path sponzaGltf = sponzaSrcDir / "Sponza.gltf";
    std::error_code ec;
    if (!std::filesystem::exists(sponzaGltf, ec)) {
        return;
    }

    rhi::IDevice& dev = ge_test::device();
    dev.resetDebugErrorCount();

    const std::filesystem::path scratch =
        std::filesystem::temp_directory_path() / "ge_m403_sponza_pak";
    const std::filesystem::path cacheDir = scratch / "cache";
    const std::filesystem::path pakPath = scratch / "sponza.gepak";
    std::filesystem::remove_all(scratch, ec);

    // Offline cook Sponza.gltf -> cook cache + sponza.gepak (without writing .meta into repo)
    cook::CookOptions cookOpts{};
    cookOpts.sourceRoot = sponzaSrcDir;
    cookOpts.outputCacheRoot = cacheDir;
    cookOpts.outputPakPath = pakPath;
    cookOpts.targetAssetFilter = "Sponza.gltf";
    cookOpts.writeMissingMetaSidecars = false;
    const cook::CookSummary cookRes = cook::AssetCooker::execute(cookOpts);
    CHECK(cookRes.success);
    CHECK(std::filesystem::exists(pakPath, ec));

    // Remove loose cache directory so runtime proves 100% cold load strictly from `.gepak`!
    std::filesystem::remove_all(cacheDir, ec);

    JobSystem jobs(4);
    const auto coldStart = std::chrono::steady_clock::now();

    assets::AssetSystem runtimeSys(dev, &jobs);
    CHECK(runtimeSys.mountPak(pakPath));
    auto sponzaHandle = runtimeSys.requestSceneAsync("Sponza.gltf");
    runtimeSys.waitForAllAsyncLoads();
    CHECK(sponzaHandle.isReady());
    CHECK(runtimeSys.workerCpuDecodeCount() >= 1u);
    CHECK(runtimeSys.mainThreadGpuFinalizeCount() >= 1u);

    ECSManager ecs;
    Scene scene(ecs);
    auto sponzaAsset = sponzaHandle.get();
    CHECK(sponzaAsset != nullptr);
    if (sponzaAsset) {
        sponzaAsset->instantiateInto(scene);
    }

    const double coldLoadSeconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - coldStart).count();
    std::printf("  Sponza .gepak cold load + GPU upload + instantiate: %.3f s\n", coldLoadSeconds);
#if defined(__SANITIZE_ADDRESS__)
    constexpr double kMaxColdLoadSeconds = 12.0;
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
    constexpr double kMaxColdLoadSeconds = 12.0;
#else
    constexpr double kMaxColdLoadSeconds = 3.0;
#endif
#else
    constexpr double kMaxColdLoadSeconds = 3.0;
#endif
    CHECK(coldLoadSeconds < kMaxColdLoadSeconds);

    if (sponzaAsset) {
        const Entity sun = scene.createEntity("PakSun");
        render::LightComponent lc{};
        lc.type = render::LightType::Directional;
        lc.direction = glm::normalize(glm::vec3(-0.25f, -0.92f, -0.2f));
        lc.intensity = 4.5f;
        lc.castsShadows = false;
        ecs.addComponent<render::LightComponent>(sun, lc);

        scene.camera().setPosition(glm::dvec3(-9.5, 1.8, -0.3));
        scene.camera().setTarget(glm::dvec3(6.0, 2.5, -0.3));
        scene.camera().setViewportSize(160, 120);

        render::SceneRendererConfig rcfg{};
        rcfg.width = 160;
        rcfg.height = 120;
        rcfg.msaaSamples = 1;
        rcfg.post.enableSsao = false;
        rcfg.post.enableBloom = false;
        render::SceneRenderer renderer(dev, jobs, rcfg);

        auto target = makeOffscreenTarget(dev, 160, 120);
        render::RenderWorldExtractor ext;
        render::RenderWorld rw;
        ext.extract(scene, rw);
        renderer.renderFrame(rw, target.get());
        CHECK(renderer.lastFrameStats().totalTriangles == 262267u);
    }

    CHECK(dev.debugErrorCount() == 0);
    std::filesystem::remove_all(scratch, ec);
#endif
}
