// engine/include/graphics/renderer.h
// Renderer (PR-02/07/11): a thin stateless facade over RenderCommand. Scene
// data (camera, transforms) is owned by the scene and passed in explicitly;
// the renderer never owns a static SceneData pointer.
//
// The public API spelling is `submit` (the previous `sumbit` typo is gone;
// PR-02 requires one public spelling per operation).
#pragma once

#include "graphics/RenderCommand.h"
#include "graphics/Shader.h"

#include <glm/glm.hpp>

#include <cstdint>

namespace ge {

class Renderer {
public:
    Renderer() = delete;

    // Returns true when the GL loader is ready; call once after context
    // creation. Sets initial GL state (depth test, clear color defaults).
    static bool init();
    static void setClearColor(const glm::vec4& color);
    static void clear();
    static void setViewport(std::uint32_t width, std::uint32_t height);

    // One draw call: binds the shader, uploads the view-projection and model
    // matrices, binds the vertex array and issues the indexed draw.
    static void submit(const Shader& shader, const VertexArray& vertexArray,
                       const glm::mat4& viewProjection, const glm::mat4& model);
};

} // namespace ge
