// engine/src/graphics/renderer.cpp (M1-11)
#include "graphics/renderer.h"
#include "core/log.h"
#include "graphics/gl_enums.h"

namespace ge
{

namespace
{
bool s_initialized = false;
} // namespace

bool Renderer::init()
{
    if (!RenderCommand::init()) {
        return false;
    }
    // Default state for the forward path. Applied on every init so a
    // re-initialised renderer does not inherit a previous GL state.
    RenderCommand::setDepthTest(true);
    RenderCommand::setClearColor(glm::vec4(0.1f, 0.1f, 0.12f, 1.0f));
    s_initialized = true;
    GE_LOG_INFO("Renderer initialized (forward path, OpenGL backend)");
    return true;
}

void Renderer::shutdown()
{
    if (!s_initialized) {
        return;
    }
    // The renderer owns no long-lived GL objects today; its state is default
    // pipeline state which dies with the context. The flag matters: it makes
    // init/shutdown cycles observable and prevents double shutdown work once
    // the renderer owns real resources (M3).
    s_initialized = false;
    GE_LOG_INFO("Renderer shut down");
}

bool Renderer::isInitialized()
{
    return s_initialized;
}

void Renderer::setClearColor(const glm::vec4& color)
{
    RenderCommand::setClearColor(color);
}

void Renderer::clear()
{
    RenderCommand::clear();
}

void Renderer::setViewport(std::uint32_t width, std::uint32_t height)
{
    RenderCommand::setViewport(0, 0, static_cast<int>(width), static_cast<int>(height));
}

void Renderer::submit(const Shader& shader, const VertexArray& vertexArray,
                      const glm::mat4& viewProjection, const glm::mat4& model)
{
    if (!shader.valid() || !vertexArray.valid()) {
        GE_LOG_WARN("Renderer::submit called with invalid shader or vertex array");
        return;
    }
    shader.bind();
    shader.setMat4("uViewProjection", viewProjection);
    shader.setMat4("uModel", model);
    RenderCommand::drawIndexed(vertexArray);
}

} // namespace ge
