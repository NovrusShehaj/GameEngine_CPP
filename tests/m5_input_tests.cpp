// tests/m5_input_tests.cpp
// M5-03: input v2 — action/axis mapping, rebinding, gamepad, contexts,
// sensitivity curves.
//
// The mapping layer reads an injected InputDeviceState, so every test here runs
// with no window and no gamepad attached, which is the same configuration the
// headless server uses (D-10).
#include "core/input_mapping.h"

#include "testing_framework.h"

#include <algorithm>
#include <cmath>
#include <limits>

using namespace ge;

namespace
{

// Builds a device snapshot with the given keys held.
InputDeviceState withKeys(std::initializer_list<Key> keys)
{
    InputDeviceState devices;
    for (Key key : keys) {
        devices.keys[static_cast<std::size_t>(key)] = true;
    }
    return devices;
}

InputDeviceState withMouse(std::initializer_list<MouseButton> buttons)
{
    InputDeviceState devices;
    for (MouseButton button : buttons) {
        devices.mouseButtons[static_cast<std::size_t>(button)] = true;
    }
    return devices;
}

InputDeviceState withPadButton(GamepadButton button)
{
    InputDeviceState devices;
    devices.gamepadConnected = true;
    devices.gamepadButtons[static_cast<std::size_t>(button)] = true;
    return devices;
}

InputDeviceState withPadAxis(GamepadAxis axis, float value)
{
    InputDeviceState devices;
    devices.gamepadConnected = true;
    devices.gamepadAxes[static_cast<std::size_t>(axis)] = value;
    return devices;
}

constexpr float kStep = 1.0f / 60.0f;

} // namespace

// ---------------------------------------------------------------------------
// Actions
// ---------------------------------------------------------------------------
TEST_CASE("m5-03 an action reports held, pressed and released edges")
{
    InputMapping mapping;
    mapping.pushContext("Gameplay");
    mapping.bindAction("Fire", {InputSource::mouse(MouseButton::Left)});

    // Frame 1: nothing held.
    mapping.update(InputDeviceState{}, kStep);
    CHECK(!mapping.action("Fire").held);
    CHECK(!mapping.action("Fire").pressed);
    CHECK(!mapping.action("Fire").released);

    // Frame 2: pressed.
    mapping.update(withMouse({MouseButton::Left}), kStep);
    CHECK(mapping.action("Fire").held);
    CHECK(mapping.action("Fire").pressed);
    CHECK(!mapping.action("Fire").released);

    // Frame 3: still held, no new press edge.
    mapping.update(withMouse({MouseButton::Left}), kStep);
    CHECK(mapping.action("Fire").held);
    CHECK(!mapping.action("Fire").pressed);
    CHECK(!mapping.action("Fire").released);

    // Frame 4: released.
    mapping.update(InputDeviceState{}, kStep);
    CHECK(!mapping.action("Fire").held);
    CHECK(!mapping.action("Fire").pressed);
    CHECK(mapping.action("Fire").released);

    // Frame 5: nothing, no repeated release edge.
    mapping.update(InputDeviceState{}, kStep);
    CHECK(!mapping.action("Fire").released);
}

TEST_CASE("m5-03 an unknown action reads as a zeroed state")
{
    InputMapping mapping;
    mapping.update(InputDeviceState{}, kStep);
    CHECK(!mapping.action("DoesNotExist").held);
    CHECK(!mapping.action("DoesNotExist").pressed);
    CHECK(std::abs(mapping.axis("DoesNotExist")) < 1e-6f);
}

TEST_CASE("m5-03 heldSeconds accumulates while an action is held")
{
    InputMapping mapping;
    mapping.pushContext("Gameplay");
    mapping.bindAction("Fire", {InputSource::mouse(MouseButton::Left)});
    for (int i = 0; i < 30; ++i) {
        mapping.update(withMouse({MouseButton::Left}), kStep);
    }
    CHECK(std::abs(mapping.action("Fire").heldSeconds - 0.5f) < 0.02f);
    mapping.update(InputDeviceState{}, kStep);
    CHECK(std::abs(mapping.action("Fire").heldSeconds) < 1e-6f);
}

