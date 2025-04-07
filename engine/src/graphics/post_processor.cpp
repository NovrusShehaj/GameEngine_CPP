void PostProcessor::applyBloom() {
    // Brightness threshold pass
    m_bloomFBO.bind();
    glClear(GL_COLOR_BUFFER_BIT);

    Shader brightShader = ResourceManager::loadShader("shaders/brightness.threshold");
    brightShader.use();
    brightShader.setFloat("threshold", 1.0f);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, m_mainFBO.getColorTexture());

    renderQuad();
    m_bloomFBO.unbind();

    // Gaussian blur passes
    bool horizontal = true;
    Shader blurShader = ResourceManager::loadShader("shaders/blur");
    blurShader.use();

    for (unsigned int i = 0; i < 10; i++) {
        m_pingpongFBO[horizontal].bind();
        blurShader.setInt("horizontal", horizontal);

        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, i == 0 ? m_bloomFBO.getColorTexture()
                                          : m_pingpongFBO[!horizontal].getColorTexture());

        renderQuad();
        m_pingpongFBO[horizontal].unbind();
        horizontal = !horizontal;
    }

    // Combine bloom with original
    m_mainFBO.bind();
    Shader bloomShader = ResourceManager::loadShader("shaders/bloom.final");
    bloomShader.use();

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, m_mainFBO.getColorTexture());
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, m_pingpongFBO[!horizontal].getColorTexture());

    bloomShader.setFloat("bloomStrength", 0.04f);

    renderQuad();
    m_mainFBO.unbind();
}
