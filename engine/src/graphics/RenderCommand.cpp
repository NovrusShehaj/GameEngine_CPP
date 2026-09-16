// engine/src/graphics/RenderCommand.cpp (PR-07)
#include "graphics/RenderCommand.h"
#include "graphics/gl_enums.h"
#include "graphics/gl_loader.h"
#include "core/log.h"

namespace ge {

bool RenderCommand::init() {
    if (!gl::isLoaded()) {
        GE_LOG_ERROR(
            "RenderCommand::init called before a successful gl::loadGL; GL "
            "calls will be no-ops with diagnostics");
        return false;
    }
    return true;
}

void RenderCommand::setClearColor(const glm::vec4& color) {
    gl::ClearColor(color.r, color.g, color.b, color.a);
}

void RenderCommand::clear() {
    gl::Clear(gl::GL_COLOR_BUFFER_BIT | gl::GL_DEPTH_BUFFER_BIT);
}

void RenderCommand::setViewport(int x, int y, int width, int height) {
    gl::Viewport(x, y, width, height);
}

void RenderCommand::setDepthTest(bool enabled) {
    if (enabled) {
        gl::Enable(gl::GL_DEPTH_TEST);
    } else {
        gl::Disable(gl::GL_DEPTH_TEST);
    }
}

void RenderCommand::setBlend(bool enabled) {
    if (enabled) {
        gl::Enable(gl::GL_BLEND);
        gl::BlendFunc(gl::GL_SRC_ALPHA, gl::GL_ONE_MINUS_SRC_ALPHA);
    } else {
        gl::Disable(gl::GL_BLEND);
    }
}

void RenderCommand::setLineWidth(float width) { gl::LineWidth(width); }

void RenderCommand::drawIndexed(const VertexArray& vertexArray) {
    vertexArray.bind();
    gl::DrawElements(gl::GL_TRIANGLES, vertexArray.indexCount(),
                     gl::GL_UNSIGNED_INT, nullptr);
}

} // namespace ge
