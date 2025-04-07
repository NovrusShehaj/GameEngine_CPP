// engine/include/graphics/deferred_renderer.h
#pragma once
#include "renderer.h"
#include "framebuffer.h"

class DeferredRenderer : public Renderer {
public:
    DeferredRenderer(int width, int height);
    ~DeferredRenderer();

    void beginGeometryPass() override;
    void endGeometryPass() override;
    void lightingPass() override;
    void render() override;

private:
    Framebuffer m_gBuffer;
    Shader m_geometryPassShader;
    Shader m_lightingPassShader;

    // G-Buffer textures
    GLuint m_positionTexture;
    GLuint m_normalTexture;
    GLuint m_albedoSpecTexture;
};
