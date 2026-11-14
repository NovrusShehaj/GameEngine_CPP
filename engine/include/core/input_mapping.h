// engine/include/core/input_mapping.h
// Input v2 (M5-03): action and axis mapping over raw device state.
//
// The layer sits between `Input` (raw keys, buttons, mouse, gamepad) and
// gameplay. Gameplay asks "is Fire held?", never "is the left mouse button
// down?", which is what makes rebinding, gamepad support and contexts possible
// without touching a single gameplay call site.
//
// Design
//  - A *binding* maps one physical source (a key, a mouse button, a gamepad
//    button, or a gamepad axis direction) to an action or an axis.
//  - An *action* is a named boolean with held/pressed/released edges.
//  - An *axis* is a named float in [-1, 1] built from one or two bindings, so
//    W/S and a stick both drive "MoveForward".
//  - A *context* is a named group of actions that is active or not. Gameplay
//    pushes "Gameplay" while playing and "Menu" while paused; the same key can
//    mean different things in each, and only the active context's bindings
//    contribute.
//  - *Sensitivity curves* shape an axis: linear, exponential, or a power curve,
//    plus a deadzone. This is what makes a mouse feel right and is per-axis
//    configurable.
//
// Everything here is pure data and arithmetic over an injected device state, so
// it is fully testable with no window and no gamepad (D-10).
#pragma once

#include "core/events.h"
#include "core/input.h"