TEST_CASE("m5-03 an action with several sources is held when any is held")
{
    InputMapping mapping;
    mapping.pushContext("Gameplay");
    mapping.bindAction("Jump", {InputSource::key(Key::Space),
                                InputSource::gamepadButton(
                                    static_cast<std::uint8_t>(GamepadButton::A))});

    mapping.update(withKeys({Key::Space}), kStep);
    CHECK(mapping.action("Jump").held);

    mapping.update(withPadButton(GamepadButton::A), kStep);
    CHECK(mapping.action("Jump").held);
    // Switching source mid-hold is not a new press edge: the action never went
    // up, so a player switching from key to pad does not double-jump.
    CHECK(!mapping.action("Jump").pressed);

    mapping.update(InputDeviceState{}, kStep);
    CHECK(!mapping.action("Jump").held);
}

// ---------------------------------------------------------------------------
// Axes
// ---------------------------------------------------------------------------
TEST_CASE("m5-03 a keyboard axis pair produces -1, 0 and +1")
{
    InputMapping mapping;
    mapping.pushContext("Gameplay");
    mapping.bindAxis("MoveForward", {InputSource::key(Key::W)}, {InputSource::key(Key::S)});

    mapping.update(withKeys({Key::W}), kStep);
    CHECK(std::abs(mapping.axis("MoveForward") - 1.0f) < 1e-5f);

    mapping.update(withKeys({Key::S}), kStep);
    CHECK(std::abs(mapping.axis("MoveForward") + 1.0f) < 1e-5f);

    mapping.update(InputDeviceState{}, kStep);
    CHECK(std::abs(mapping.axis("MoveForward")) < 1e-5f);

    // Both pressed at once cancels rather than picking one.
    mapping.update(withKeys({Key::W, Key::S}), kStep);
    CHECK(std::abs(mapping.axis("MoveForward")) < 1e-5f);
}

TEST_CASE("m5-03 an analog axis passes the stick value through")
{
    InputMapping mapping;
    mapping.pushContext("Gameplay");
    mapping.bindAnalogAxis("LookX",
                           InputSource::gamepadAxis(
                               static_cast<std::uint8_t>(GamepadAxis::RightX), 1));

    mapping.update(withPadAxis(GamepadAxis::RightX, 0.5f), kStep);
    CHECK(std::abs(mapping.axis("LookX") - 0.5f) < 1e-4f);

    mapping.update(withPadAxis(GamepadAxis::RightX, -0.25f), kStep);
    CHECK(std::abs(mapping.axis("LookX") + 0.25f) < 1e-4f);

    // A disconnected pad reads zero, not a stale value.
    mapping.update(InputDeviceState{}, kStep);
    CHECK(std::abs(mapping.axis("LookX")) < 1e-5f);
}

TEST_CASE("m5-03 a gamepad axis direction works as a button")
{
    InputMapping mapping;
    mapping.pushContext("Gameplay");
    mapping.bindAction("ThrottleUp",
                       {InputSource::gamepadAxis(
                           static_cast<std::uint8_t>(GamepadAxis::LeftY), -1)});

    // Pushing the stick up (negative Y in the standard mapping) presses it.
    mapping.update(withPadAxis(GamepadAxis::LeftY, -0.9f), kStep);
    CHECK(mapping.action("ThrottleUp").held);

    // Pushing it the other way does not.
    mapping.update(withPadAxis(GamepadAxis::LeftY, 0.9f), kStep);
    CHECK(!mapping.action("ThrottleUp").held);

    // Neither does a small deflection.
    mapping.update(withPadAxis(GamepadAxis::LeftY, -0.2f), kStep);
    CHECK(!mapping.action("ThrottleUp").held);
}

// ---------------------------------------------------------------------------
// Sensitivity curves
// ---------------------------------------------------------------------------
TEST_CASE("m5-03 an axis deadzone zeroes the centre and rescales the rest")
{
    AxisCurve curve;
    curve.deadzone = 0.2f;

    CHECK(std::abs(curve.apply(0.0f)) < 1e-6f);
    CHECK(std::abs(curve.apply(0.1f)) < 1e-6f);
    CHECK(std::abs(curve.apply(-0.15f)) < 1e-6f);
    // At the deadzone edge the output is still 0; at full deflection it is 1.
    CHECK(std::abs(curve.apply(0.2f)) < 1e-6f);
    CHECK(std::abs(curve.apply(1.0f) - 1.0f) < 1e-6f);
    // Halfway through the live range is 0.5, not 0.4: the range is rescaled.
    CHECK(std::abs(curve.apply(0.6f) - 0.5f) < 1e-5f);
    // Sign is preserved.
    CHECK(std::abs(curve.apply(-1.0f) + 1.0f) < 1e-6f);
}

