#include "ssr.h"

void SSRPass::execute(Scene& scene, const Camera& camera) {
    m_ssrBuffer.bind();
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    m_ssrShader.use();

    // Bind GBuffer textures
    bindGBufferTextures();

    // Bind BRDF LUT
    glActiveTexture(GL_TEXTURE4);
    glBindTexture(GL_TEXTURE_2D, m_brdfLUT);

    // Set camera matrices
    m_ssrShader.setMat4("projection", camera.getProjection());
    m_ssrShader.setMat4("view", camera.getView());
    m_ssrShader.setVec3("cameraPos", camera.getPosition());

    // Render fullscreen quad
    renderQuad();

    m_ssrBuffer.unbind();
}
