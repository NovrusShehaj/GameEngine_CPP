// engine/include/graphics/renderer.h
#pragma once
#include "shader.h"
#include "mesh.h"
#include "texture.h"

class Renderer {
public:
    virtual ~Renderer() = default;

    virtual void clear(float r, float g, float b, float a) = 0;
    virtual void draw(const Mesh& mesh, const Shader& shader) = 0;
    virtual void setViewport(int x, int y, int width, int height) = 0;
};
