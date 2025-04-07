#pragma once
#include <glm/glm.hpp>

class RenderCommand {
public:
    static void init();
    static void setClearColor(const glm::vec4& color);
    static void clear();

    static void drawIndexed(const std::shared_ptr<class VertexArray>& vertexArray);

private:
    static std::unique_ptr<class RendererAPI> s_RendererAPI;

};
