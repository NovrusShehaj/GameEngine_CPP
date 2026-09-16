// engine/include/core/input.h
// Input (PR-10): a window-scoped polling service, not a process-global raw
// pointer. The public API is GLFW-free so game code and tests do not need
// GLFW headers; only window.cpp and input.cpp include GLFW.
#pragma once

#include <cstdint>
#include <utility>

namespace ge {

class Input {
public:
    Input() = default;

    // Attach to a native window handle (type-erased so callers stay
    // GLFW-free). Calling init while attached is a no-op that keeps the
    // current attachment.
    void init(void* nativeWindowHandle);
    void shutdown();

    bool isAttached() const { return m_window != nullptr; }

    // Polling queries. All return false/{0,0} when not attached.
    bool isKeyPressed(std::uint32_t keycode) const;
    bool isMouseButtonPressed(std::uint32_t button) const;
    std::pair<float, float> getMousePosition() const;

private:
    void* m_window = nullptr; // native GLFWwindow*, owned by Window (not Input)
};

} // namespace ge
