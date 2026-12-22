// engine/src/core/input_mapping.cpp
// Input v2: action/axis mapping, contexts, curves, rebinding (M5-03).
#include "core/input_mapping.h"

#include "core/log.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>

namespace ge
{
namespace
{

float applyDeadzoneAndCurve(float value, const AxisCurve& curve) noexcept
{
    if (!std::isfinite(value)) {
        return 0.0f;
    }
    float v = curve.bidirectional ? glm::clamp(value, -1.0f, 1.0f) : glm::clamp(value, 0.0f, 1.0f);

    // Deadzone: rescale the remaining range so the axis still reaches 1 at the
    // edge instead of losing that much travel.
    const float deadzone = glm::clamp(curve.deadzone, 0.0f, 0.99f);
    if (deadzone > 0.0f) {
        const float magnitude = std::abs(v);
        if (magnitude <= deadzone) {
            return 0.0f;
        }
        const float rescaled = (magnitude - deadzone) / (1.0f - deadzone);
        v = v < 0.0f ? -rescaled : rescaled;
    }

    switch (curve.kind) {
    case AxisCurve::Kind::Linear:
        break;
    case AxisCurve::Kind::Exponential:
    case AxisCurve::Kind::Power: {
        const float exponent = std::max(curve.exponent, 0.01f);
        const float magnitude = std::pow(std::abs(v), exponent);
        v = v < 0.0f ? -magnitude : magnitude;
        break;
    }
    }

    v *= curve.scale;
    return curve.bidirectional ? glm::clamp(v, -1.0f, 1.0f) : glm::clamp(v, 0.0f, 1.0f);
}

} // namespace

// ---------------------------------------------------------------------------
// AxisCurve
// ---------------------------------------------------------------------------
float AxisCurve::apply(float value) const noexcept
{
    return applyDeadzoneAndCurve(value, *this);
}

// ---------------------------------------------------------------------------
// InputSource
// ---------------------------------------------------------------------------
InputSource InputSource::key(Key k)
{
    InputSource source;
    source.kind = Kind::Key;
    source.code = static_cast<std::uint16_t>(k);
    return source;
}

InputSource InputSource::mouse(MouseButton b)
{
    InputSource source;
    source.kind = Kind::MouseButton;
    source.code = static_cast<std::uint16_t>(b);
    return source;
}

InputSource InputSource::gamepadButton(std::uint8_t button)
{
    InputSource source;
    source.kind = Kind::GamepadButton;
    source.code = button;
    return source;
}

InputSource InputSource::gamepadAxis(std::uint8_t axis, std::int8_t direction)
{
    InputSource source;
    source.kind = Kind::GamepadAxisDirection;
    source.code = axis;
    source.direction = direction >= 0 ? 1 : -1;
    return source;
}

// ---------------------------------------------------------------------------
// Registration
// ---------------------------------------------------------------------------
void InputMapping::bindAction(std::string action, std::vector<InputSource> sources,
                              std::string context)
{
    if (action.empty()) {
        return;
    }
    // Replacing an action's sources is what a rebind does, so an existing entry
    // for the same (action, context) pair is updated in place.
    for (ActionBinding& binding : m_actionBindings) {
        if (binding.action == action && binding.context == context) {
            binding.sources = std::move(sources);
            return;
        }
    }
    ActionBinding binding;
    binding.action = std::move(action);
    binding.sources = std::move(sources);
    binding.context = std::move(context);
    m_actionBindings.push_back(std::move(binding));
}

void InputMapping::bindAxis(std::string axis, std::vector<InputSource> positive,
                            std::vector<InputSource> negative, AxisCurve curve, std::string context)
{
    if (axis.empty()) {
        return;
    }
    for (AxisBinding& binding : m_axisBindings) {
        if (binding.axis == axis && binding.context == context) {
            binding.positive = std::move(positive);
            binding.negative = std::move(negative);
            binding.curve = curve;
            binding.combineDirections = true;
            return;
        }
    }
    AxisBinding binding;
    binding.axis = std::move(axis);
    binding.positive = std::move(positive);
    binding.negative = std::move(negative);
    binding.curve = curve;
    binding.context = std::move(context);
    binding.combineDirections = true;
    m_axisBindings.push_back(std::move(binding));
}

void InputMapping::bindAnalogAxis(std::string axis, InputSource source, AxisCurve curve,
                                  std::string context)
{
    if (axis.empty()) {
        return;
    }
    for (AxisBinding& binding : m_axisBindings) {
        if (binding.axis == axis && binding.context == context) {
            binding.positive = {source};
            binding.negative.clear();
            binding.curve = curve;
            binding.combineDirections = false;
            return;
        }
    }
    AxisBinding binding;
    binding.axis = std::move(axis);
    binding.positive = {source};
    binding.curve = curve;
    binding.context = std::move(context);
    binding.combineDirections = false;
    m_axisBindings.push_back(std::move(binding));
}

void InputMapping::addAnalogAxis(std::string axis, InputSource source, AxisCurve curve,
                                 std::string context)
{
    if (axis.empty()) {
        return;
    }
    AxisBinding binding;
    binding.axis = std::move(axis);
    binding.positive = {source};
    binding.curve = curve;
    binding.context = std::move(context);
    binding.combineDirections = false;
    m_axisBindings.push_back(std::move(binding));
}

void InputMapping::unbindAction(std::string_view action)
{
    m_actionBindings.erase(
        std::remove_if(m_actionBindings.begin(), m_actionBindings.end(),
                       [action](const ActionBinding& b) { return b.action == action; }),
        m_actionBindings.end());
    m_actionStates.erase(std::string(action));
    m_previousHeld.erase(std::string(action));
}

void InputMapping::unbindAxis(std::string_view axis)
{
    m_axisBindings.erase(std::remove_if(m_axisBindings.begin(), m_axisBindings.end(),
                                        [axis](const AxisBinding& b) { return b.axis == axis; }),
                         m_axisBindings.end());
    m_axisValues.erase(std::string(axis));
}

void InputMapping::unbindSource(const InputSource& source)
{
    for (ActionBinding& binding : m_actionBindings) {
        binding.sources.erase(std::remove(binding.sources.begin(), binding.sources.end(), source),
                              binding.sources.end());
    }
    for (AxisBinding& binding : m_axisBindings) {
        binding.positive.erase(
            std::remove(binding.positive.begin(), binding.positive.end(), source),
            binding.positive.end());
        binding.negative.erase(
            std::remove(binding.negative.begin(), binding.negative.end(), source),
            binding.negative.end());
    }
}

// ---------------------------------------------------------------------------
// Contexts
// ---------------------------------------------------------------------------
void InputMapping::pushContext(std::string context)
{
    if (context.empty()) {
        return;
    }
    // A context already on the stack is moved to the top rather than duplicated,
    // so pushing the same context twice is idempotent.
    const auto it = std::find(m_contextStack.begin(), m_contextStack.end(), context);
    if (it != m_contextStack.end()) {
        m_contextStack.erase(it);
    }
    m_contextStack.push_back(std::move(context));
}

void InputMapping::popContext(std::string_view context)
{
    const auto it = std::find(m_contextStack.begin(), m_contextStack.end(), context);
    if (it != m_contextStack.end()) {
        m_contextStack.erase(it);
    }
}

void InputMapping::clearContexts()
{
    m_contextStack.clear();
}

bool InputMapping::isContextActive(std::string_view context) const
{
    return std::find(m_contextStack.begin(), m_contextStack.end(), context) != m_contextStack.end();
}

bool InputMapping::contextAllows(const std::string& bindingContext) const
{
    // A binding with no context is global.
    if (bindingContext.empty()) {
        return true;
    }
    // Gating is explicit: a binding contributes only while its context is on
    // the stack. A caller that wants no gating at all binds with an empty
    // context, or pushes a context. This keeps "the menu closed, so the menu
    // keys must stop working" a property of the data rather than of whether
    // anyone remembered to push something.
    return isContextActive(bindingContext);
}

// ---------------------------------------------------------------------------
// Device reads
// ---------------------------------------------------------------------------
bool InputMapping::sourceHeld(const InputSource& source, const InputDeviceState& devices) const
{
    switch (source.kind) {
    case InputSource::Kind::Key: {
        const std::size_t index = source.code;
        return index < devices.keys.size() && devices.keys[index];
    }
    case InputSource::Kind::MouseButton: {
        const std::size_t index = source.code;
        return index < devices.mouseButtons.size() && devices.mouseButtons[index];
    }
    case InputSource::Kind::GamepadButton: {
        if (!devices.gamepadConnected) {
            return false;
        }
        const std::size_t index = source.code;
        return index < devices.gamepadButtons.size() && devices.gamepadButtons[index];
    }
    case InputSource::Kind::GamepadAxisDirection: {
        if (!devices.gamepadConnected) {
            return false;
        }
        const std::size_t index = source.code;
        if (index >= devices.gamepadAxes.size()) {
            return false;
        }
        const float value = devices.gamepadAxes[index];
        // A stick counts as pressed past 60% of travel; a trigger past 50%.
        const bool isTrigger = index == static_cast<std::size_t>(GamepadAxis::LeftTrigger) ||
                               index == static_cast<std::size_t>(GamepadAxis::RightTrigger);
        const float threshold = isTrigger ? 0.5f : 0.6f;
        return source.direction > 0 ? value > threshold : value < -threshold;
    }
    case InputSource::Kind::None:
    default:
        return false;
    }
}

float InputMapping::sourceValue(const InputSource& source, const InputDeviceState& devices) const
{
    switch (source.kind) {
    case InputSource::Kind::GamepadAxisDirection: {
        if (!devices.gamepadConnected) {
            return 0.0f;
        }
        const std::size_t index = source.code;
        if (index >= devices.gamepadAxes.size()) {
            return 0.0f;
        }
        const float value = devices.gamepadAxes[index];
        // A direction source contributes only the component along its sign, but
        // keeps that sign: a stick pushed the other way must read negative so a
        // bidirectional analog axis can use it. Clamping to [0, 1] here would
        // make every stick axis one-sided.
        const float signedValue = source.direction > 0 ? value : -value;
        return signedValue;
    }
    default:
        return sourceHeld(source, devices) ? 1.0f : 0.0f;
    }
}

// ---------------------------------------------------------------------------
// Evaluation
// ---------------------------------------------------------------------------
void InputMapping::update(const InputDeviceState& devices, float deltaSeconds)
{
    const float dt = std::max(deltaSeconds, 0.0f);

    // --- Actions ----------------------------------------------------------
    // An action bound in several active contexts is held if any of them is.
    // The most recently pushed context wins for the *edge* semantics, but held
    // state is a union, which is what a player expects.
    std::unordered_map<std::string, bool> heldThisFrame;
    for (const ActionBinding& binding : m_actionBindings) {
        if (!contextAllows(binding.context)) {
            continue;
        }
        bool held = false;
        for (const InputSource& source : binding.sources) {
            if (sourceHeld(source, devices)) {
                held = true;
                break;
            }
        }
        auto it = heldThisFrame.find(binding.action);
        if (it == heldThisFrame.end()) {
            heldThisFrame.emplace(binding.action, held);
        } else {
            it->second = it->second || held;
        }
    }

    for (const auto& [action, held] : heldThisFrame) {
        ActionState& state = m_actionStates[action];
        const auto previousIt = m_previousHeld.find(action);
        const bool wasHeld = previousIt != m_previousHeld.end() && previousIt->second;

        state.held = held;
        state.pressed = held && !wasHeld;
        state.released = !held && wasHeld;
        if (held) {
            state.heldSeconds += dt;
        } else {
            state.heldSeconds = 0.0f;
        }
        m_previousHeld[action] = held;
    }
    // An action whose bindings all went inactive (its context was popped) must
    // report released, not stay stuck held.
    for (auto& [action, state] : m_actionStates) {
        if (heldThisFrame.find(action) == heldThisFrame.end()) {
            const auto previousIt = m_previousHeld.find(action);
            const bool wasHeld = previousIt != m_previousHeld.end() && previousIt->second;
            state.held = false;
            state.pressed = false;
            state.released = wasHeld;
            state.heldSeconds = 0.0f;
            m_previousHeld[action] = false;
        }
    }

    // --- Axes -------------------------------------------------------------
    std::unordered_map<std::string, float> axisThisFrame;
    for (const AxisBinding& binding : m_axisBindings) {
        if (!contextAllows(binding.context)) {
            continue;
        }
        float value = 0.0f;
        if (binding.combineDirections) {
            float positive = 0.0f;
            for (const InputSource& source : binding.positive) {
                positive = std::max(positive, sourceValue(source, devices));
            }
            float negative = 0.0f;
            for (const InputSource& source : binding.negative) {
                negative = std::max(negative, sourceValue(source, devices));
            }
            value = glm::clamp(positive - negative, -1.0f, 1.0f);
            // A digital pair is already 0 or 1; the curve still applies so a
            // deadzone or scale set on a keyboard axis is honoured.
            value = binding.curve.apply(value);
        } else {
            // A single analog source: take the value with the largest magnitude
            // and keep its sign. Starting from 0 with std::max would discard
            // every negative stick deflection.
            float raw = 0.0f;
            bool haveSource = false;
            for (const InputSource& source : binding.positive) {
                const float candidate = sourceValue(source, devices);
                if (!haveSource || std::abs(candidate) > std::abs(raw)) {
                    raw = candidate;
                    haveSource = true;
                }
            }
            value = binding.curve.apply(raw);
        }
        auto it = axisThisFrame.find(binding.axis);
        if (it == axisThisFrame.end()) {
            axisThisFrame.emplace(binding.axis, value);
        } else {
            // Two active bindings for one axis: the larger magnitude wins, so a
            // stick and a key do not cancel each other.
            if (std::abs(value) > std::abs(it->second)) {
                it->second = value;
            }
        }
    }
    for (const auto& [axis, value] : axisThisFrame) {
        m_axisValues[axis] = value;
    }
    // An axis whose context went inactive reads zero rather than its last value.
    for (auto& [axis, value] : m_axisValues) {
        if (axisThisFrame.find(axis) == axisThisFrame.end()) {
            value = 0.0f;
        }
    }

    // --- Look -------------------------------------------------------------
    // Mouse look is the raw motion scaled by sensitivity and shaped by the same
    // curve machinery, so a player can tune it from the settings screen.
    const float sensitivity = std::max(m_lookSensitivity, 0.0f);
    m_lookDelta.x = static_cast<float>(devices.mouseDeltaX) * sensitivity;
    m_lookDelta.y = static_cast<float>(devices.mouseDeltaY) * sensitivity;
    if (m_invertLookY) {
        m_lookDelta.y = -m_lookDelta.y;
    }
    // A stick contributes to look as well, at a rate scaled by dt so it is
    // frame-rate independent.
    if (devices.gamepadConnected) {
        const float stickX = applyDeadzoneAndCurve(
            devices.gamepadAxes[static_cast<std::size_t>(GamepadAxis::RightX)],
            AxisCurve{AxisCurve::Kind::Power, 0.15f, 2.0f, 1.0f, true});
        const float stickY = applyDeadzoneAndCurve(
            devices.gamepadAxes[static_cast<std::size_t>(GamepadAxis::RightY)],
            AxisCurve{AxisCurve::Kind::Power, 0.15f, 2.0f, 1.0f, true});
        // 2.5 rad/s at full deflection is a typical pad look speed.
        constexpr float kStickLookRate = 2.5f;
        m_lookDelta.x += stickX * kStickLookRate * dt;
        m_lookDelta.y += (m_invertLookY ? stickY : -stickY) * kStickLookRate * dt;
    }
}

// ---------------------------------------------------------------------------
// Queries
// ---------------------------------------------------------------------------
const ActionState& InputMapping::action(std::string_view actionName) const
{
    static const ActionState kEmpty;
    const auto it = m_actionStates.find(std::string(actionName));
    return it != m_actionStates.end() ? it->second : kEmpty;
}

float InputMapping::axis(std::string_view axisName) const
{
    const auto it = m_axisValues.find(std::string(axisName));
    return it != m_axisValues.end() ? it->second : 0.0f;
}

std::vector<std::string> InputMapping::actionNames() const
{
    std::vector<std::string> names;
    names.reserve(m_actionBindings.size());
    for (const ActionBinding& binding : m_actionBindings) {
        if (std::find(names.begin(), names.end(), binding.action) == names.end()) {
            names.push_back(binding.action);
        }
    }
    std::sort(names.begin(), names.end());
    return names;
}

std::vector<std::string> InputMapping::axisNames() const
{
    std::vector<std::string> names;
    names.reserve(m_axisBindings.size());
    for (const AxisBinding& binding : m_axisBindings) {
        if (std::find(names.begin(), names.end(), binding.axis) == names.end()) {
            names.push_back(binding.axis);
        }
    }
    std::sort(names.begin(), names.end());
    return names;
}

// ---------------------------------------------------------------------------
// Names and serialization
// ---------------------------------------------------------------------------
std::string InputMapping::sourceName(const InputSource& source)
{
    switch (source.kind) {
    case InputSource::Kind::Key:
        return "Key" + std::to_string(source.code);
    case InputSource::Kind::MouseButton:
        return "Mouse" + std::to_string(source.code);
    case InputSource::Kind::GamepadButton:
        return "PadButton" + std::to_string(source.code);
    case InputSource::Kind::GamepadAxisDirection:
        return "PadAxis" + std::to_string(source.code) + (source.direction > 0 ? "+" : "-");
    case InputSource::Kind::None:
    default:
        return "None";
    }
}

InputSource InputMapping::sourceFromName(std::string_view name)
{
    InputSource source;
    if (name.empty()) {
        return source;
    }
    auto parseNumber = [](std::string_view text, std::size_t start, std::size_t* outEnd) {
        std::size_t end = start;
        while (end < text.size() && text[end] >= '0' && text[end] <= '9') {
            ++end;
        }
        if (end == start) {
            return -1;
        }
        *outEnd = end;
        return std::stoi(std::string(text.substr(start, end - start)));
    };

    if (name.rfind("Key", 0) == 0) {
        std::size_t end = 0;
        const int code = parseNumber(name, 3, &end);
        if (code < 0 || end != name.size()) {
            return source;
        }
        source.kind = InputSource::Kind::Key;
        source.code = static_cast<std::uint16_t>(code);
        return source;
    }
    if (name.rfind("Mouse", 0) == 0) {
        std::size_t end = 0;
        const int code = parseNumber(name, 5, &end);
        if (code < 0 || end != name.size()) {
            return source;
        }
        source.kind = InputSource::Kind::MouseButton;
        source.code = static_cast<std::uint16_t>(code);
        return source;
    }
    if (name.rfind("PadButton", 0) == 0) {
        std::size_t end = 0;
        const int code = parseNumber(name, 9, &end);
        if (code < 0 || end != name.size()) {
            return source;
        }
        source.kind = InputSource::Kind::GamepadButton;
        source.code = static_cast<std::uint16_t>(code);
        return source;
    }
    if (name.rfind("PadAxis", 0) == 0) {
        std::size_t end = 0;
        const int code = parseNumber(name, 7, &end);
        if (code < 0 || end >= name.size()) {
            return source;
        }
        const char sign = name[end];
        if ((sign != '+' && sign != '-') || end + 1 != name.size()) {
            return source;
        }
        source.kind = InputSource::Kind::GamepadAxisDirection;
        source.code = static_cast<std::uint16_t>(code);
        source.direction = sign == '+' ? 1 : -1;
        return source;
    }
    return source;
}

namespace
{
// A global binding has an empty context, which whitespace-separated records
// cannot hold: the next field would be read as the context. It is written as
// this token instead.
constexpr std::string_view kGlobalContextToken = "*";

std::string_view contextToken(const std::string& context)
{
    return context.empty() ? kGlobalContextToken : std::string_view(context);
}

std::string contextFromToken(const std::string& token)
{
    return token == kGlobalContextToken ? std::string() : token;
}
} // namespace

std::string InputMapping::serialize() const
{
    std::ostringstream out;
    out << "ge.input v1\n";
    for (const ActionBinding& binding : m_actionBindings) {
        out << "action " << binding.action << ' ' << contextToken(binding.context);
        for (const InputSource& source : binding.sources) {
            out << ' ' << sourceName(source);
        }
        out << '\n';
    }
    for (const AxisBinding& binding : m_axisBindings) {
        out << "axis " << binding.axis << ' ' << contextToken(binding.context) << ' '
            << static_cast<int>(binding.curve.kind) << ' ' << binding.curve.deadzone << ' '
            << binding.curve.exponent << ' ' << binding.curve.scale << ' '
            << (binding.curve.bidirectional ? 1 : 0) << ' ' << (binding.combineDirections ? 1 : 0)
            << " +";
        for (const InputSource& source : binding.positive) {
            out << ' ' << sourceName(source);
        }
        out << " -";
        for (const InputSource& source : binding.negative) {
            out << ' ' << sourceName(source);
        }
        out << '\n';
    }
    return out.str();
}

namespace
{
bool keyboardOrMouse(const InputSource& s) noexcept
{
    return s.kind == InputSource::Kind::Key || s.kind == InputSource::Kind::MouseButton;
}
void replaceKeyboardMouse(std::vector<InputSource>& sources, const InputSource& source)
{
    std::erase_if(sources, keyboardOrMouse);
    sources.insert(sources.begin(), source);
}
} // namespace

std::string InputMapping::displayName(const InputSource& source)
{
    if (source.kind == InputSource::Kind::MouseButton) {
        switch (source.code) {
        case 0:
            return "Mouse left";
        case 1:
            return "Mouse right";
        case 2:
            return "Mouse middle";
        default:
            return "Mouse " + std::to_string(source.code + 1);
        }
    }
    if (source.kind != InputSource::Kind::Key) {
        return sourceName(source);
    }
    const unsigned c = source.code; // GLFW key codes
    if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) {
        return std::string(1, static_cast<char>(c));
    }
    if (c >= 290 && c <= 314) {
        return "F" + std::to_string(c - 289);
    }
    if (c >= 320 && c <= 329) {
        return "Keypad " + std::to_string(c - 320);
    }
    switch (c) {
    case 32:
        return "Space";
    case 39:
        return "'";
    case 44:
        return ",";
    case 45:
        return "-";
    case 46:
        return ".";
    case 47:
        return "/";
    case 59:
        return ";";
    case 61:
        return "=";
    case 91:
        return "[";
    case 92:
        return "\\";
    case 93:
        return "]";
    case 96:
        return "`";
    case 256:
        return "Escape";
    case 257:
        return "Enter";
    case 258:
        return "Tab";
    case 259:
        return "Backspace";
    case 260:
        return "Insert";
    case 261:
        return "Delete";
    case 262:
        return "Right";
    case 263:
        return "Left";
    case 264:
        return "Down";
    case 265:
        return "Up";
    case 266:
        return "Page Up";
    case 267:
        return "Page Down";
    case 268:
        return "Home";
    case 269:
        return "End";
    case 280:
        return "Caps Lock";
    case 340:
        return "Left Shift";
    case 341:
        return "Left Ctrl";
    case 342:
        return "Left Alt";
    case 344:
        return "Right Shift";
    case 345:
        return "Right Ctrl";
    case 346:
        return "Right Alt";
    default:
        return "Key " + std::to_string(c);
    }
}

