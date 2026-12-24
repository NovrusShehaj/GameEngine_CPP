// tests/input_tests.cpp
// Input state machine tests (M1-13). These drive Input with synthetic events,
// so they need no window, no display and no GL context.
#include "core/events.h"
#include "core/input.h"
#include "testing_framework.h"

using namespace ge;

TEST_CASE("held key reports down until released (M1-13)")
{
    Input input;
    CHECK(!input.isKeyDown(Key::W));

    input.onKeyPress(Key::W);
    CHECK(input.isKeyDown(Key::W));

    input.onKeyRelease(Key::W);
    CHECK(!input.isKeyDown(Key::W));
}

// The edge must fire exactly once: on the frame the transition happened.
TEST_CASE("pressed edge fires for exactly one frame (M1-13)")
{
    Input input;

    input.onKeyPress(Key::Space);
    CHECK(input.wasKeyPressed(Key::Space)); // same frame as the event

    input.newFrame();
    CHECK(!input.wasKeyPressed(Key::Space)); // cleared next frame
    CHECK(input.isKeyDown(Key::Space));      // still held
}

TEST_CASE("released edge fires for exactly one frame (M1-13)")
{
    Input input;
    input.onKeyPress(Key::A);
    input.newFrame();

    input.onKeyRelease(Key::A);
    CHECK(input.wasKeyReleased(Key::A));
    input.newFrame();
    CHECK(!input.wasKeyReleased(Key::A));
}

// Autorepeat must not re-fire the pressed edge while the key is held.
TEST_CASE("autorepeat does not re-fire the pressed edge (M1-13)")
{
    Input input;
    input.onKeyPress(Key::D);
    CHECK(input.wasKeyPressed(Key::D));
    input.newFrame();

    // A second press with no release in between is autorepeat.
    input.onKeyPress(Key::D);
    CHECK(!input.wasKeyPressed(Key::D));
}

TEST_CASE("mouse button edges and position tracking (M1-13)")
{
    Input input;
    input.onMouseMove(100.0, 50.0);
    CHECK(input.mousePosition().first == 100.0);
    CHECK(input.mousePosition().second == 50.0);
    CHECK(input.mouseDelta().first == 100.0); // delta from origin

    input.newFrame();
    input.onMouseMove(110.0, 60.0);
    CHECK(input.mouseDelta().first == 10.0);
    CHECK(input.mouseDelta().second == 10.0);

    input.onMouseButtonPress(MouseButton::Left);
    CHECK(input.isMouseButtonDown(MouseButton::Left));
    CHECK(input.wasMouseButtonPressed(MouseButton::Left));
    input.newFrame();
    CHECK(!input.wasMouseButtonPressed(MouseButton::Left));

    input.onMouseButtonRelease(MouseButton::Left);
    CHECK(input.wasMouseButtonReleased(MouseButton::Left));
    CHECK(!input.isMouseButtonDown(MouseButton::Left));
}

TEST_CASE("scroll and raw mouse accumulate within a frame (M1-13)")
{
    Input input;
    input.onMouseScroll(0.0, 1.0);
    input.onMouseScroll(0.0, 2.0);
    CHECK(input.scrollDelta().second == 3.0);

    input.onRawMouseMove(4.0, -2.0);
    input.onRawMouseMove(1.0, 1.0);
    CHECK(input.rawMouseDelta().first == 5.0);
    CHECK(input.rawMouseDelta().second == -1.0);

    input.newFrame();
    CHECK(input.scrollDelta().second == 0.0);
    CHECK(input.rawMouseDelta().first == 0.0);
}

TEST_CASE("text input accumulates as UTF-8 and clears per frame (M1-13)")
{
    Input input;
    input.onTextInput(static_cast<std::uint32_t>('h'));
    input.onTextInput(static_cast<std::uint32_t>('i'));
    CHECK(input.textInput() == "hi");

    input.newFrame();
    CHECK(input.textInput().empty());

    // A multi-byte code point is encoded, not truncated to one byte.
    input.onTextInput(0x00E9); // U+00E9 LATIN SMALL LETTER E WITH ACUTE
    CHECK(input.textInput().size() == 2);
}

// Losing focus must not leave a key stuck down, because its release event goes
// to whichever window has focus.
TEST_CASE("reset clears held state on focus loss (M1-13)")
{
    Input input;
    input.onKeyPress(Key::LeftShift);
    input.onMouseButtonPress(MouseButton::Right);
    CHECK(input.isKeyDown(Key::LeftShift));

    input.reset();
    CHECK(!input.isKeyDown(Key::LeftShift));
    CHECK(!input.isMouseButtonDown(MouseButton::Right));
    CHECK(!input.wasKeyPressed(Key::LeftShift));
}

TEST_CASE("cursor capture requests are consumed once (M1-13)")
{
    Input input;
    CHECK(!input.hasPendingCaptureRequest());

    input.requestCursorCapture(true);
    CHECK(input.hasPendingCaptureRequest());

    const auto first = input.consumeCaptureRequest();
    CHECK(first.first);
    CHECK(first.second);
    CHECK(!input.hasPendingCaptureRequest());

    const auto second = input.consumeCaptureRequest();
    CHECK(!second.first);
    CHECK(!second.second); // not captured yet: the platform has not confirmed

    input.setCursorCaptured(true);
    CHECK(input.isCursorCaptured());
}

// The engine must not leak window-library key codes into game code: Escape is
// a named enum value, not the literal 256 the demo used.
TEST_CASE("key codes translate from native values (M1-13)")
{
    CHECK(keyFromNativeCode(256) == Key::Escape);
    CHECK(keyFromNativeCode(65) == Key::A);
    CHECK(keyFromNativeCode(32) == Key::Space);
    CHECK(keyFromNativeCode(9999) == Key::Unknown);
    CHECK(mouseButtonFromNativeCode(0) == MouseButton::Left);
    CHECK(mouseButtonFromNativeCode(1) == MouseButton::Right);
    CHECK(modifiersFromNativeBits(1, 0, 0, 0, 0, 0) == kModShift);
    CHECK(modifiersFromNativeBits(1, 1, 0, 0, 0, 0) == (kModShift | kModControl));
}
