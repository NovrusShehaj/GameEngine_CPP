// tests/demo_render_tests.cpp
// M1-14 + M3-08 gate: render a spinning scene offscreen via SceneRenderer +
// RenderWorldExtractor and prove deterministic repeatability plus pixel rotation.
#include "gl_context_support.h"

#include "core/Scene.h"
#include "core/job_system.h"
#include "ecs/ECSManager.h"
#include "render/scene_renderer.h"

#include <glm/glm.hpp>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <set>
#include <vector>

using namespace ge;

namespace
{

constexpr std::uint32_t kWidth = 128;
constexpr std::uint32_t kHeight = 128;

struct Spin {
    float radiansPerSecond = 1.0f;
};

class SpinSystem final : public System
{
public:
    void update(float delta, const std::set<Entity>& entities) override
    {
        for (const Entity entity : entities) {
            Transform* transform = m_ecs->tryGetComponent<Transform>(entity);
            const Spin* spin = m_ecs->tryGetComponent<Spin>(entity);
            if (transform != nullptr && spin != nullptr) {
                const glm::quat dq =
                    glm::angleAxis(spin->radiansPerSecond * delta, glm::vec3(0.0f, 1.0f, 0.0f));
                transform->setRotation(dq * transform->rotation());
            }
        }
    }
    void bind(ECSManager* ecs)
    {
        m_ecs = ecs;
    }

private:
    ECSManager* m_ecs = nullptr;
};

std::size_t differingPixels(const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b,
                            int threshold = 8)
{
    if (a.size() != b.size()) {
        return a.size() + b.size();
    }
    std::size_t differing = 0;
    for (std::size_t i = 0; i + 3 < a.size(); i += 4) {
        const int dr = std::abs(static_cast<int>(a[i]) - static_cast<int>(b[i]));
        const int dg = std::abs(static_cast<int>(a[i + 1]) - static_cast<int>(b[i + 1]));
        const int db = std::abs(static_cast<int>(a[i + 2]) - static_cast<int>(b[i + 2]));
        if (dr > threshold || dg > threshold || db > threshold) {
            ++differing;
        }
    }
    return differing;
}

std::shared_ptr<rhi::IFramebuffer> makeOffscreenLdr(rhi::IDevice& dev)
{
    rhi::TextureDesc col;
    col.dimension = rhi::TextureDimension::Tex2D;
    col.format = rhi::TextureFormat::RGBA8_UNORM;
    col.width = kWidth;
    col.height = kHeight;
    col.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled |
                rhi::TextureUsage::TransferSrc;
    col.debugName = "DemoOffscreenLdr";

    rhi::FramebufferDesc fb;
    fb.colorAttachments = {{dev.createTexture(col), 0, 0, false}};
    fb.width = kWidth;
    fb.height = kHeight;
    fb.debugName = "DemoOffscreenFBO";
    return dev.createFramebuffer(fb);
}

} // namespace

TEST_CASE("the demo spin system rotates scene entities (M1-03)")
{
    ECSManager ecs;
    Scene scene(ecs);
    auto* spin = ecs.registerSystem<SpinSystem>();
    spin->bind(&ecs);
    ecs.setSystemSignature<SpinSystem, Transform, Spin>();

    const Entity e = scene.createEntity("spinner");
    ecs.addComponent<Spin>(e, Spin{1.5f});
    const glm::quat before = scene.transform(e)->rotation();
    ecs.updateSystems(0.5f);
    const glm::quat after = scene.transform(e)->rotation();
    CHECK(std::abs(glm::dot(before, after)) < 0.99f);
}

TEST_CASE("the M3 Forward+ demo scene renders deterministically and rotates (M1-14, M3-08)")
{
    rhi::IDevice& dev = ge_test::device();
    dev.resetDebugErrorCount();

    JobSystem jobs(2);
    render::SceneRendererConfig cfg;
    cfg.width = kWidth;
    cfg.height = kHeight;
    cfg.msaaSamples = 1;
    cfg.post.antiAliasing = render::AntiAliasingMode::SMAA;
    render::SceneRenderer renderer(dev, jobs, cfg);

    auto target = makeOffscreenLdr(dev);
    CHECK(target->complete());

    ECSManager ecs;
    Scene scene(ecs);
    auto* spin = ecs.registerSystem<SpinSystem>();
    spin->bind(&ecs);
    ecs.setSystemSignature<SpinSystem, Transform, Spin>();

    auto cube = render::MeshBuilder::createCube(dev, 0.6f, false);
    for (int i = 0; i < 3; ++i) {
        const Entity ent = scene.createEntity("spinner");
        Transform* tr = scene.transform(ent);
        tr->setPosition(WorldPosition(-2.0 + 2.0 * static_cast<double>(i), 0.0, 0.0));
        auto mat = std::make_shared<render::Material>("SpinnerMat_" + std::to_string(i));
        mat->baseColorFactor = glm::vec4(0.9f, 0.3f + 0.25f * static_cast<float>(i), 0.2f, 1.0f);
        mat->roughnessFactor = 0.35f;
        ecs.addComponent<Spin>(ent, Spin{1.0f + 0.5f * static_cast<float>(i)});
        ecs.addComponent<render::RenderableComponent>(
            ent, render::RenderableComponent{cube, {mat}, true, true});
    }

    const Entity sunEnt = scene.createEntity("sun");
    render::LightComponent sun;
    sun.type = render::LightType::Directional;
    sun.direction = glm::normalize(glm::vec3(-0.4f, -0.8f, -0.5f));
    sun.intensity = 3.5f;
    sun.castsShadows = true;
    ecs.addComponent<render::LightComponent>(sunEnt, sun);

    Camera& cam = scene.camera();
    cam.setPosition(glm::dvec3(0.0, 0.5, 5.5));
    cam.setTarget(glm::dvec3(0.0, 0.0, 0.0));
    cam.setViewportSize(kWidth, kHeight);

    render::RenderWorldExtractor extractor;
    render::RenderWorld rw;

    extractor.extract(scene, rw);
    renderer.renderFrame(rw, target.get());
    const auto frame0 = target->readPixelsRGBA8(0);

    // Unchanged scene must produce identical pixels with SMAA.
    extractor.extract(scene, rw);
    renderer.renderFrame(rw, target.get());
    const auto frame0Again = target->readPixelsRGBA8(0);
    CHECK(differingPixels(frame0, frame0Again, 0) == 0);

    for (int i = 0; i < 60; ++i) {
        ecs.updateSystems(1.0f / 60.0f);
    }
    extractor.extract(scene, rw);
    renderer.renderFrame(rw, target.get());
    const auto frame1 = target->readPixelsRGBA8(0);

    const std::size_t changed = differingPixels(frame0, frame1);
    std::printf("  pixels changed by M3 cube rotation: %zu of %zu\n", changed,
                static_cast<std::size_t>(kWidth) * kHeight);
    CHECK(changed > 100);
    CHECK(dev.debugErrorCount() == 0);
}
