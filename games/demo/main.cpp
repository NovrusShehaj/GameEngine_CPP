// games/demo/main.cpp
// Demo (PR-01/04/11): exercises the supported M1 vertical slice - ECS scene,
// transforms, camera, fixed-step updates, window resize handling, and a clean
// exit on Escape or window close.
#include "core/application.h"
#include "core/Scene.h"
#include "ecs/ECSManager.h"
#include "graphics/gl_enums.h"
#include "graphics/renderer.h"
#include "resources/asset_manager.h"

#include <glm/glm.hpp>

#include <cmath>

using namespace ge;

namespace {

// A tiny movement system proving the ECS runs real per-entity logic.
struct SpinComponent {
    float speed = 1.0f;
};

class SpinSystem final : public System {
public:
    void update(float deltaTime, const std::set<Entity>& entities) override {
        for (Entity entity : entities) {
            if (Transform* t = m_scene->transform(entity)) {
                t->rotation.y += m_spinSpeeds[entity.index()] * deltaTime;
            }
        }
    }

    void bind(Scene* scene) { m_scene = scene; }
    void registerSpeed(Entity entity, float speed) {
        m_spinSpeeds[entity.index()] = speed;
    }

private:
    Scene* m_scene = nullptr;
    std::unordered_map<EntityIndex, float> m_spinSpeeds;
};

class DemoGame final : public Application {
public:
    DemoGame()
        : Application(makeConfig()), m_scene(m_ecs) {
        buildScene();
    }

protected:
    void update(double stepDelta) override {
        m_ecs.updateSystems(static_cast<float>(stepDelta));
    }

    void render(double alpha) override {
        (void)alpha; // M1 demo has no interpolation-sensitive animation.
        Renderer::clear();
        const glm::mat4 vp = m_scene.camera().viewProjectionMatrix();
        // One textured/uniform-colored quad via the shared vertex array.
        if (m_shader && m_quad) {
            for (Entity entity : m_sceneEntities) {
                const Transform* t = m_scene.transform(entity);
                if (t != nullptr) {
                    Renderer::submit(*m_shader, *m_quad, vp, t->localMatrix());
                }
            }
        }
    }

    void onEvent(Event& event) override {
        if (event.type() == EventType::KeyPress) {
            auto& press = static_cast<KeyPressEvent&>(event);
            if (press.key == 256) { // GLFW_KEY_ESCAPE
                window().requestClose();
            }
        } else if (event.type() == EventType::WindowResize) {
            auto& resize = static_cast<WindowResizeEvent&>(event);
            m_scene.camera().setViewportSize(
                static_cast<std::uint32_t>(resize.width),
                static_cast<std::uint32_t>(resize.height));
            Renderer::setViewport(
                static_cast<std::uint32_t>(resize.width),
                static_cast<std::uint32_t>(resize.height));
        }
    }

private:
    static Config makeConfig() {
        Config config;
        config.title = "GameEngine Demo";
        config.width = 1280;
        config.height = 720;
        config.vsync = true;
        return config;
    }

    void buildScene() {
        m_shader = m_assets.loadShader("assets/shaders/demo.vert",
                                       "assets/shaders/demo.frag");
        m_quad = buildQuadVertexArray();

        m_spin = m_ecs.registerSystem<SpinSystem>();
        m_spin->bind(&m_scene);
        m_ecs.setSystemSignature<SpinSystem, Transform, SpinComponent>();

        for (int i = 0; i < 3; ++i) {
            Entity entity = m_scene.createEntity("spinner");
            if (Transform* t = m_scene.transform(entity)) {
                t->position = glm::vec3(-2.0f + 2.0f * static_cast<float>(i), 0.0f,
                                        0.0f);
                t->scale = glm::vec3(0.8f, 0.8f, 0.8f);
            }
            m_ecs.addComponent<SpinComponent>(entity, SpinComponent{1.0f + 0.5f * static_cast<float>(i)});
            m_spin->registerSpeed(entity, 1.0f + 0.5f * static_cast<float>(i));
            m_sceneEntities.push_back(entity);
        }

        Camera& camera = m_scene.camera();
        camera.position = glm::vec3(0.0f, 2.5f, 6.0f);
        camera.target = glm::vec3(0.0f, 0.0f, 0.0f);
        camera.setViewportSize(1280, 720);
    }

    std::shared_ptr<VertexArray> buildQuadVertexArray() {
        // 3D position + 2D uv, 6 indices, unit quad centered at origin.
        static const float vertices[] = {
            // positions        // uvs
            -0.5f, -0.5f, 0.0f, 0.0f, 0.0f,
             0.5f, -0.5f, 0.0f, 1.0f, 0.0f,
             0.5f,  0.5f, 0.0f, 1.0f, 1.0f,
            -0.5f,  0.5f, 0.0f, 0.0f, 1.0f,
        };
        static const std::uint32_t indices[] = {0, 1, 2, 0, 2, 3};
        try {
            return std::make_shared<VertexArray>(
                vertices, 20,
                std::vector<VertexArray::FloatAttribute>{{3, false}, {2, false}},
                indices, 6);
        } catch (const std::exception& error) {
            GE_LOG_ERROR("Demo: quad creation failed: " << error.what());
            return nullptr;
        }
    }

    ECSManager m_ecs;
    Scene m_scene;
    AssetManager m_assets;
    SpinSystem* m_spin = nullptr;
    std::vector<Entity> m_sceneEntities;
    std::shared_ptr<Shader> m_shader;
    std::shared_ptr<VertexArray> m_quad;
};

} // namespace

int main() {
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