TEST_CASE("m5-03 an exponential curve gives finer control near the centre")
{
    AxisCurve linear;
    AxisCurve exponential;
    exponential.kind = AxisCurve::Kind::Exponential;
    exponential.exponent = 2.0f;

    // At half deflection the squared curve is a quarter, which is the whole
    // point: small stick movements move the camera less.
    CHECK(std::abs(linear.apply(0.5f) - 0.5f) < 1e-6f);
    CHECK(std::abs(exponential.apply(0.5f) - 0.25f) < 1e-6f);
    // Full deflection is unchanged.
    CHECK(std::abs(exponential.apply(1.0f) - 1.0f) < 1e-6f);
    // And the sign is preserved on the negative side.
    CHECK(std::abs(exponential.apply(-0.5f) + 0.25f) < 1e-6f);
}

TEST_CASE("m5-03 a one-sided curve clamps to [0, 1]")
{
    AxisCurve trigger;
    trigger.bidirectional = false;
    CHECK(std::abs(trigger.apply(-0.5f)) < 1e-6f);
    CHECK(std::abs(trigger.apply(0.5f) - 0.5f) < 1e-6f);
    CHECK(std::abs(trigger.apply(2.0f) - 1.0f) < 1e-6f);
}

TEST_CASE("m5-03 a curve scale multiplies the result")
{
    AxisCurve curve;
    curve.scale = 0.5f;
    CHECK(std::abs(curve.apply(1.0f) - 0.5f) < 1e-6f);
    CHECK(std::abs(curve.apply(-1.0f) + 0.5f) < 1e-6f);
}

TEST_CASE("m5-03 a non-finite axis value reads as zero")
{
    AxisCurve curve;
    CHECK(std::abs(curve.apply(std::nanf(""))) < 1e-6f);
    CHECK(std::abs(curve.apply(std::numeric_limits<float>::infinity())) < 1e-6f);
}

// ---------------------------------------------------------------------------
// Contexts
// ---------------------------------------------------------------------------
TEST_CASE("m5-03 a context gates its bindings")
{
    InputMapping mapping;
    mapping.bindAction("Pause", {InputSource::key(Key::Escape)});
    mapping.bindAction("MenuBack", {InputSource::key(Key::Escape)}, "Menu");

    // Only Gameplay is active: Escape is Pause, not MenuBack.
    mapping.pushContext("Gameplay");
    mapping.update(withKeys({Key::Escape}), kStep);
    CHECK(mapping.action("Pause").held);
    CHECK(!mapping.action("MenuBack").held);

    // Push Menu: both are active, so both fire. That is deliberate: a menu
    // layered over gameplay still lets the player pause.
    mapping.pushContext("Menu");
    mapping.update(withKeys({Key::Escape}), kStep);
    CHECK(mapping.action("Pause").held);
    CHECK(mapping.action("MenuBack").held);

    // Popping Menu leaves only Gameplay.
    mapping.popContext("Menu");
    mapping.update(withKeys({Key::Escape}), kStep);
    CHECK(mapping.action("Pause").held);
    CHECK(!mapping.action("MenuBack").held);
}

TEST_CASE("m5-03 an action whose context is popped reports released")
{
    InputMapping mapping;
    mapping.bindAction("MenuAccept", {InputSource::key(Key::Enter)}, "Menu");
    mapping.pushContext("Menu");

    mapping.update(withKeys({Key::Enter}), kStep);
    REQUIRE(mapping.action("MenuAccept").held);

    // Popping the context while the key is still down must not leave the action
    // stuck held: a menu closing while the player holds Enter would otherwise
    // fire the action forever.
    mapping.popContext("Menu");
    mapping.update(withKeys({Key::Enter}), kStep);
    CHECK(!mapping.action("MenuAccept").held);
    CHECK(mapping.action("MenuAccept").released);
}

TEST_CASE("m5-03 pushing the same context twice does not duplicate it")
{
    InputMapping mapping;
    mapping.pushContext("Gameplay");
    mapping.pushContext("Menu");
    mapping.pushContext("Gameplay");
    CHECK(mapping.activeContexts().size() == 2);
    // Gameplay is now on top, because re-pushing moves it there.
    CHECK(mapping.activeContexts().back() == "Gameplay");
    CHECK(mapping.isContextActive("Menu"));
}