#include <glm/glm.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ge
{

// A physical input source.
struct InputSource {
    enum class Kind : std::uint8_t {
        None = 0,
        Key,
        MouseButton,
        GamepadButton,
        // A gamepad axis read as a *button*: pressing the stick far enough in a
        // direction counts as a press. Useful for stick-click alternatives.
        GamepadAxisDirection,
    };

    Kind kind = Kind::None;
    // Key / MouseButton / GamepadButton / axis index, depending on `kind`.
    std::uint16_t code = 0;
    // For GamepadAxisDirection: +1 or -1.
    std::int8_t direction = 1;

    static InputSource key(Key k);
    static InputSource mouse(MouseButton b);
    static InputSource gamepadButton(std::uint8_t button);
    static InputSource gamepadAxis(std::uint8_t axis, std::int8_t direction = 1);

    bool valid() const noexcept
    {
        return kind != Kind::None;
    }
    bool operator==(const InputSource& other) const noexcept
    {
        return kind == other.kind && code == other.code &&
               (kind != Kind::GamepadAxisDirection || direction == other.direction);
    }
    bool operator!=(const InputSource& other) const noexcept
    {
        return !(*this == other);
    }
};

// Gamepad buttons, matching the standard mapping GLFW reports.
enum class GamepadButton : std::uint8_t {
    A = 0,
    B = 1,
    X = 2,
    Y = 3,
    LeftBumper = 4,
    RightBumper = 5,
    Back = 6,
    Start = 7,
    Guide = 8,
    LeftThumb = 9,
    RightThumb = 10,
    DpadUp = 11,
    DpadRight = 12,
    DpadDown = 13,
    DpadLeft = 14,
    Count = 15,
};

// Gamepad axes, matching the standard mapping.
enum class GamepadAxis : std::uint8_t {
    LeftX = 0,
    LeftY = 1,
    RightX = 2,
    RightY = 3,
    LeftTrigger = 4,
    RightTrigger = 5,
    Count = 6,
};

// A snapshot of every device this frame. The platform layer fills it; tests
// fill it directly.
struct InputDeviceState {
    std::array<bool, Input::kKeyCount> keys{};
    std::array<bool, Input::kMouseButtonCount> mouseButtons{};
    // Raw mouse motion accumulated this frame, in device units.
    double mouseDeltaX = 0.0;
    double mouseDeltaY = 0.0;
    std::array<bool, static_cast<std::size_t>(GamepadButton::Count)> gamepadButtons{};
    // Axis values in [-1, 1] (triggers in [0, 1]).
    std::array<float, static_cast<std::size_t>(GamepadAxis::Count)> gamepadAxes{};
    bool gamepadConnected = false;
};

// How an axis value is shaped before gameplay sees it.
struct AxisCurve {
    enum class Kind : std::uint8_t {
        Linear = 0,
        // sign(x) * |x|^exponent. Exponent > 1 gives fine control near centre.
        Exponential,
        // A cubic-ish response, the classic mouse-look curve.
        Power,
    };

    Kind kind = Kind::Linear;
    // Radius below which the axis reads as 0. Sticks need this; a mouse does
    // not.
    float deadzone = 0.0f;
    // Exponent for Exponential/Power. 1 is linear.
    float exponent = 2.0f;
    // Overall scale applied after the curve.
    float scale = 1.0f;
    // When true, negative values are passed through the curve with their sign
    // preserved (the usual case). When false, the axis is treated as a
    // one-sided trigger and clamped to [0, 1].
    bool bidirectional = true;

    // Applies deadzone, curve and scale. Always returns a finite value in
    // [-1, 1] for a bidirectional axis, [0, 1] otherwise.
    float apply(float value) const noexcept;
};

// One action's binding set.
struct ActionBinding {
    std::string action;
    std::vector<InputSource> sources;
    // Actions in a context are only evaluated while that context is active.
    std::string context = "Gameplay";
};

// One axis's binding set: `positive` drives +1, `negative` drives -1.
struct AxisBinding {
    std::string axis;
    std::vector<InputSource> positive;
    std::vector<InputSource> negative;
    AxisCurve curve;
    std::string context = "Gameplay";
    // When true, the two directions are summed and clamped, which is what a
    // keyboard pair (W/S) needs. When false, the axis is a single analog source
    // and the curve is applied to it directly.
    bool combineDirections = true;
};

// The state of one action this frame.
struct ActionState {
    bool held = false;
    bool pressed = false;  // edge: went down this frame
    bool released = false; // edge: went up this frame
    // Seconds the action has been held, for charge/hold detection.
    float heldSeconds = 0.0f;
};

// The mapping table plus its runtime state.
class InputMapping
{
public:
    InputMapping() = default;

    // --- Registration ------------------------------------------------------
    // Adds a binding. Re-registering the same action replaces its sources,
    // which is what a rebind does.
    void bindAction(std::string action, std::vector<InputSource> sources,
                    std::string context = "Gameplay");
    void bindAxis(std::string axis, std::vector<InputSource> positive,
                  std::vector<InputSource> negative, AxisCurve curve = {},
                  std::string context = "Gameplay");
    // An axis driven by one analog source (a stick, a mouse axis). Replaces any
    // existing binding for the same (axis, context) pair.
    void bindAnalogAxis(std::string axis, InputSource source, AxisCurve curve = {},
                        std::string context = "Gameplay");
    // Appends an analog source to an axis without replacing what is already
    // bound, so a keyboard pair and a stick can drive the same axis. When both
    // are active the larger magnitude wins, so they do not cancel.
    void addAnalogAxis(std::string axis, InputSource source, AxisCurve curve = {},
                       std::string context = "Gameplay");

    // Removes every binding for an action or axis.
    void unbindAction(std::string_view action);
    void unbindAxis(std::string_view axis);
    // Removes every binding that uses `source`, across all actions and axes.
    // This is what "rebind" calls before adding the new source, so one key
    // cannot silently drive two actions.
    void unbindSource(const InputSource& source);

    // --- Contexts ----------------------------------------------------------
    // Pushes a context onto the active stack. The most recently pushed context
    // wins for any action bound in more than one.
    void pushContext(std::string context);
    void popContext(std::string_view context);
    void clearContexts();
    bool isContextActive(std::string_view context) const;
    // The active stack, most recent last.
    const std::vector<std::string>& activeContexts() const noexcept
    {
        return m_contextStack;
    }

    // --- Evaluation --------------------------------------------------------
    // Advances one frame from a device snapshot. `deltaSeconds` drives
    // heldSeconds.
    void update(const InputDeviceState& devices, float deltaSeconds);

    // --- Queries -----------------------------------------------------------
    const ActionState& action(std::string_view action) const;
    float axis(std::string_view axis) const;
    // Raw mouse motion this frame, already scaled by the look sensitivity.
    // This is the value a first-person camera integrates.
    glm::vec2 lookDelta() const noexcept
    {
        return m_lookDelta;
    }
    void setLookSensitivity(float sensitivity) noexcept
    {
        m_lookSensitivity = sensitivity;
    }
    float lookSensitivity() const noexcept
    {
        return m_lookSensitivity;
    }
    // Inverts the vertical look axis (a settings-screen option).
    void setInvertLookY(bool invert) noexcept
    {
        m_invertLookY = invert;
    }
    bool invertLookY() const noexcept
    {
        return m_invertLookY;
    }

    // --- Introspection (settings screens, tests) ---------------------------
    const std::vector<ActionBinding>& actionBindings() const noexcept
    {
        return m_actionBindings;
    }
    const std::vector<AxisBinding>& axisBindings() const noexcept
    {
        return m_axisBindings;
    }
    // Every action name that has at least one binding.
    std::vector<std::string> actionNames() const;
    std::vector<std::string> axisNames() const;

    // --- Rebinding (M8-04 settings screen) -----------------------------------
    enum class BindingSlot : std::uint8_t { Action, AxisPositive, AxisNegative };
    // Replaces the keyboard and mouse sources of one action (or one direction
    // of a combined axis) in every context with `source`, keeps its gamepad
    // sources, and removes `source` from every other binding, so one key never
    // drives two controls. False (nothing changed) if the target has no binding
    // or `source` is not a key or mouse button.
    bool rebindKeyboardMouse(std::string_view name, BindingSlot slot, const InputSource& source);
    // The target's current keyboard and mouse sources, for display.
    std::vector<InputSource> keyboardMouseSources(std::string_view name, BindingSlot slot) const;

    // --- Serialization (a settings file) -----------------------------------
    // A compact text form: one line per binding. Round-trips exactly, which is
    // what makes a rebind survive a restart.
    std::string serialize() const;
    bool deserialize(std::string_view text, std::string* outError = nullptr);

    // Human-readable name for a source ("Space", "Mouse0", "PadA").
    static std::string sourceName(const InputSource& source);
    // What a settings screen shows a player: "W", "Space", "Left Ctrl",
    // "Mouse left", "F3" (M8-04). Not parseable; use sourceName for files.
    static std::string displayName(const InputSource& source);
    // Parses the name produced by sourceName. Returns an invalid source on
    // failure.
    static InputSource sourceFromName(std::string_view name);

private:
    bool sourceHeld(const InputSource& source, const InputDeviceState& devices) const;
    float sourceValue(const InputSource& source, const InputDeviceState& devices) const;
    bool contextAllows(const std::string& bindingContext) const;

    std::vector<ActionBinding> m_actionBindings;
    std::vector<AxisBinding> m_axisBindings;
    std::vector<std::string> m_contextStack;

    std::unordered_map<std::string, ActionState> m_actionStates;
    std::unordered_map<std::string, float> m_axisValues;
    // Previous frame's held state per action, for edge detection.
    std::unordered_map<std::string, bool> m_previousHeld;

    glm::vec2 m_lookDelta{0.0f, 0.0f};
    float m_lookSensitivity = 0.0022f;
    bool m_invertLookY = false;
};

// Builds the default shooter mapping: WASD, mouse look and fire, sprint, jump,
// crouch, reload, weapon slots, and the equivalent gamepad bindings.
InputMapping makeDefaultShooterMapping();

} // namespace ge
