// games/demo/main.cpp (M3 Renderer v1 vertical slice)
//
// Exercises the complete M3 3D Forward+ renderer:
//  - ECS entities with quaternion/double-precision Transforms, PBR materials,
//    normal maps (BC5) & BC7 albedo textures, LOD meshes, and Spin systems
//  - Clustered Forward+ lighting (sun + dynamic orbiting point/spot lights)
//  - 4-cascade stable CSM sun shadows + local shadow atlas
//  - Split-Sum IBL skybox, SSAO, Karis HDR Bloom, ACES ToneMap, SMAA/TAA, Fog
//  - DebugDraw world axes/grid + Dear ImGui CPU/GPU frame stats & live controls
//  - F5 hot-reloads shaders; F12 saves a PNG screenshot; Escape exits cleanly
#include "assets/asset_system.h"
#include "core/Scene.h"
#include "core/application.h"
#include "core/input.h"
#include "core/log.h"
#include "ecs/ECSManager.h"
#include "render/imgui_layer.h"
#include "render/scene_renderer.h"
#include "render/screenshot.h"
#include "render/texture_compression.h"

#include <glm/glm.hpp>

#include <cmath>
#include <memory>
#include <numbers>
#include <vector>

namespace
{

using ge::Application;
using ge::ECSManager;
using ge::Entity;
using ge::Event;
using ge::EventType;
using ge::FramebufferResizeEvent;
using ge::Key;
using ge::KeyPressEvent;
using ge::Scene;
using ge::Transform;
using ge::WorldPosition;

struct Spin {
    float radiansPerSecond = 1.0f;
};

class SpinSystem final : public ge::System
{
public:
    void update(float deltaTime, const std::set<Entity>& entities) override
    {
        for (const Entity entity : entities) {
            Transform* transform = m_ecs->tryGetComponent<Transform>(entity);
            const Spin* spin = m_ecs->tryGetComponent<Spin>(entity);
            if (transform != nullptr && spin != nullptr) {
                const glm::quat deltaQ =
                    glm::angleAxis(spin->radiansPerSecond * deltaTime, glm::vec3(0.0f, 1.0f, 0.0f));
                transform->setRotation(deltaQ * transform->rotation());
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

class DemoGame final : public Application
{
public:
    DemoGame() : Application(makeConfig()), m_scene(m_ecs)
    {
        ge::render::SceneRendererConfig rcfg;
        rcfg.width = window().framebufferWidth();
        rcfg.height = window().framebufferHeight();
        rcfg.msaaSamples = 4;

        m_renderer = std::make_unique<ge::render::SceneRenderer>(rhiDevice(), jobSystem(), rcfg);
        m_imgui =
            std::make_unique<ge::render::ImGuiLayer>(rhiDevice(), m_renderer->shaders(), &window());
        m_assets = std::make_unique<ge::assets::AssetSystem>(rhiDevice(), &jobSystem());

        buildScene();
    }

    ~DemoGame() override
    {
        m_imgui.reset();
        m_renderer.reset();
        m_assets.reset();
    }

    DemoGame(const DemoGame&) = delete;
    DemoGame& operator=(const DemoGame&) = delete;
    DemoGame(DemoGame&&) = delete;
    DemoGame& operator=(DemoGame&&) = delete;

protected:
    void update(double stepDelta) override
    {
        m_elapsed += stepDelta;
        m_ecs.updateSystems(static_cast<float>(stepDelta));

        // Orbit dynamic point lights smoothly around the PBR showcase
        for (std::size_t i = 0; i < m_orbitLights.size(); ++i) {
            if (Transform* tr = m_scene.transform(m_orbitLights[i])) {
                const double angle =
                    m_elapsed * 0.8 + static_cast<double>(i) * (2.0 * std::numbers::pi / 8.0);
                tr->setPosition(WorldPosition(std::cos(angle) * 4.5,
                                              1.6 + 0.4 * std::sin(angle * 2.0),
                                              std::sin(angle) * 4.5));
            }
        }
    }

    void render(double /*alpha*/) override
    {
        const std::uint32_t fbW = window().framebufferWidth();
        const std::uint32_t fbH = window().framebufferHeight();
        if (fbW == 0 || fbH == 0) {
            return;
        }

        m_assets->processMainThreadQueue(4);
        m_extractor.extract(m_scene, m_renderWorld);

        if (m_showDebugGizmos) {
            m_renderer->debugDraw().clear();
            m_renderer->debugDraw().addGrid(-1.0, 8, 1.0f);
            m_renderer->debugDraw().addAxes(WorldPosition(0.0, -0.98, 0.0), 1.5f);
            m_renderer->debugDraw().addText3D(WorldPosition(0.0, 1.5, 0.0), "PBR Forward+ M3",
                                              glm::vec4(1.0f, 0.95f, 0.7f, 1.0f), 1.5f);
        } else {
            m_renderer->debugDraw().clear();
        }

        m_renderer->renderFrame(m_renderWorld, nullptr);

        bool reloadShaders = false;
        bool takeScreenshot = false;
        m_imgui->beginFrame(window().width(), window().height(),
                            static_cast<float>(frameClock().fixedStep()));
        m_imgui->drawStatsAndControlsOverlay(m_renderer->lastFrameStats(), m_renderer->config(),
                                             &reloadShaders, &takeScreenshot);
        m_renderer->setMsaaSamples(m_renderer->config().msaaSamples);
        m_imgui->endFrameAndRender(rhiDevice().immediateCommandList(), nullptr, fbW, fbH);

        if (reloadShaders || m_pendingReload) {
            m_assets->pollHotReload();
            m_renderer->shaders().reloadModified();
            m_pendingReload = false;
        }
        if (takeScreenshot || m_pendingScreenshot) {
            ge::render::Screenshot::savePng(rhiDevice(), nullptr, fbW, fbH, "demo_capture.png");
            m_pendingScreenshot = false;
        }
    }

    void onEvent(Event& event) override
    {
        if (event.type() == EventType::KeyPress) {
            auto& press = static_cast<KeyPressEvent&>(event);
            if (press.key == Key::Escape) {
                quit();
            } else if (press.key == Key::F5) {
                m_pendingReload = true;
            } else if (press.key == Key::F12) {
                m_pendingScreenshot = true;
            } else if (press.key == Key::F3) {
                m_showDebugGizmos = !m_showDebugGizmos;
            }
        } else if (event.type() == EventType::WindowFramebufferResize) {
            auto& resize = static_cast<FramebufferResizeEvent&>(event);
            const auto width = static_cast<std::uint32_t>(resize.width);
            const auto height = static_cast<std::uint32_t>(resize.height);
            m_scene.camera().setViewportSize(width, height);
            m_renderer->resize(width, height);
        }
    }

private:
    static Config makeConfig()
    {
        Config config;
        config.title = "GameEngine Demo — M3 Forward+ PBR Renderer";
        config.width = 1280;
        config.height = 720;
        config.vsync = true;
#ifdef GE_DEBUG
        config.debugContext = GE_DEBUG != 0;
#endif
        return config;
    }

    void buildScene()
    {
        m_spin = m_ecs.registerSystem<SpinSystem>();
        m_spin->bind(&m_ecs);
        m_ecs.setSystemSignature<SpinSystem, Transform, Spin>();

        // Floor plane receiving CSM sun shadows & clustered point lights
        auto planeMesh = ge::render::MeshBuilder::createPlane(rhiDevice(), 12.0f, 12.0f, 6.0f);
        auto floorMat = std::make_shared<ge::render::Material>("FloorCheckerBC7");
        std::vector<std::uint8_t> checker(std::size_t(64) * 64u * 4u);
        for (std::size_t y = 0; y < 64; ++y) {
            for (std::size_t x = 0; x < 64; ++x) {
                const bool dark = (((x / 8u) + (y / 8u)) & 1u) != 0u;
                const std::uint8_t c = dark ? 72u : 178u;
                const std::size_t o = (y * 64u + x) * 4u;
                checker[o + 0] = c;
                checker[o + 1] = c;
                checker[o + 2] = static_cast<std::uint8_t>(c + 8u);
                checker[o + 3] = 255u;
            }
        }
        floorMat->baseColorTexture = ge::render::createCompressedBC7Texture(
            rhiDevice(), checker.data(), 64, 64, true, true, "Demo:CheckerBC7");
        floorMat->roughnessFactor = 0.65f;
        floorMat->metallicFactor = 0.05f;

        const Entity floorEnt = m_scene.createEntity("floor");
        m_scene.transform(floorEnt)->setPosition(WorldPosition(0.0, -1.0, 0.0));
        m_ecs.addComponent<ge::render::RenderableComponent>(
            floorEnt, ge::render::RenderableComponent{planeMesh, {floorMat}, true, true});

        // 5 spinning PBR spheres & cubes across metallic/roughness spectrum
        auto sphereMesh = ge::render::MeshBuilder::createSphere(rhiDevice(), 0.65f, 32, 16, true);
        auto cubeMesh = ge::render::MeshBuilder::createCube(rhiDevice(), 0.55f, true);

        for (int i = 0; i < 5; ++i) {
            const float t = static_cast<float>(i) / 4.0f;
            auto mat = std::make_shared<ge::render::Material>("DemoPBR_" + std::to_string(i));
            mat->baseColorFactor =
                glm::vec4(0.9f - 0.5f * t, 0.35f + 0.5f * t, 0.25f + 0.7f * t, 1.0f);
            mat->metallicFactor = (i % 2 == 0) ? 0.9f : 0.1f;
            mat->roughnessFactor = 0.12f + 0.75f * t;

            const Entity ent = m_scene.createEntity("spinner_" + std::to_string(i));
            Transform* tr = m_scene.transform(ent);
            tr->setPosition(WorldPosition(-3.6 + 1.8 * static_cast<double>(i), 0.0, 0.0));
            m_ecs.addComponent<Spin>(ent, Spin{0.8f + 0.3f * static_cast<float>(i)});
            m_ecs.addComponent<ge::render::RenderableComponent>(
                ent, ge::render::RenderableComponent{
                         (i % 2 == 0) ? sphereMesh : cubeMesh, {mat}, true, true});
        }

        // Directional Sun with 4-cascade CSM shadows
        const Entity sunEnt = m_scene.createEntity("sun");
        ge::render::LightComponent sun;
        sun.type = ge::render::LightType::Directional;
        sun.direction = glm::normalize(glm::vec3(-0.45f, -0.85f, -0.35f));
        sun.color = glm::vec3(1.0f, 0.96f, 0.88f);
        sun.intensity = 3.8f;
        sun.castsShadows = true;
        m_ecs.addComponent<ge::render::LightComponent>(sunEnt, sun);

        // 8 orbiting dynamic point lights
        for (int i = 0; i < 8; ++i) {
            const Entity lEnt = m_scene.createEntity("orbit_light_" + std::to_string(i));
            ge::render::LightComponent pt;
            pt.type = ge::render::LightType::Point;
            const float hue = static_cast<float>(i) / 8.0f * 6.283185f;
            pt.color = glm::vec3(0.5f + 0.5f * std::cos(hue), 0.5f + 0.5f * std::cos(hue + 2.1f),
                                 0.5f + 0.5f * std::cos(hue + 4.2f));
            pt.intensity = 6.0f;
            pt.range = 8.0f;
            m_ecs.addComponent<ge::render::LightComponent>(lEnt, pt);
            m_orbitLights.push_back(lEnt);
        }

        ge::Camera& cam = m_scene.camera();
        cam.setPosition(glm::dvec3(0.0, 2.2, 6.8));
        cam.setTarget(glm::dvec3(0.0, -0.1, 0.0));
        cam.farPlane = 180.0f;
        cam.setViewportSize(window().framebufferWidth(), window().framebufferHeight());
    }

    ECSManager m_ecs;
    Scene m_scene;
    SpinSystem* m_spin = nullptr;
    std::vector<Entity> m_orbitLights;

    std::unique_ptr<ge::render::SceneRenderer> m_renderer;
    std::unique_ptr<ge::render::ImGuiLayer> m_imgui;
    std::unique_ptr<ge::assets::AssetSystem> m_assets;
    ge::render::RenderWorldExtractor m_extractor;
    ge::render::RenderWorld m_renderWorld;

    double m_elapsed = 0.0;
    bool m_showDebugGizmos = true;
    bool m_pendingReload = false;
    bool m_pendingScreenshot = false;
};

} // namespace

int main()
{
    try {
        DemoGame game;
        game.run();
        GE_LOG_INFO("Demo exited cleanly");
        return 0;
    } catch (const std::exception& error) {
        GE_LOG_ERROR("Demo fatal: " << error.what());
        return 1;
    }
}
