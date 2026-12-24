// engine/include/core/input.h
// Input: a window-scoped input service (M1-13).
//
// Two complementary APIs over the same state:
//  - Polling (`isKeyDown`, `mousePosition`) for continuous actions.
//  - Edge queries (`wasKeyPressed`, `wasKeyReleased`) and per-frame deltas.
//
// Edges, deltas and text are tracked for two consumers. Outside a fixed step
// they cover one rendered frame and are cleared by newFrame(), which the
// application calls once per frame after dispatching. Inside a fixed step
// (FixedStepScope, opened by Application around each update()) they cover
// everything since the previous fixed step ended. A frame can run no fixed
// update (rendering faster than the simulation rate) or several (catch-up);
// with per-frame edges alone, the first case lost presses before any update
// saw them and the second reported the same press to every update.
//
// State is fed by the platform layer from native callbacks, not by calling
// back into the window library, so tests drive it with synthetic events and no
// window exists.
#pragma once

#include "core/events.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>

namespace ge
{

class Input
{
public:
    static constexpr std::size_t kKeyCount = 512;
    static constexpr std::size_t kMouseButtonCount = 8;

    Input() = default;

    // --- State feed (platform layer / tests) -------------------------------
    void onKeyPress(Key key);
    void onKeyRelease(Key key);
    void onTextInput(std::uint32_t codepoint);
    void onMouseButtonPress(MouseButton button);
    void onMouseButtonRelease(MouseButton button);
    void onMouseMove(double x, double y);
    void onMouseScroll(double dx, double dy);
    void onRawMouseMove(double dx, double dy);

    // Clears per-frame edges, scroll deltas and accumulated text. Called once
    // per frame *after* the frame's listeners have run.
    void newFrame();

    // Clears everything, including held state. Called on focus loss so a key
    // released while unfocused cannot stay "down" forever.
    void reset();

    // --- Fixed-step consumption (Application) -----------------------------
    // While a fixed step is open, edge, delta and text queries report what
    // happened since the previous fixed step ended. Closing it consumes that
    // state, so the next fixed step in the same frame starts empty.
    void beginFixedStep();
    void endFixedStep();
    bool inFixedStep() const
    {
        return m_inFixedStep;
    }

    // Opens a fixed step for its lifetime; closes it on every exit path.
    class FixedStepScope
    {
    public:
        explicit FixedStepScope(Input& input) : m_input(input)
        {
            m_input.beginFixedStep();
        }
        ~FixedStepScope()
        {
            m_input.endFixedStep();
        }
        FixedStepScope(const FixedStepScope&) = delete;
        FixedStepScope& operator=(const FixedStepScope&) = delete;

    private:
        Input& m_input;
    };

    // --- Polling ----------------------------------------------------------
    bool isKeyDown(Key key) const;
    bool isMouseButtonDown(MouseButton button) const;
    bool wasKeyPressed(Key key) const;
    bool wasKeyReleased(Key key) const;
    bool wasMouseButtonPressed(MouseButton button) const;
    bool wasMouseButtonReleased(MouseButton button) const;

    std::pair<double, double> mousePosition() const
    {
        return m_mousePosition;
    }
    std::pair<double, double> mouseDelta() const
    {
        return m_inFixedStep ? m_step.mouseDelta : m_mouseDelta;
    }
    std::pair<double, double> scrollDelta() const
    {
        return m_inFixedStep ? m_step.scrollDelta : m_scrollDelta;
    }
    // Unaccelerated motion while the cursor is captured. GLFW has no separate
    // raw-motion callback: with GLFW_RAW_MOUSE_MOTION enabled, raw motion
    // arrives through the cursor-position callback while the cursor is
    // disabled, so onMouseMove() reports captured motion here as well as in
    // mouseDelta(). onRawMouseMove() remains for platforms that deliver raw
    // motion separately.
    std::pair<double, double> rawMouseDelta() const
    {
        return m_inFixedStep ? m_step.rawMouseDelta : m_rawMouseDelta;
    }

    // Text typed since the last newFrame() (or, inside a fixed step, since the
    // previous fixed step), in event order.
    const std::string& textInput() const
    {
        return m_inFixedStep ? m_step.text : m_text;
    }

    // --- Cursor capture (FPS mouse look) ----------------------------------
    // The platform layer applies the request to the native window and reports
    // the resulting state through setCursorCaptured after it succeeds.
    bool isCursorCaptured() const
    {
        return m_cursorCaptured;
    }
    void requestCursorCapture(bool captured);
    bool hasPendingCaptureRequest() const
    {
        return m_captureRequest.has_value();
    }
    std::pair<bool, bool> consumeCaptureRequest();
    void setCursorCaptured(bool captured);

private:
    static std::size_t keyIndex(Key key)
    {
        const auto index = static_cast<std::size_t>(key);
        return index < kKeyCount ? index : 0;
    }
    static std::size_t mouseIndex(MouseButton button)
    {
        const auto index = static_cast<std::size_t>(button);
        return index < kMouseButtonCount ? index : 0;
    }

    std::array<bool, kKeyCount> m_keyDown{};
    std::array<bool, kKeyCount> m_keyPressed{};
    std::array<bool, kKeyCount> m_keyReleased{};
    std::array<bool, kMouseButtonCount> m_mouseDown{};
    std::array<bool, kMouseButtonCount> m_mousePressed{};
    std::array<bool, kMouseButtonCount> m_mouseReleased{};

    std::pair<double, double> m_mousePosition{0.0, 0.0};
    std::pair<double, double> m_mouseDelta{0.0, 0.0};
    std::pair<double, double> m_scrollDelta{0.0, 0.0};
    std::pair<double, double> m_rawMouseDelta{0.0, 0.0};
    // Set when capture changes. Disabling or restoring the cursor moves it, so
    // the next position becomes the new reference instead of a delta.
    bool m_resyncMouse = false;

    std::string m_text;

    // The same edges, deltas and text, accumulated since the last fixed step.
    struct StepState {
        std::array<bool, kKeyCount> keyPressed{};
        std::array<bool, kKeyCount> keyReleased{};
        std::array<bool, kMouseButtonCount> mousePressed{};
        std::array<bool, kMouseButtonCount> mouseReleased{};
        std::pair<double, double> mouseDelta{0.0, 0.0};
        std::pair<double, double> scrollDelta{0.0, 0.0};
        std::pair<double, double> rawMouseDelta{0.0, 0.0};
        std::string text;
    };
    // Text kept for a fixed step is capped so a long run of frames without an
    // update cannot grow it without bound.
    static constexpr std::size_t kMaxStepTextBytes = 4096;
    StepState m_step;
    bool m_inFixedStep = false;

    bool m_cursorCaptured = false;
    std::optional<bool> m_captureRequest;
};

} // namespace ge
