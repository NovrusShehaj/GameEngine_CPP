// tests/demo_render_tests.cpp
// M1-14 gate: render the demo's scene into an offscreen target and show that
// the quads rotate between frames.
//
// This is the automated, headless equivalent of looking at the demo window. A
// static scene and a rotating scene must produce different images, and an
// unchanged scene must produce identical ones, so the test cannot pass by
// accident on a blank frame.
#include "gl_context_support.h"

#include "core/Scene.h"
#include "ecs/ECSManager.h"
#include "graphics/RenderCommand.h"
#include "graphics/Shader.h"
#include "graphics/VertexArray.h"
#include "graphics/gl_enums.h"
#include "graphics/gl_loader.h"
#include "graphics/renderer.h"

#include <glm/glm.hpp>

#include <cmath>
#include <cstdint>
#include <set>
#include <vector>

using namespace ge;

namespace
{

constexpr std::uint32_t kWidth = 128;
constexpr std::uint32_t kHeight = 128;

const char* kVertexShader = R"(#version 330 core
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec2 aUV;
uniform mat4 uViewProjection;
uniform mat4 uModel;
out vec2 vUV;
void main() {
    vUV = aUV;
    gl_Position = uViewProjection * uModel * vec4(aPosition, 1.0);
}
)";

const char* kFragmentShader = R"(#version 330 core
in vec2 vUV;
out vec4 FragColor;
void main() {
    FragColor = vec4(0.2 + 0.6 * vUV.x, 0.3 + 0.4 * vUV.y, 0.45, 1.0);
}
)";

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
                const glm::vec3 euler = transform->eulerAngles();
                transform->setEulerAngles(
                    glm::vec3(euler.x, euler.y + spin->radiansPerSecond * delta, euler.z));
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

// Offscreen single-colour-plus-depth target.
class Target
{
public:
    Target()
    {
        gl::GenFramebuffers(1, &m_fbo);
        gl::BindFramebuffer(gl::GL_FRAMEBUFFER, m_fbo);
        gl::GenTextures(1, &m_colour);
        gl::BindTexture(gl::GL_TEXTURE_2D, m_colour);
        gl::TexImage2D(gl::GL_TEXTURE_2D, 0, static_cast<int>(gl::GL_RGBA8),
                       static_cast<int>(kWidth), static_cast<int>(kHeight), 0, gl::GL_RGBA,
                       gl::GL_UNSIGNED_BYTE, nullptr);
        gl::TexParameteri(gl::GL_TEXTURE_2D, gl::GL_TEXTURE_MIN_FILTER,
                          static_cast<int>(gl::GL_NEAREST));
        gl::TexParameteri(gl::GL_TEXTURE_2D, gl::GL_TEXTURE_MAG_FILTER,
                          static_cast<int>(gl::GL_NEAREST));
        gl::FramebufferTexture2D(gl::GL_FRAMEBUFFER, gl::GL_COLOR_ATTACHMENT0, gl::GL_TEXTURE_2D,
                                 m_colour, 0);
        gl::GenRenderbuffers(1, &m_depth);
        gl::BindRenderbuffer(gl::GL_RENDERBUFFER, m_depth);
        gl::RenderbufferStorage(gl::GL_RENDERBUFFER, gl::GL_DEPTH_COMPONENT24,
                                static_cast<int>(kWidth), static_cast<int>(kHeight));
        gl::FramebufferRenderbuffer(gl::GL_FRAMEBUFFER, gl::GL_DEPTH_ATTACHMENT,
                                    gl::GL_RENDERBUFFER, m_depth);
        m_ok = gl::CheckFramebufferStatus(gl::GL_FRAMEBUFFER) == gl::GL_FRAMEBUFFER_COMPLETE;
        gl::BindFramebuffer(gl::GL_FRAMEBUFFER, 0);
    }

    ~Target()
    {
        gl::DeleteRenderbuffers(1, &m_depth);
        gl::DeleteTextures(1, &m_colour);
        gl::DeleteFramebuffers(1, &m_fbo);
    }

    bool ok() const
    {
        return m_ok;
    }

