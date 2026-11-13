// tests/gl_context_tests.cpp
// Real OpenGL 4.6 Core RHI context tests (M1-08, M1-09, M1-14, M3-01).
//
// Zero raw OpenGL headers or `gl*` calls — everything runs through `ge::rhi`.
#include "gl_context_support.h"

#include "render/mesh.h"
#include "render/shader_system.h"

#include "gecook/cooker.h"
#include "resources/asset_manager.h"
#include <glm/glm.hpp>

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
        std::vector<std::uint8_t> tga(18u + 4u * 4u * 4u, 0u);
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

    cook::CookOptions opts{};
    opts.sourceRoot = src;
    opts.outputCacheRoot = cache;
    const cook::CookSummary sum = cook::AssetCooker::execute(opts);
    CHECK(sum.success);

    AssetManager mgr(dev);
    CHECK(mgr.setCookCacheRoot(cache));
    auto mesh = mgr.loadCookedMesh("quad.obj");
    auto tex = mgr.loadTexture("green.tga");
    auto shd = mgr.loadCookedShader("cooked_quad.vert");
    CHECK(mesh != nullptr);
    CHECK(tex != nullptr);
    CHECK(shd != nullptr);

    if (mesh && tex && shd) {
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

        auto& cmd = dev.immediateCommandList();
        rhi::RenderPassClearDesc rp{};
        rp.framebuffer = target.get();
        rp.width = 64;
        rp.height = 64;
        rp.clearColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
        cmd.beginRenderPass(rp);
        cmd.bindPipeline(pipe.get());
        cmd.bindTexture(0, tex.get(), sampler.get());
        cmd.bindVertexBuffer(0, mesh->lod(0).vertexBuffer.get(), 0, sizeof(render::Vertex));
        cmd.bindIndexBuffer(mesh->lod(0).indexBuffer.get());
        cmd.drawIndexed(mesh->lod(0).indexCount, 1);
        cmd.endRenderPass();

        const auto px = target->readPixelsRGBA8(0);
        const std::size_t mid = (std::size_t{32} * 64u + 32u) * 4u;
        CHECK(px[mid + 1] > 180u);
        CHECK(px[mid + 0] < 80u);
    }

    CHECK(dev.debugErrorCount() == 0);
    std::filesystem::remove_all(root, ec);
}