TEST_CASE("m5-03 clearing contexts deactivates every gated binding")
{
    InputMapping mapping;
    mapping.bindAction("MenuUp", {InputSource::key(Key::Up)}, "Menu");
    mapping.pushContext("Menu");
    mapping.update(withKeys({Key::Up}), kStep);
    REQUIRE(mapping.action("MenuUp").held);

    mapping.clearContexts();
    mapping.update(withKeys({Key::Up}), kStep);
    CHECK(!mapping.action("MenuUp").held);
}

// ---------------------------------------------------------------------------
// Rebinding
// ---------------------------------------------------------------------------
TEST_CASE("m5-03 rebinding an action replaces its sources")
{
    InputMapping mapping;
    mapping.pushContext("Gameplay");
    mapping.bindAction("Jump", {InputSource::key(Key::Space)});
    mapping.update(withKeys({Key::Space}), kStep);
    REQUIRE(mapping.action("Jump").held);

    // Rebind to F.
    mapping.bindAction("Jump", {InputSource::key(Key::F)});
    mapping.update(withKeys({Key::Space}), kStep);
    CHECK(!mapping.action("Jump").held);
    mapping.update(withKeys({Key::F}), kStep);
    CHECK(mapping.action("Jump").held);
}

TEST_CASE("m5-03 unbinding a source removes it from every action and axis")
{
    InputMapping mapping;
    mapping.pushContext("Gameplay");
    mapping.bindAction("Jump", {InputSource::key(Key::Space), InputSource::key(Key::F)});
    mapping.bindAxis("MoveForward", {InputSource::key(Key::W)}, {InputSource::key(Key::S)});

    mapping.unbindSource(InputSource::key(Key::Space));
    mapping.unbindSource(InputSource::key(Key::W));

    mapping.update(withKeys({Key::Space, Key::W}), kStep);
    CHECK(!mapping.action("Jump").held);
    CHECK(std::abs(mapping.axis("MoveForward")) < 1e-5f);

    // The other sources still work.
    mapping.update(withKeys({Key::F}), kStep);
    CHECK(mapping.action("Jump").held);
    mapping.update(withKeys({Key::S}), kStep);
    CHECK(std::abs(mapping.axis("MoveForward") + 1.0f) < 1e-5f);
}

TEST_CASE("m5-03 unbinding an action or axis removes it entirely")
{
    InputMapping mapping;
    mapping.pushContext("Gameplay");
    mapping.bindAction("Jump", {InputSource::key(Key::Space)});
    mapping.bindAxis("MoveForward", {InputSource::key(Key::W)}, {InputSource::key(Key::S)});

    mapping.unbindAction("Jump");
    mapping.unbindAxis("MoveForward");

    mapping.update(withKeys({Key::Space, Key::W}), kStep);
    CHECK(!mapping.action("Jump").held);
    CHECK(std::abs(mapping.axis("MoveForward")) < 1e-5f);

    const std::vector<std::string> actions = mapping.actionNames();
    CHECK(std::find(actions.begin(), actions.end(), "Jump") == actions.end());
    const std::vector<std::string> axes = mapping.axisNames();
    CHECK(std::find(axes.begin(), axes.end(), "MoveForward") == axes.end());
}

// ---------------------------------------------------------------------------
// Serialization
// ---------------------------------------------------------------------------
TEST_CASE("m5-03 a mapping round-trips through serialize and deserialize")
{
    InputMapping original;
    original.bindAction("Jump", {InputSource::key(Key::Space),
                                 InputSource::gamepadButton(
                                     static_cast<std::uint8_t>(GamepadButton::A))});
    original.bindAction("Fire", {InputSource::mouse(MouseButton::Left)});
    original.bindAxis("MoveForward", {InputSource::key(Key::W)}, {InputSource::key(Key::S)});
    AxisCurve curve;
    curve.kind = AxisCurve::Kind::Power;
    curve.deadzone = 0.2f;
    curve.exponent = 2.5f;
    original.bindAnalogAxis("LookX",
                            InputSource::gamepadAxis(
                                static_cast<std::uint8_t>(GamepadAxis::RightX), 1),
                            curve);

    const std::string text = original.serialize();
    CHECK(!text.empty());

    InputMapping restored;
    restored.pushContext("Gameplay");
    std::string error;
    REQUIRE(restored.deserialize(text, &error));
    CHECK(error.empty());

    // The restored mapping behaves identically.
    restored.update(withKeys({Key::Space}), kStep);
    CHECK(restored.action("Jump").held);
    restored.update(withMouse({MouseButton::Left}), kStep);
    CHECK(restored.action("Fire").held);
    restored.update(withKeys({Key::S}), kStep);
    CHECK(std::abs(restored.axis("MoveForward") + 1.0f) < 1e-5f);
    restored.update(withPadAxis(GamepadAxis::RightX, 0.5f), kStep);
    // 0.5 through a 0.2 deadzone and a 2.5 power curve.
    const float expected = std::pow((0.5f - 0.2f) / 0.8f, 2.5f);
    CHECK(std::abs(restored.axis("LookX") - expected) < 1e-4f);

    // And serializing again reproduces the same text.
    CHECK(restored.serialize() == text);
}

