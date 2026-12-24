// engine/include/graphics/RenderCommand.h
// RenderCommand (PR-02/07): the draw-command facade. Every operation forwards
// to the single ge::gl backend wrapper set, so a future backend can be
// introduced behind this one seam without touching Renderer call sites.
// All declarations here have definitions in RenderCommand.cpp (PR-02).
#pragma once

#include "graphics/VertexArray.h"

#include <glm/glm.hpp>

#include <cstdint>

namespace ge
{

class RenderCommand
{
public:
    RenderCommand() = delete;

    // True when the GL loader is loaded; logs a diagnostic otherwise. Call
    // once after context creation.
    static bool init();

    static void setClearColor(const glm::vec4& color);
    static void clear();
    static void setViewport(int x, int y, int width, int height);

    static void setDepthTest(bool enabled);
    static void setBlend(bool enabled);
    static void setLineWidth(float width);

    // Issues an indexed draw with the currently bound shader and vertex array
    // state expected to be set up by the caller (Renderer::submit).
    static void drawIndexed(const VertexArray& vertexArray);
};

} // namespace ge
