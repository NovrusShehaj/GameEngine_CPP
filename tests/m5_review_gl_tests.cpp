// tests/m5_review_gl_tests.cpp
// Regressions found in review of the M5 branch that need a real GL 4.6
// context: the GPU particle simulation and draw, and the RmlUi renderer.
#include "gl_context_support.h"
#include "render/particles.h"
#include "render/shader_system.h"
#include "ui/rmlui_render_interface.h"

#include <RmlUi/Core/Vertex.h>

#include <glm/gtc/matrix_transform.hpp>

#include <cstdint>
#include <vector>

using namespace ge;

namespace
{

constexpr std::uint32_t kSize = 64;

std::shared_ptr<rhi::IFramebuffer> makeTarget(rhi::IDevice& dev)
{
    rhi::TextureDesc colour;
    colour.dimension = rhi::TextureDimension::Tex2D;
    colour.format = rhi::TextureFormat::RGBA8_UNORM;
    colour.width = kSize;
    colour.height = kSize;
    colour.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled |
                   rhi::TextureUsage::TransferSrc;
    colour.debugName = "ReviewTarget";
    rhi::FramebufferDesc fb;
    fb.colorAttachments = {{dev.createTexture(colour), 0, 0, false}};
    fb.width = kSize;
    fb.height = kSize;
    fb.debugName = "ReviewFBO";
    return dev.createFramebuffer(fb);
}

void beginPass(rhi::ICommandList& cmd, rhi::IFramebuffer& target)
{
    rhi::RenderPassClearDesc pass;
    pass.framebuffer = &target;
    pass.width = kSize;
    pass.height = kSize;
    pass.clearColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
    cmd.beginRenderPass(pass);
    rhi::Viewport viewport;
    viewport.width = static_cast<float>(kSize);
    viewport.height = static_cast<float>(kSize);
    cmd.setViewport(viewport);
}

// RGBA of pixel (x, y) in the buffer readPixelsRGBA8 returns.
const std::uint8_t* pixel(const std::vector<std::uint8_t>& pixels, std::uint32_t x, std::uint32_t y)
{
    return &pixels[(static_cast<std::size_t>(y) * kSize + x) * 4u];
}

} // namespace

TEST_CASE("GPU particles simulate, age, free their slots and draw where they are")
{
    rhi::IDevice& dev = ge_test::device();
    render::ShaderSystem shaders(dev);
    render::ParticleSystemConfig config;
    config.maxParticles = 256;
    config.cpuSimulation = false;
    render::ParticleSystem particles(&dev, &shaders, config);

    // One long-lived particle moving +X at 1 m/s, and one that dies early.
    render::ParticleSpawn mover;
    mover.position = glm::vec3(-0.5f, 0.0f, 0.0f);
    mover.velocity = glm::vec3(1.0f, 0.0f, 0.0f);
    mover.acceleration = glm::vec3(0.0f);
    mover.lifetime = 10.0f;
    mover.startSize = 0.15f;
    mover.endSize = 0.15f;
    mover.endColor = mover.startColor;
    REQUIRE(particles.emit(mover));
    render::ParticleSpawn brief = mover;
    brief.position = glm::vec3(0.0f, 0.6f, 0.0f);
    brief.velocity = glm::vec3(0.0f);
    brief.lifetime = 0.2f;
    REQUIRE(particles.emit(brief));
    CHECK(particles.aliveCount() == 2u);

    particles.update(0.25f);
    particles.update(0.25f);
    dev.finish();
    CHECK(particles.aliveCount() == 1u);

    // The rendered pixels show where the compute shader moved the particles.
    // Draw with an orthographic camera at z = 2 looking down -Z. The view is
    // rotation-only (camera-relative), so the camera position goes separately.
    auto target = makeTarget(dev);
    REQUIRE(target->complete());
    rhi::ICommandList& cmd = dev.immediateCommandList();
    beginPass(cmd, *target);
    const glm::mat4 viewProj = glm::ortho(-1.0f, 1.0f, -1.0f, 1.0f, 0.1f, 10.0f);
    particles.draw(cmd, viewProj, glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f),
                   glm::vec3(0.0f, 0.0f, 2.0f));
    cmd.endRenderPass();
    const std::vector<std::uint8_t> pixels = target->readPixelsRGBA8(0);
    REQUIRE(pixels.size() == static_cast<std::size_t>(kSize) * kSize * 4u);

    // The mover started at x = -0.5 and is now at x = 0: lit at the centre,
    // dark where it spawned, and drawn white rather than black.
    const std::uint8_t* centre = pixel(pixels, kSize / 2, kSize / 2);
    const std::uint8_t* spawn = pixel(pixels, kSize / 4, kSize / 2);
    CHECK(centre[0] > 200 && centre[1] > 200 && centre[2] > 200);
    CHECK(spawn[0] < 20);
    // The brief particle (at y = 0.6) is dead and not drawn.
    const std::uint8_t* briefTop = pixel(pixels, kSize / 2, kSize * 4 / 5);
    const std::uint8_t* briefBottom = pixel(pixels, kSize / 2, kSize / 5);
    CHECK(briefTop[0] < 20 && briefBottom[0] < 20);

    // Its slot comes back after the reuse delay: fill the pool completely.
    for (int i = 0; i < 4; ++i) {
        particles.update(0.01f);
    }
    std::size_t emitted = 0;
    while (particles.emit(brief) && emitted < 1000) {
        ++emitted;
    }
    CHECK(emitted == config.maxParticles - 1);
}

