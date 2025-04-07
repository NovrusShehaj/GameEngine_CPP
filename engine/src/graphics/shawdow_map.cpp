ShadowMap::ShadowMap(int width, int height) : m_width(width), m_height(height) {
    glGenTextures(1, &m_depthTexture);
    glBindTexture(GL_TEXTURE_2D, m_depthTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT,
                 width, height, 0, GL_DEPTH_COMPONENT, GL_FLOAT, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER);
    float borderColor[] = { 1.0f, 1.0f, 1.0f, 1.0f };
    glTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR, borderColor);

    m_fbo.create();
    m_fbo.bind();
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, m_depthTexture, 0);
    glDrawBuffer(GL_NONE);
    glReadBuffer(GL_NONE);
    m_fbo.unbind();

    m_shadowShader.loadFromFile("shaders/shadow.vert", "shaders/shadow.frag");
}

void ShadowMap::beginDirectionalShadowPass(const glm::mat4& lightSpaceMatrix) {
    m_lightSpaceMatrix = lightSpaceMatrix;

    glViewport(0, 0, m_width, m_height);
    m_fbo.bind();
    glClear(GL_DEPTH_BUFFER_BIT);
    m_shadowShader.use();
    m_shadowShader.setMat4("lightSpaceMatrix", m_lightSpaceMatrix);

    glCullFace(GL_FRONT); // Prevent peter-panning
}