TEST_CASE("m5-03 deserialize rejects malformed input without changing the mapping")
{
    InputMapping mapping;
    mapping.bindAction("Jump", {InputSource::key(Key::Space)});
    const std::string before = mapping.serialize();

    std::string error;
    CHECK(!mapping.deserialize("not an input file\n", &error));
    CHECK(!error.empty());
    CHECK(mapping.serialize() == before);

    // A bad source name is rejected too.
    error.clear();
    CHECK(!mapping.deserialize("ge.input v1\naction Jump Gameplay Bogus99\n", &error));
    CHECK(!error.empty());
    CHECK(mapping.serialize() == before);

    // A truncated axis record is rejected.
    error.clear();
    CHECK(!mapping.deserialize("ge.input v1\naxis MoveForward Gameplay 0 0 2 1 1 1\n", &error));
    CHECK(!error.empty());
    CHECK(mapping.serialize() == before);
}

TEST_CASE("m5-03 source names round-trip through the parser")
{
    const std::vector<InputSource> sources = {
        InputSource::key(Key::Space),
        InputSource::key(Key::F1),
        InputSource::mouse(MouseButton::Right),
        InputSource::gamepadButton(static_cast<std::uint8_t>(GamepadButton::Start)),
        InputSource::gamepadAxis(static_cast<std::uint8_t>(GamepadAxis::LeftY), -1),
        InputSource::gamepadAxis(static_cast<std::uint8_t>(GamepadAxis::RightTrigger), 1),
    };
    for (const InputSource& source : sources) {
        const std::string name = InputMapping::sourceName(source);
        const InputSource parsed = InputMapping::sourceFromName(name);
        CHECK(parsed == source);
    }

    // Garbage parses to an invalid source rather than something plausible.
    CHECK(!InputMapping::sourceFromName("").valid());
    CHECK(!InputMapping::sourceFromName("Nope").valid());
    CHECK(!InputMapping::sourceFromName("Key").valid());
    CHECK(!InputMapping::sourceFromName("Key12x").valid());
    CHECK(!InputMapping::sourceFromName("PadAxis3").valid());
    CHECK(!InputMapping::sourceFromName("PadAxis3*").valid());
}

// ---------------------------------------------------------------------------
// Look sensitivity
// ---------------------------------------------------------------------------
TEST_CASE("m5-03 mouse look is scaled by sensitivity and can be inverted")
{
    InputMapping mapping;
    mapping.setLookSensitivity(0.01f);

    InputDeviceState devices;
    devices.mouseDeltaX = 100.0;
    devices.mouseDeltaY = 50.0;
    mapping.update(devices, kStep);

    CHECK(std::abs(mapping.lookDelta().x - 1.0f) < 1e-4f);
    CHECK(std::abs(mapping.lookDelta().y - 0.5f) < 1e-4f);

    // A higher sensitivity scales proportionally.
    mapping.setLookSensitivity(0.02f);
    mapping.update(devices, kStep);
    CHECK(std::abs(mapping.lookDelta().x - 2.0f) < 1e-4f);

    // Inverting flips only the vertical axis.
    mapping.setInvertLookY(true);
    mapping.update(devices, kStep);
    CHECK(std::abs(mapping.lookDelta().x - 2.0f) < 1e-4f);
    CHECK(std::abs(mapping.lookDelta().y + 1.0f) < 1e-4f);
}

TEST_CASE("m5-03 a gamepad stick contributes to look at a frame-rate independent rate")
{
    InputMapping mapping;
    mapping.setLookSensitivity(0.0f); // isolate the stick contribution

    InputDeviceState devices = withPadAxis(GamepadAxis::RightX, 1.0f);
    mapping.update(devices, 1.0f / 60.0f);
    const float at60 = mapping.lookDelta().x;

    mapping.update(devices, 1.0f / 30.0f);
    const float at30 = mapping.lookDelta().x;

    // A full-deflection stick over twice the time turns twice as far.
    CHECK(at60 > 0.0f);
    CHECK(std::abs(at30 - at60 * 2.0f) < 1e-3f);
}