TEST_CASE("the RmlUi renderer draws geometry at its translation with premultiplied alpha")
{
    rhi::IDevice& dev = ge_test::device();
    render::ShaderSystem shaders(dev);
    ui::RmlRenderInterface renderer(dev, shaders);
    renderer.setViewport(kSize, kSize);

    // A 10x10 px quad at the geometry origin, in half-transparent premultiplied
    // red: RGBA (128, 0, 0, 128).
    std::vector<Rml::Vertex> vertices(4);
    const Rml::Vector2f corners[4] = {{0.0f, 0.0f}, {10.0f, 0.0f}, {10.0f, 10.0f}, {0.0f, 10.0f}};
    for (std::size_t i = 0; i < 4; ++i) {
        vertices[i].position = corners[i];
        vertices[i].colour = Rml::ColourbPremultiplied(128, 0, 0, 128);
        vertices[i].tex_coord = Rml::Vector2f(0.0f, 0.0f);
    }
    const std::vector<int> indices = {0, 1, 2, 0, 2, 3};
    const Rml::CompiledGeometryHandle geometry =
        renderer.CompileGeometry(Rml::Span<const Rml::Vertex>(vertices.data(), vertices.size()),
                                 Rml::Span<const int>(indices.data(), indices.size()));
    REQUIRE(geometry != 0);

    auto target = makeTarget(dev);
    REQUIRE(target->complete());
    rhi::ICommandList& cmd = dev.immediateCommandList();
    beginPass(cmd, *target);
    renderer.beginFrame(cmd);
    // Drawn at (30, 27): it covers x 30..40 and y 27..37, which is rows
    // 27..37 from either edge, so the check does not depend on row order.
    renderer.RenderGeometry(geometry, Rml::Vector2f(30.0f, 27.0f), 0);
    renderer.endFrame();
    cmd.endRenderPass();
    renderer.ReleaseGeometry(geometry);

    const std::vector<std::uint8_t> pixels = target->readPixelsRGBA8(0);
    REQUIRE(pixels.size() == static_cast<std::size_t>(kSize) * kSize * 4u);
    const std::uint8_t* inside = pixel(pixels, 35, 32);
    // Premultiplied over black: 128 + 0 * (1 - 0.5). Straight-alpha blending
    // would give 128 * 0.5 = 64.
    CHECK(inside[0] >= 124 && inside[0] <= 132);
    CHECK(inside[1] < 8 && inside[2] < 8);
    // Nothing at the untranslated position.
    CHECK(pixel(pixels, 5, 5)[0] < 8);
    CHECK(pixel(pixels, 5, kSize - 6)[0] < 8);
}
