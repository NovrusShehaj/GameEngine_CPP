// engine/src/core/input.cpp (M1-13)
#include "core/input.h"

#include <algorithm>

namespace ge
{

void Input::onKeyPress(Key key)
{
    const std::size_t index = keyIndex(key);
    if (!m_keyDown[index]) {
        // Edge only on a real transition: holding a key (autorepeat) does not
        // re-fire "pressed" once per repeat.
        m_keyPressed[index] = true;
        m_step.keyPressed[index] = true;
    }
    m_keyDown[index] = true;
}

void Input::onKeyRelease(Key key)
{
    const std::size_t index = keyIndex(key);
    if (m_keyDown[index]) {
        m_keyReleased[index] = true;
        m_step.keyReleased[index] = true;
    }
    m_keyDown[index] = false;
}

void Input::onTextInput(std::uint32_t codepoint)
{
    // Encode one UTF-32 code point to UTF-8. Invalid code points are dropped.
    if (codepoint == 0 || codepoint > 0x10FFFF) {
        return;
    }
    const std::size_t textStart = m_text.size();
    if (codepoint < 0x80) {
        m_text.push_back(static_cast<char>(codepoint));
    } else if (codepoint < 0x800) {
        m_text.push_back(static_cast<char>(0xC0u | (codepoint >> 6u)));
        m_text.push_back(static_cast<char>(0x80u | (codepoint & 0x3Fu)));
    } else if (codepoint < 0x10000u) {
        m_text.push_back(static_cast<char>(0xE0u | (codepoint >> 12u)));
        m_text.push_back(static_cast<char>(0x80u | ((codepoint >> 6u) & 0x3Fu)));
        m_text.push_back(static_cast<char>(0x80u | (codepoint & 0x3Fu)));
    } else {
        m_text.push_back(static_cast<char>(0xF0u | (codepoint >> 18u)));
        m_text.push_back(static_cast<char>(0x80u | ((codepoint >> 12u) & 0x3Fu)));
        m_text.push_back(static_cast<char>(0x80u | ((codepoint >> 6u) & 0x3Fu)));
        m_text.push_back(static_cast<char>(0x80u | (codepoint & 0x3Fu)));
    }

    if (m_step.text.size() + (m_text.size() - textStart) <= kMaxStepTextBytes) {
        m_step.text.append(m_text, textStart, std::string::npos);
    }
}

void Input::onMouseButtonPress(MouseButton button)
{
    const std::size_t index = mouseIndex(button);
    if (!m_mouseDown[index]) {
        m_mousePressed[index] = true;
        m_step.mousePressed[index] = true;
    }
    m_mouseDown[index] = true;
}

void Input::onMouseButtonRelease(MouseButton button)
{
    const std::size_t index = mouseIndex(button);
    if (m_mouseDown[index]) {
        m_mouseReleased[index] = true;
        m_step.mouseReleased[index] = true;
    }
    m_mouseDown[index] = false;
}

void Input::onMouseMove(double x, double y)
{
    if (m_resyncMouse) {
        // First position after a capture change: the window library moved the
        // cursor, so this is a new reference point, not motion.
        m_resyncMouse = false;
        m_mousePosition = {x, y};
        return;
    }
    const double dx = x - m_mousePosition.first;
    const double dy = y - m_mousePosition.second;
    m_mouseDelta.first += dx;
    m_mouseDelta.second += dy;
    m_step.mouseDelta.first += dx;
    m_step.mouseDelta.second += dy;
    m_mousePosition = {x, y};
    if (m_cursorCaptured) {
        // Raw motion is delivered through this callback while captured (see
        // rawMouseDelta()). Nothing else fed onRawMouseMove, so a camera that
        // read raw motion never turned.
        onRawMouseMove(dx, dy);
    }
}

void Input::onMouseScroll(double dx, double dy)
{
    m_scrollDelta.first += dx;
    m_scrollDelta.second += dy;
    m_step.scrollDelta.first += dx;
    m_step.scrollDelta.second += dy;
}

void Input::onRawMouseMove(double dx, double dy)
{
    m_rawMouseDelta.first += dx;
    m_rawMouseDelta.second += dy;
    m_step.rawMouseDelta.first += dx;
    m_step.rawMouseDelta.second += dy;
}

void Input::newFrame()
{
    m_keyPressed.fill(false);
    m_keyReleased.fill(false);
    m_mousePressed.fill(false);
    m_mouseReleased.fill(false);
    m_mouseDelta = {0.0, 0.0};
    m_scrollDelta = {0.0, 0.0};
    m_rawMouseDelta = {0.0, 0.0};
    m_text.clear();
}

void Input::reset()
{
    m_keyDown.fill(false);
    m_mouseDown.fill(false);
    newFrame();
    m_step = StepState{};
}

void Input::beginFixedStep()
{
    m_inFixedStep = true;
}

void Input::endFixedStep()
{
    m_step = StepState{};
    m_inFixedStep = false;
}

bool Input::isKeyDown(Key key) const
{
    return m_keyDown[keyIndex(key)];
}

bool Input::isMouseButtonDown(MouseButton button) const
{
    return m_mouseDown[mouseIndex(button)];
}

bool Input::wasKeyPressed(Key key) const
{
    return (m_inFixedStep ? m_step.keyPressed : m_keyPressed)[keyIndex(key)];
}

bool Input::wasKeyReleased(Key key) const
{
    return (m_inFixedStep ? m_step.keyReleased : m_keyReleased)[keyIndex(key)];
}

bool Input::wasMouseButtonPressed(MouseButton button) const
{
    return (m_inFixedStep ? m_step.mousePressed : m_mousePressed)[mouseIndex(button)];
}

bool Input::wasMouseButtonReleased(MouseButton button) const
{
    return (m_inFixedStep ? m_step.mouseReleased : m_mouseReleased)[mouseIndex(button)];
}

void Input::requestCursorCapture(bool captured)
{
    m_captureRequest = captured;
}

std::pair<bool, bool> Input::consumeCaptureRequest()
{
    if (!m_captureRequest.has_value()) {
        return {false, m_cursorCaptured};
    }
    const bool requested = *m_captureRequest;
    m_captureRequest.reset();
    return {true, requested};
}

void Input::setCursorCaptured(bool captured)
{
    if (captured != m_cursorCaptured) {
        m_resyncMouse = true;
    }
    m_cursorCaptured = captured;
}

} // namespace ge