bool InputMapping::rebindKeyboardMouse(std::string_view name, BindingSlot slot,
                                       const InputSource& source)
{
    if (!keyboardOrMouse(source)) {
        return false;
    }
    const bool exists =
        slot == BindingSlot::Action
            ? std::any_of(m_actionBindings.begin(), m_actionBindings.end(),
                          [&](const ActionBinding& b) { return b.action == name; })
            : std::any_of(m_axisBindings.begin(), m_axisBindings.end(), [&](const AxisBinding& b) {
                  return b.axis == name && b.combineDirections;
              });
    if (!exists) {
        return false;
    }
    unbindSource(source);
    if (slot == BindingSlot::Action) {
        for (ActionBinding& b : m_actionBindings) {
            if (b.action == name) {
                replaceKeyboardMouse(b.sources, source);
            }
        }
    } else {
        for (AxisBinding& b : m_axisBindings) {
            if (b.axis == name && b.combineDirections) {
                replaceKeyboardMouse(slot == BindingSlot::AxisPositive ? b.positive : b.negative,
                                     source);
            }
        }
    }
    return true;
}

std::vector<InputSource> InputMapping::keyboardMouseSources(std::string_view name,
                                                            BindingSlot slot) const
{
    std::vector<InputSource> out;
    auto collect = [&](const std::vector<InputSource>& sources) {
        for (const InputSource& s : sources) {
            if (keyboardOrMouse(s) && std::find(out.begin(), out.end(), s) == out.end()) {
                out.push_back(s);
            }
        }
    };
    if (slot == BindingSlot::Action) {
        for (const ActionBinding& b : m_actionBindings) {
            if (b.action == name) {
                collect(b.sources);
            }
        }
    } else {
        for (const AxisBinding& b : m_axisBindings) {
            if (b.axis == name && b.combineDirections) {
                collect(slot == BindingSlot::AxisPositive ? b.positive : b.negative);
            }
        }
    }
    return out;
}