// ---------------------------------------------------------------------------
// Default shooter mapping
// ---------------------------------------------------------------------------
TEST_CASE("m5-03 the default shooter mapping binds the expected actions")
{
    InputMapping mapping = makeDefaultShooterMapping();

    const std::vector<std::string> actions = mapping.actionNames();
    for (const char* expected : {"Jump", "Crouch", "Sprint", "Fire", "AltFire", "Reload",
                                 "Interact", "Weapon1", "Weapon2", "Weapon3", "Pause"}) {
        CHECK(std::find(actions.begin(), actions.end(), expected) != actions.end());
    }
    const std::vector<std::string> axes = mapping.axisNames();
    for (const char* expected : {"MoveForward", "MoveRight", "LookYaw", "LookPitch"}) {
        CHECK(std::find(axes.begin(), axes.end(), expected) != axes.end());
    }

    // Gameplay is active by default, so WASD and mouse work immediately.
    mapping.update(withKeys({Key::W}), kStep);
    CHECK(std::abs(mapping.axis("MoveForward") - 1.0f) < 1e-5f);
    mapping.update(withMouse({MouseButton::Left}), kStep);
    CHECK(mapping.action("Fire").held);
    mapping.update(withKeys({Key::Space}), kStep);
    CHECK(mapping.action("Jump").held);

    // And the gamepad drives the same actions.
    mapping.update(withPadButton(GamepadButton::A), kStep);
    CHECK(mapping.action("Jump").held);
    mapping.update(withPadAxis(GamepadAxis::LeftY, -1.0f), kStep);
    CHECK(mapping.axis("MoveForward") > 0.9f);
    mapping.update(withPadAxis(GamepadAxis::RightTrigger, 1.0f), kStep);
    CHECK(mapping.action("Fire").held);
}

TEST_CASE("m5-03 the default mapping's menu actions are gated by the Menu context")
{
    InputMapping mapping = makeDefaultShooterMapping();

    // MenuAccept is bound only in the Menu context.
    mapping.update(withKeys({Key::Enter}), kStep);
    CHECK(!mapping.action("MenuAccept").held);

    mapping.pushContext("Menu");
    mapping.update(withKeys({Key::Enter}), kStep);
    CHECK(mapping.action("MenuAccept").held);

    // Pause is a gameplay action and is unaffected by the menu context.
    mapping.update(withKeys({Key::Escape}), kStep);
    CHECK(mapping.action("Pause").held);
}

// ---------------------------------------------------------------------------
// Robustness
// ---------------------------------------------------------------------------
TEST_CASE("m5-03 an out-of-range source code is ignored rather than indexing out of bounds")
{
    InputMapping mapping;
    // A key code past the array size.
    mapping.bindAction("Bogus", {InputSource::key(static_cast<Key>(60000))});
    mapping.update(withKeys({Key::Space}), kStep);
    CHECK(!mapping.action("Bogus").held);

    // A gamepad button past the array size.
    mapping.bindAction("Bogus2", {InputSource::gamepadButton(200)});
    InputDeviceState devices;
    devices.gamepadConnected = true;
    mapping.update(devices, kStep);
    CHECK(!mapping.action("Bogus2").held);

    // A gamepad axis past the array size.
    mapping.bindAnalogAxis("BogusAxis", InputSource::gamepadAxis(200, 1));
    mapping.update(devices, kStep);
    CHECK(std::abs(mapping.axis("BogusAxis")) < 1e-6f);
}

TEST_CASE("m5-03 binding with an empty name is ignored")
{
    InputMapping mapping;
    mapping.pushContext("Gameplay");
    mapping.bindAction("", {InputSource::key(Key::Space)});
    mapping.bindAxis("", {InputSource::key(Key::W)}, {});
    CHECK(mapping.actionNames().empty());
    CHECK(mapping.axisNames().empty());
}

TEST_CASE("m5-03 a negative delta time does not corrupt heldSeconds")
{
    InputMapping mapping;
    mapping.pushContext("Gameplay");
    mapping.bindAction("Fire", {InputSource::mouse(MouseButton::Left)});
    mapping.update(withMouse({MouseButton::Left}), -1.0f);
    CHECK(mapping.action("Fire").held);
    CHECK(mapping.action("Fire").heldSeconds >= 0.0f);
}
