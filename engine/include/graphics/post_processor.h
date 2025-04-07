// engine/include/graphics/post_processor.h
#pragma once
#include "framebuffer.h"

class PostProcessor {
public:
    PostProcessor(int width, int height);
    ~PostProcessor();

    void begin();
    void end();

    void applyBloom();
    void applySSAO();
    void applyMotionBlur();
    void applyTonemapping();

    void renderToScreen();

private:
    Framebuffer m_mainFBO;
    Framebuffer m_bloomFBO;
    Framebuffer m_ssaoFBO;

    Shader m_bloomShader;
    Shader m_ssaoShader;
    Shader m_motionBlurShader;
    Shader m_tonemapShader;

    GLuint m_quadVAO;

    void initShaders();
    void renderQuad();
};
