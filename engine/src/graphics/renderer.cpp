// engine/src/graphics/renderer.cpp (PR-02/07/11)
#include "graphics/renderer.h"
#include "graphics/gl_enums.h"
#include "core/log.h"

namespace ge {

bool Renderer::init() {
    if (!RenderCommand::init()) {
        return false;
    }
    RenderCommand::setDepthTest(true);
    RenderCommand::setClearColor(glm::vec4(0.1f, 0.1f, 0.12f, 1.0f));
    GE_LOG_INFO("Renderer initialized (forward path, OpenGL backend)");
    return true;
}

void Renderer::setClearColor(const glm::vec4& color) {
    RenderCommand::setClearColor(color);
}

void Renderer::clear() { RenderCommand::clear(); }

void Renderer::setViewport(std::uint32_t width, std::uint32_t height) {
    RenderCommand::setViewport(0, 0, static_cast<int>(width),
                               static_cast<int>(height));
}

void Renderer::submit(const Shader& shader, const VertexArray& vertexArray,
                      const glm::mat4& viewProjection, const glm::mat4& model) {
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
