// engine/include/graphics/renderer.h
// Renderer: a thin stateless facade over RenderCommand.
//
// Scene data (camera, transforms) is owned by the scene and passed in
// explicitly; the renderer owns no scene state. Every static here is safe to
// call with no current context: the loader no-ops with a diagnostic.
#pragma once

#include "graphics/RenderCommand.h"
#include "graphics/Shader.h"

#include <glm/glm.hpp>

#include <cstdint>

namespace ge
{

class Renderer
{
public:
    Renderer() = delete;

    // Prepares default GL state. Returns false when the GL loader has not
    // resolved its entry points; callers must treat that as fatal (M1-11).
    static bool init();
    // Releases renderer-owned GL state. Idempotent, so repeated init/shutdown
    // cycles neither leak nor operate on a dangling context (M1-03).
    static void shutdown();
    static bool isInitialized();

    static void setClearColor(const glm::vec4& color);
    static void clear();
    static void setViewport(std::uint32_t width, std::uint32_t height);

    // One draw call: binds the shader, uploads the view-projection and model
    // matrices, binds the vertex array and issues the indexed draw.
    static void submit(const Shader& shader, const VertexArray& vertexArray,
                       const glm::mat4& viewProjection, const glm::mat4& model);
};

} // namespace ge
