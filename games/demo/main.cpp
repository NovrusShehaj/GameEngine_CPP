// games/demo/main.cpp (M1-03)
//
// Exercises the supported M1 vertical slice: ECS entities with real Transform
// components, a system that spins them, a camera, a fixed-step loop, resize
// handling, and a clean exit on Escape or window close.
#include "core/Scene.h"
#include "core/application.h"
#include "core/input.h"
#include "core/log.h"
#include "ecs/ECSManager.h"
#include "graphics/gl_enums.h"
#include "graphics/renderer.h"
#include "resources/asset_manager.h"

#include <glm/glm.hpp>

#include <cmath>
#include <memory>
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
using ge::Renderer;
using ge::Scene;
using ge::Transform;
using ge::WorldPosition;

// Rotation speed is a component, so the system needs no side table. The
// previous demo kept a parallel std::unordered_map keyed by entity index, which
// also meant a recycled entity inherited a dead entity's speed.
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
                const glm::vec3 euler = transform->eulerAngles();
                transform->setEulerAngles(glm::vec3(
                    euler.x, euler.y + spin->radiansPerSecond * static_cast<float>(deltaTime),
                    euler.z));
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
        buildScene();
    }

    ~DemoGame() override
    {
        // GPU resources must die while the context is still current: this body
        // runs before ~Application destroys the window and its context.
        m_quad.reset();
        m_shader.reset();
    }

protected:
    void update(double stepDelta) override
    {
        m_ecs.updateSystems(static_cast<float>(stepDelta));
    }

    void render(double alpha) override
    {
        (void)alpha; // fixed-step rotation is smooth enough at 60 Hz for M1
        Renderer::clear();
        if (!m_shader || !m_quad) {
            return;
        }
        const glm::mat4 viewProjection = m_scene.camera().viewProjectionMatrix();
        for (const Entity entity : m_entities) {
            if (!m_scene.isAlive(entity)) {
                continue;
            }
            // World matrix, not local: a parented spinner must follow its
            // parent (M1-03).
            Renderer::submit(*m_shader, *m_quad, viewProjection, m_scene.worldMatrix(entity));
        }
    }

    void onEvent(Event& event) override
    {
        if (event.type() == EventType::KeyPress) {
            auto& press = static_cast<KeyPressEvent&>(event);
            if (press.key == Key::Escape) {
                quit();
            }
        } else if (event.type() == EventType::WindowFramebufferResize) {
            // Drawable pixels, not window size (M1-10).
            auto& resize = static_cast<FramebufferResizeEvent&>(event);
            const auto width = static_cast<std::uint32_t>(resize.width);
            const auto height = static_cast<std::uint32_t>(resize.height);
            m_scene.camera().setViewportSize(width, height);
            Renderer::setViewport(width, height);
        }
    }

private:
    static Config makeConfig()
    {
        Config config;
        config.title = "GameEngine Demo";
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
        m_shader = m_assets.loadShader("shaders/demo.vert", "shaders/demo.frag");
        if (!m_shader) {
            GE_LOG_ERROR("Demo: shader load failed; the scene will render empty");
        }
        m_quad = buildQuad();

        m_spin = m_ecs.registerSystem<SpinSystem>();
        m_spin->bind(&m_ecs);
        // Transform is a real component now, so this signature matches the
        // entities Scene::createEntity() creates.
        m_ecs.setSystemSignature<SpinSystem, Transform, Spin>();

        for (int i = 0; i < 3; ++i) {
            const Entity entity = m_scene.createEntity("spinner");
            if (Transform* transform = m_scene.transform(entity)) {
                transform->setPosition(
                    WorldPosition(-2.0f + 2.0f * static_cast<float>(i), 0.0f, 0.0f));
                transform->setScale(glm::vec3(0.8f, 0.8f, 0.8f));
                transform->setEulerAngles(glm::vec3(0.0f, 0.0f, 0.0f));
            }
            m_ecs.addComponent<Spin>(entity, Spin{1.0f + 0.5f * static_cast<float>(i)});
            m_entities.push_back(entity);
        }

        ge::Camera& camera = m_scene.camera();
        camera.setPosition(glm::dvec3(0.0, 1.5, 6.0));
        camera.setTarget(glm::dvec3(0.0, 0.0, 0.0));
        camera.setViewportSize(1280, 720);
    }

    std::shared_ptr<ge::VertexArray> buildQuad()
    {
        static const float vertices[] = {
            // positions        // uvs
            -0.5f, -0.5f, 0.0f, 0.0f, 0.0f, 0.5f,  -0.5f, 0.0f, 1.0f, 0.0f,
            0.5f,  0.5f,  0.0f, 1.0f, 1.0f, -0.5f, 0.5f,  0.0f, 0.0f, 1.0f,
        };
        static const std::uint32_t indices[] = {0, 1, 2, 0, 2, 3};
        try {
            return std::make_shared<ge::VertexArray>(
                vertices, 20, std::vector<ge::VertexArray::FloatAttribute>{{3, false}, {2, false}},
                indices, 6);
        } catch (const std::exception& error) {
            GE_LOG_ERROR("Demo: quad creation failed: " << error.what());
            return nullptr;
        }
    }

    ECSManager m_ecs;
    Scene m_scene;
    ge::AssetManager m_assets;
    SpinSystem* m_spin = nullptr;
    std::vector<Entity> m_entities;
    std::shared_ptr<ge::Shader> m_shader;
    std::shared_ptr<ge::VertexArray> m_quad;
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
