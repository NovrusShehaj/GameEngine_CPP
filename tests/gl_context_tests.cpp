// tests/gl_context_tests.cpp
// Real OpenGL 4.6 Core RHI context tests (M1-08, M1-09, M1-14, M3-01).
//
// Zero raw OpenGL headers or `gl*` calls — everything runs through `ge::rhi`.
#include "gl_context_support.h"

#include "render/mesh.h"
#include "render/shader_system.h"

#include <glm/glm.hpp>

#include <cstdio>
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