bool InputMapping::deserialize(std::string_view text, std::string* outError)
{
    std::istringstream in{std::string(text)};
    std::string header;
    if (!std::getline(in, header) || header.rfind("ge.input", 0) != 0) {
        if (outError != nullptr) {
            *outError = "not an input mapping file";
        }
        return false;
    }

    std::vector<ActionBinding> actions;
    std::vector<AxisBinding> axes;
    std::string line;
    std::size_t lineNumber = 1;
    while (std::getline(in, line)) {
        ++lineNumber;
        if (line.empty()) {
            continue;
        }
        std::istringstream lineStream(line);
        std::string kind;
        lineStream >> kind;
        if (kind == "action") {
            ActionBinding binding;
            if (!(lineStream >> binding.action >> binding.context)) {
                if (outError != nullptr) {
                    *outError = "malformed action binding at line " + std::to_string(lineNumber);
                }
                return false;
            }
            binding.context = contextFromToken(binding.context);
            std::string sourceText;
            while (lineStream >> sourceText) {
                const InputSource source = sourceFromName(sourceText);
                if (!source.valid()) {
                    if (outError != nullptr) {
                        *outError = "unknown input source '" + sourceText + "' at line " +
                                    std::to_string(lineNumber);
                    }
                    return false;
                }
                binding.sources.push_back(source);
            }
            actions.push_back(std::move(binding));
        } else if (kind == "axis") {
            AxisBinding binding;
            int curveKind = 0;
            int bidirectional = 1;
            int combine = 1;
            if (!(lineStream >> binding.axis >> binding.context >> curveKind >>
                  binding.curve.deadzone >> binding.curve.exponent >> binding.curve.scale >>
                  bidirectional >> combine)) {
                if (outError != nullptr) {
                    *outError = "malformed axis binding at line " + std::to_string(lineNumber);
                }
                return false;
            }
            binding.context = contextFromToken(binding.context);
            if (curveKind < 0 || curveKind > static_cast<int>(AxisCurve::Kind::Power)) {
                if (outError != nullptr) {
                    *outError = "invalid axis curve at line " + std::to_string(lineNumber);
                }
                return false;
            }
            binding.curve.kind = static_cast<AxisCurve::Kind>(curveKind);
            binding.curve.bidirectional = bidirectional != 0;
            binding.combineDirections = combine != 0;

            // The remaining tokens are "+ src src - src".
            std::string token;
            bool inPositive = true;
            bool sawMarker = false;
            while (lineStream >> token) {
                if (token == "+") {
                    inPositive = true;
                    sawMarker = true;
                    continue;
                }
                if (token == "-") {
                    inPositive = false;
                    sawMarker = true;
                    continue;
                }
                const InputSource source = sourceFromName(token);
                if (!source.valid()) {
                    if (outError != nullptr) {
                        *outError = "unknown input source '" + token + "' at line " +
                                    std::to_string(lineNumber);
                    }
                    return false;
                }
                (inPositive ? binding.positive : binding.negative).push_back(source);
            }
            if (!sawMarker) {
                if (outError != nullptr) {
                    *outError =
                        "axis binding missing +/- markers at line " + std::to_string(lineNumber);
                }
                return false;
            }
            axes.push_back(std::move(binding));
        } else {
            if (outError != nullptr) {
                *outError = "unknown record '" + kind + "' at line " + std::to_string(lineNumber);
            }
            return false;
        }
    }

    m_actionBindings = std::move(actions);
    m_axisBindings = std::move(axes);
    m_actionStates.clear();
    m_axisValues.clear();
    m_previousHeld.clear();
    return true;
}

