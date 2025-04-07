// engine/include/core/application.h
#pragma once
#include "window.h"

class Application {
public:
    Application();
    virtual ~Application();

    void run();

protected:
    virtual void update(float deltaTime) = 0;
    virtual void render() = 0;

private:
    Window m_window;
    float m_lastFrameTime = 0.0f;
};