    std::vector<std::uint8_t> render(Scene& scene, const Shader& shader, const VertexArray& quad,
                                     const std::vector<Entity>& entities)
    {
        gl::BindFramebuffer(gl::GL_FRAMEBUFFER, m_fbo);
        gl::Viewport(0, 0, static_cast<int>(kWidth), static_cast<int>(kHeight));
        RenderCommand::setClearColor(glm::vec4(0.1f, 0.1f, 0.12f, 1.0f));
        RenderCommand::clear();

        const glm::mat4 vp = scene.camera().viewProjectionMatrix();
        for (const Entity entity : entities) {
            if (scene.isAlive(entity)) {
                const Camera& camera = scene.camera();
                Renderer::submit(shader, quad, vp,
                                 camera.relativeModelMatrix(scene.worldMatrix(entity),
                                                            scene.worldPosition(entity)));
            }
        }

        std::vector<std::uint8_t> pixels(static_cast<std::size_t>(kWidth) * kHeight * 4);
        gl::PixelStoreiPackAlignment(1);
        gl::ReadPixels(0, 0, static_cast<int>(kWidth), static_cast<int>(kHeight), gl::GL_RGBA,
                       gl::GL_UNSIGNED_BYTE, pixels.data());
        gl::Finish();
        gl::BindFramebuffer(gl::GL_FRAMEBUFFER, 0);
        return pixels;
    }

private:
    std::uint32_t m_fbo = 0;
    std::uint32_t m_colour = 0;
    std::uint32_t m_depth = 0;
    bool m_ok = false;
};

// Counts pixels that differ between two frames by more than `threshold`.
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

// Builds the demo scene: three spinners with real ECS Transform components.
struct DemoScene {
    ECSManager ecs;
    Scene scene{ecs};
    SpinSystem* spin = nullptr;
    std::vector<Entity> entities;

    DemoScene()
    {
        spin = ecs.registerSystem<SpinSystem>();
        spin->bind(&ecs);
        ecs.setSystemSignature<SpinSystem, Transform, Spin>();

        for (int i = 0; i < 3; ++i) {
            const Entity entity = scene.createEntity("spinner");
            Transform* transform = scene.transform(entity);
            transform->setPosition(WorldPosition(-2.0 * static_cast<double>(i) + 2.0, 0.0, 0.0));
            transform->setScale(glm::vec3(0.8f, 0.8f, 0.8f));
            // Spinners start upright and face the camera on +Z.
            transform->setEulerAngles(glm::vec3(0.0f, 0.0f, 0.0f));
            ecs.addComponent<Spin>(entity, Spin{1.0f + 0.5f * static_cast<float>(i)});
            entities.push_back(entity);
        }

        Camera& camera = scene.camera();
        camera.setPosition(glm::dvec3(0.0, 0.0, 6.0));
        camera.setTarget(glm::dvec3(0.0, 0.0, 0.0));
        camera.setViewportSize(kWidth, kHeight);
    }
};

const float kQuadVertices[20] = {
    -0.5f, -0.5f, 0.0f, 0.0f, 0.0f, 0.5f,  -0.5f, 0.0f, 1.0f, 0.0f,
    0.5f,  0.5f,  0.0f, 1.0f, 1.0f, -0.5f, 0.5f,  0.0f, 0.0f, 1.0f,
};
const std::uint32_t kQuadIndices[6] = {0, 1, 2, 0, 2, 3};

} // namespace

// The spinning system must actually move the entities. This is the assertion
// the old demo could never satisfy, because its signature matched nothing.
TEST_CASE("the demo spin system rotates scene entities (M1-03)")
{
    DemoScene demo;
    const float before = demo.scene.transform(demo.entities[0])->eulerAngles().y;
    demo.ecs.updateSystems(0.5f);
    const float after = demo.scene.transform(demo.entities[0])->eulerAngles().y;
    CHECK(after > before);
}

TEST_CASE("the demo scene renders and the quads rotate (M1-14)")
{
    Target target;
    CHECK(target.ok());
    if (!target.ok()) {
        return;
    }

    Shader shader(kVertexShader, kFragmentShader);
    CHECK(shader.valid());
    if (!shader.valid()) {
        return;
    }

    VertexArray quad(kQuadVertices, 20, {{3, false}, {2, false}}, kQuadIndices, 6);
    CHECK(quad.valid());

    DemoScene demo;

    // Frame 0.
    const auto frame0 = target.render(demo.scene, shader, quad, demo.entities);

    // Rendering the same unchanged scene again must be pixel-identical.
    const auto frame0Again = target.render(demo.scene, shader, quad, demo.entities);
    CHECK(differingPixels(frame0, frame0Again, 0) == 0);

    // Advance one second of simulation, then render again.
    for (int i = 0; i < 60; ++i) {
        demo.ecs.updateSystems(1.0f / 60.0f);
    }
    const auto frame1 = target.render(demo.scene, shader, quad, demo.entities);

    // The scene must not be blank, and rotation must change a meaningful
    // fraction of the image. A blank or static frame fails here.
    const std::size_t changed = differingPixels(frame0, frame1);
    std::printf("  pixels changed by rotation: %zu of %zu\n", changed,
                static_cast<std::size_t>(kWidth) * kHeight);
    CHECK(changed > 50);
}