// ---------------------------------------------------------------------------
// Default shooter mapping
// ---------------------------------------------------------------------------
InputMapping makeDefaultShooterMapping()
{
    InputMapping mapping;

    // --- Movement ---------------------------------------------------------
    mapping.bindAxis("MoveForward", {InputSource::key(Key::W)}, {InputSource::key(Key::S)});
    mapping.bindAxis("MoveRight", {InputSource::key(Key::D)}, {InputSource::key(Key::A)});
    // A gamepad stick drives the same axes as an analog source. Two bindings
    // for one axis are allowed; the larger magnitude wins.
    mapping.addAnalogAxis(
        "MoveForward", InputSource::gamepadAxis(static_cast<std::uint8_t>(GamepadAxis::LeftY), -1),
        AxisCurve{AxisCurve::Kind::Power, 0.18f, 2.0f, 1.0f, true});
    mapping.addAnalogAxis(
        "MoveRight", InputSource::gamepadAxis(static_cast<std::uint8_t>(GamepadAxis::LeftX), 1),
        AxisCurve{AxisCurve::Kind::Power, 0.18f, 2.0f, 1.0f, true});

    // --- Look -------------------------------------------------------------
    // Mouse look is read from lookDelta(), not from an axis; the gamepad right
    // stick is folded into the same value.
    mapping.bindAnalogAxis(
        "LookYaw", InputSource::gamepadAxis(static_cast<std::uint8_t>(GamepadAxis::RightX), 1),
        AxisCurve{AxisCurve::Kind::Power, 0.15f, 2.0f, 1.0f, true});
    mapping.bindAnalogAxis(
        "LookPitch", InputSource::gamepadAxis(static_cast<std::uint8_t>(GamepadAxis::RightY), -1),
        AxisCurve{AxisCurve::Kind::Power, 0.15f, 2.0f, 1.0f, true});

    // --- Actions ----------------------------------------------------------
    mapping.bindAction("Jump",
                       {InputSource::key(Key::Space),
                        InputSource::gamepadButton(static_cast<std::uint8_t>(GamepadButton::A))});
    mapping.bindAction("Crouch",
                       {InputSource::key(Key::LeftControl),
                        InputSource::gamepadButton(static_cast<std::uint8_t>(GamepadButton::B))});
    mapping.bindAction("Sprint", {InputSource::key(Key::LeftShift),
                                  InputSource::gamepadButton(
                                      static_cast<std::uint8_t>(GamepadButton::LeftThumb))});
    mapping.bindAction("Fire", {InputSource::mouse(MouseButton::Left),
                                InputSource::gamepadAxis(
                                    static_cast<std::uint8_t>(GamepadAxis::RightTrigger), 1)});
    mapping.bindAction("AltFire", {InputSource::mouse(MouseButton::Right),
                                   InputSource::gamepadAxis(
                                       static_cast<std::uint8_t>(GamepadAxis::LeftTrigger), 1)});
    mapping.bindAction("Reload",
                       {InputSource::key(Key::R),
                        InputSource::gamepadButton(static_cast<std::uint8_t>(GamepadButton::X))});
    mapping.bindAction("Interact",
                       {InputSource::key(Key::E),
                        InputSource::gamepadButton(static_cast<std::uint8_t>(GamepadButton::Y))});
    mapping.bindAction("Weapon1", {InputSource::key(Key::Num1)});
    mapping.bindAction("Weapon2", {InputSource::key(Key::Num2)});
    mapping.bindAction("Weapon3", {InputSource::key(Key::Num3)});
    mapping.bindAction("WeaponNext", {InputSource::key(Key::E),
                                      InputSource::gamepadButton(
                                          static_cast<std::uint8_t>(GamepadButton::RightBumper))});
    mapping.bindAction("WeaponPrev", {InputSource::key(Key::Q),
                                      InputSource::gamepadButton(
                                          static_cast<std::uint8_t>(GamepadButton::LeftBumper))});
    mapping.bindAction(
        "Scoreboard", {InputSource::key(Key::Tab),
                       InputSource::gamepadButton(static_cast<std::uint8_t>(GamepadButton::Back))});

    // --- Menu context -----------------------------------------------------
    // The same Escape key means "pause" in gameplay and "back" in a menu, which
    // is exactly what contexts exist for.
    mapping.bindAction(
        "Pause", {InputSource::key(Key::Escape),
                  InputSource::gamepadButton(static_cast<std::uint8_t>(GamepadButton::Start))});
    mapping.bindAction(
        "MenuUp",
        {InputSource::key(Key::Up),
         InputSource::gamepadButton(static_cast<std::uint8_t>(GamepadButton::DpadUp))},
        "Menu");
    mapping.bindAction(
        "MenuDown",
        {InputSource::key(Key::Down),
         InputSource::gamepadButton(static_cast<std::uint8_t>(GamepadButton::DpadDown))},
        "Menu");
    mapping.bindAction(
        "MenuLeft",
        {InputSource::key(Key::Left),
         InputSource::gamepadButton(static_cast<std::uint8_t>(GamepadButton::DpadLeft))},
        "Menu");
    mapping.bindAction(
        "MenuRight",
        {InputSource::key(Key::Right),
         InputSource::gamepadButton(static_cast<std::uint8_t>(GamepadButton::DpadRight))},
        "Menu");
    mapping.bindAction("MenuAccept",
                       {InputSource::key(Key::Enter),
                        InputSource::gamepadButton(static_cast<std::uint8_t>(GamepadButton::A))},
                       "Menu");
    mapping.bindAction("MenuBack",
                       {InputSource::key(Key::Escape),
                        InputSource::gamepadButton(static_cast<std::uint8_t>(GamepadButton::B))},
                       "Menu");

    mapping.pushContext("Gameplay");
    return mapping;
}

} // namespace ge
