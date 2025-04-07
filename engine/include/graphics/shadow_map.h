// engine/include/graphics/shadow_map.h
#pragma once
#include "framebuffer.h"

class ShadowMap {
public:
    ShadowMap(int width, int height);
    ~ShadowMap();

    void beginDirectionalShadowPass(const glm::mat4& lightSpaceMatrix);
    void endDirectionalShadowPass();

    void bindDepthTexture(GLuint slot);

    const glm::mat4& getLightSpaceMatrix() const { return m_lightSpaceMatrix; }

private:
    Framebuffer m_fbo;
    GLuint m_depthTexture;
    int m_width, m_height;
    glm::mat4 m_lightSpaceMatrix;
    Shader m_shadowShader;
};
