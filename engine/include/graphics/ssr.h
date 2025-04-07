// engine/include/graphics/ssr.h
#pragma once
#include "render_pass.h"

class SSRPass : public RenderPass {
public:
    SSRPass(int width, int height);
    void execute(Scene& scene, const Camera& camera) override;

private:
    Framebuffer m_ssrBuffer;
    Shader m_ssrShader;
    GLuint m_brdfLUT;

    void generateBRDFLUT();
};
