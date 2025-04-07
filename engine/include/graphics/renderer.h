// engine/include/graphics/renderer.h
#pragma once
#include <memory>
#include "core/shader.h"
#include "mesh.h"
#include "texture.h"

class Renderer {
public:
    virtual ~Renderer() = default;
    static void init();
    static void shutdown();
    static void beginScene();
    static void endScene();
    static void sumbit(const std::shared_ptr<Shader>& shader, const std::shared_ptr<VertexArray>& vertexArray);
    static void setClearColor(const glm::vec4& color);

    virtual void clear(float r, float g, float b, float a) = 0;
    virtual void draw(const Mesh& mesh, const Shader& shader) = 0;
    virtual void setViewport(int x, int y, int width, int height) = 0;

private:
    struct SceneData {
        glm::mat4 ViewProjectionMatrix;
    };

    static SceneData* s_SceneData;
};
