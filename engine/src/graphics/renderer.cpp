#include "graphics/renderer.h"
#include "core/render_command.h"
#include "graphics/gl_utils.h"

Renderer::SceneData* Renderer::s_SceneData = nullptr;

void Renderer::init() {
    s_SceneData = new SceneData();
    RenderCommand::init();
}

void Renderer::shutdown() {
    delete s_SceneData;
}

void Renderer::beginScene() {
    // Set up view/projections matrices
}

void Renderer::endScene() {
    // Finalize Rendering
}

void Renderer::sumbit(const std::shared_ptr<Shader>& shader,const std::shared_ptr<VertexArray>& vertexArray) {

    shader->bind();
    vertexArray->bind();
    RenderCommand::drawIndexed(vertexArray);
}

void Renderer::setClearColor(const glm::vec4& color) {
    RenderCommand::setClearColor(color);
}


void Renderer::clear(float r, float g, float b, float a) {
    glClearColor(r, g, b, a);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
}

void Renderer::draw(const Mesh& mesh, const Shader& shader) {
    shader.use();
    mesh.bind();
    glDrawElements(GL_TRIANGLES, mesh.getIndexCount(), GL_UNSIGNED_INT, 0);
}
