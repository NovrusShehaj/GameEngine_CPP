// tests/render_smoke_tests.cpp (PR-07, M3-01)
#include "render/mesh.h"
#include "render/shader_system.h"
#include "rhi/rhi_device.h"
#include "testing_framework.h"

#include <stdexcept>

using namespace ge;

TEST_CASE("gl46 device rejects a null proc resolver deterministically (M3-01)")
{
    bool threw = false;
    try {
        auto dev = rhi::createGl46Device(nullptr);
        (void)dev;
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
}

TEST_CASE("shader compiles, reflects uniforms, and state cache eliminates redundant binds")
{
    rhi::MockDeviceState state{};
    auto device = rhi::createMockDevice(&state);
    render::ShaderSystem shaders(*device);

    auto variant = shaders.compileGraphicsFromSource(
        "SmokeShader", "#version 460 core\nuniform mat4 uMatrix;\nvoid main() {}",
        "#version 460 core\nuniform float uValue;\nvoid main() {}");
    CHECK(variant != nullptr);
    CHECK(variant->uniformLocation("uMatrix") >= 0);
    CHECK(variant->uniformLocation("uValue") >= 0);
    CHECK(variant->uniformLocation("uMissing") == -1);

    rhi::GraphicsPipelineDesc pd;
    pd.shader = variant->sharedProgram();
    pd.vertexLayout = render::Vertex::layout();
    pd.debugName = "SmokePipe";
    auto pipe = device->createGraphicsPipeline(pd);

    rhi::ICommandList& cmd = device->immediateCommandList();
    cmd.bindPipeline(pipe.get());
    cmd.bindPipeline(pipe.get()); // second bind hits state cache!
    CHECK(device->stateCacheStats().pipelineBinds == 1);
    CHECK(device->stateCacheStats().pipelineCacheHits == 1);
}

TEST_CASE("shader creation and link failures throw deterministic exceptions")
{
    rhi::MockDeviceState state{};
    auto device = rhi::createMockDevice(&state);

    state.failNextShaderCompile = true;
    bool compileThrew = false;
    try {
        rhi::ShaderProgramDesc d{"v", "f", {}, {}, "BadCompile"};
        (void)device->createShaderProgram(d);
    } catch (const std::runtime_error&) {
        compileThrew = true;
    }
    CHECK(compileThrew);
    CHECK(state.liveShaders == 0);

    state.failNextShaderLink = true;
    bool linkThrew = false;
    try {
        rhi::ShaderProgramDesc d{"v", "f", {}, {}, "BadLink"};
        (void)device->createShaderProgram(d);
    } catch (const std::runtime_error&) {
        linkThrew = true;
    }
    CHECK(linkThrew);
    CHECK(state.liveShaders == 0);
}

TEST_CASE("texture creation validates dimension bounds")
{
    rhi::MockDeviceState state{};
    auto device = rhi::createMockDevice(&state);

    bool threw = false;
    try {
        rhi::TextureDesc huge;
        huge.width = rhi::ITexture::kMaxDimension + 1;
        huge.height = 1;
        (void)device->createTexture(huge);
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);

    const std::uint8_t pixels[2 * 2 * 4] = {};
    rhi::TextureDesc ok;
    ok.width = 2;
    ok.height = 2;
    auto tex = device->createTexture(ok, pixels, sizeof(pixels));
    CHECK(tex != nullptr);
    CHECK(tex->width() == 2);
    CHECK(tex->height() == 2);
}

TEST_CASE("command list records indexed instanced draws and persistent buffer writes")
{
    rhi::MockDeviceState state{};
    auto device = rhi::createMockDevice(&state);

    rhi::BufferDesc pDesc;
    pDesc.size = 64;
    pDesc.usage = rhi::BufferUsage::Storage;
    pDesc.memoryAccess = rhi::MemoryAccess::CpuToGpuPersistent;
    pDesc.debugName = "PersistBuf";
    auto persistBuf = device->createBuffer(pDesc);
    CHECK(persistBuf->mappedPtr() != nullptr);

    auto quad = render::MeshBuilder::createQuad(*device, 0.5f);
    CHECK(quad->lod(0).vertexCount == 4);
    CHECK(quad->lod(0).indexCount == 6);

    rhi::ShaderProgramDesc sd{
        "#version 460 core\nvoid main(){}", "#version 460 core\nvoid main(){}", {}, {}, "DrawTest"};
    auto prog = device->createShaderProgram(sd);
    rhi::GraphicsPipelineDesc pd;
    pd.shader = prog;
    pd.vertexLayout = render::Vertex::layout();
    auto pipe = device->createGraphicsPipeline(pd);

    rhi::ICommandList& cmd = device->immediateCommandList();
    cmd.bindPipeline(pipe.get());
    cmd.bindVertexBuffer(0, quad->lod(0).vertexBuffer.get(), 0, sizeof(render::Vertex));
    cmd.bindIndexBuffer(quad->lod(0).indexBuffer.get());
    cmd.drawIndexed(quad->lod(0).indexCount, 10);

    CHECK(state.drawCalls == 1);
    CHECK(state.drawnInstances == 10);
}
