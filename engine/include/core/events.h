// engine/include/core/events.h
// Event system: single-threaded, single-window pipeline.
//
// Events are produced by the platform layer from native callbacks, queued, and
// delivered to one subscriber registered through Window::setEventCallback.
// M1-02 requires that input from a poll is visible to the same frame's update,
// so the platform layer drains its queue before the application updates.
//
// Key and mouse codes are engine-owned enums (M1-13); game code never mentions
// GLFW constants such as the literal 256 that previously meant Escape.
#pragma once

#include <cstdint>

namespace ge
{

// --- Key codes --------------------------------------------------------------
// Values are stable within the engine and independent of any window library.
// Printable keys map to their uppercase ASCII code, which keeps the common case
// obvious and makes debug output readable.
enum class Key : std::uint16_t {
    Unknown = 0,

    Space = 32,
    Apostrophe = 39,
    Comma = 44,
    Minus = 45,
    Period = 46,
    Slash = 47,

    Num0 = 48,
    Num1,
    Num2,
    Num3,
    Num4,
    Num5,
    Num6,
    Num7,
    Num8,
    Num9,

    Semicolon = 59,
    Equal = 61,

    A = 65,
    B,
    C,
    D,
    E,
    F,
    G,
    H,
    I,
    J,
    K,
    L,
    M,
    N,
    O,
    P,
    Q,
    R,
    S,
    T,
    U,
    V,
    W,
    X,
    Y,
    Z,

    LeftBracket = 91,
    Backslash = 92,
    RightBracket = 93,
    GraveAccent = 96,

    Escape = 256,
    Enter = 257,
    Tab = 258,
    Backspace = 259,
    Insert = 260,
    Delete = 261,
    Right = 262,
    Left = 263,
    Down = 264,
    Up = 265,
    PageUp = 266,
    PageDown = 267,
    Home = 268,
    End = 269,
    CapsLock = 280,
    ScrollLock = 281,
    NumLock = 282,
    PrintScreen = 283,
    Pause = 284,

    F1 = 290,
    F2,
    F3,
    F4,
    F5,
    F6,
    F7,
    F8,
    F9,
    F10,
    F11,
    F12,

    LeftShift = 340,
    LeftControl = 341,
    LeftAlt = 342,
    LeftSuper = 343,
    RightShift = 344,
    RightControl = 345,
    RightAlt = 346,
    RightSuper = 347,
};

enum class MouseButton : std::uint8_t {
    Left = 0,
    Right = 1,
    Middle = 2,
    Button4 = 3,
    Button5 = 4,
    Button6 = 5,
    Button7 = 6,
    Button8 = 7,
};

// Modifier bit flags for KeyEvent/TextEvent.
inline constexpr std::uint8_t kModShift = 0x01;
inline constexpr std::uint8_t kModControl = 0x02;
inline constexpr std::uint8_t kModAlt = 0x04;
inline constexpr std::uint8_t kModSuper = 0x08;
inline constexpr std::uint8_t kModCapsLock = 0x10;
inline constexpr std::uint8_t kModNumLock = 0x20;

enum class EventType : std::uint8_t {
    None = 0,
    WindowClose,
    WindowResize,            // logical window size (UI layout)
    WindowFramebufferResize, // drawable pixels (viewport, camera aspect)
    WindowFocus,
    WindowLostFocus,
    WindowMinimized,
    WindowRestored,
    KeyPress,
    KeyRelease,
    TextInput,
    MouseButtonPress,
    MouseButtonRelease,
    MouseMove,
    MouseScroll,
    MouseRawMove,
};

struct Event {
    virtual ~Event(); // out-of-line in events.cpp (typeinfo anchor)

    virtual EventType type() const = 0;
    virtual const char* name() const = 0;

    // A handler may set this to stop further processing. Window close is the
    // one event where it is meaningful today: a handled close event does not
    // close the window (confirm-dialogs use it).
    bool handled = false;
};

// --- Window events ----------------------------------------------------------
struct WindowCloseEvent final : Event {
    EventType type() const override
    {
        return EventType::WindowClose;
    }
    const char* name() const override
    {
        return "WindowClose";
    }
};

struct WindowResizeEvent final : Event {
    WindowResizeEvent(int w, int h) : width(w), height(h) {}

    EventType type() const override
    {
        return EventType::WindowResize;
    }
    const char* name() const override
    {
        return "WindowResize";
    }

    int width;
    int height;
};

// Drawable-area size in pixels, which differs from the window size on scaled
// displays (M1-10). Viewports and camera aspect ratios must use this.
struct FramebufferResizeEvent final : Event {
    FramebufferResizeEvent(int w, int h) : width(w), height(h) {}

    EventType type() const override
    {
        return EventType::WindowFramebufferResize;
    }
    const char* name() const override
    {
        return "WindowFramebufferResize";
    }

    int width;
    int height;
};

struct WindowFocusEvent final : Event {
    EventType type() const override
    {
        return EventType::WindowFocus;
    }
    const char* name() const override
    {
        return "WindowFocus";
    }
};

struct WindowLostFocusEvent final : Event {
    EventType type() const override
    {
        return EventType::WindowLostFocus;
    }
    const char* name() const override
    {
        return "WindowLostFocus";
    }
};

struct WindowMinimizedEvent final : Event {
    EventType type() const override
    {
        return EventType::WindowMinimized;
    }
    const char* name() const override
    {
        return "WindowMinimized";
    }
};

struct WindowRestoredEvent final : Event {
    EventType type() const override
    {
        return EventType::WindowRestored;
    }
    const char* name() const override
    {
        return "WindowRestored";
    }
};

// --- Keyboard events --------------------------------------------------------
struct KeyPressEvent final : Event {
    KeyPressEvent(Key k, int scan, std::uint8_t mods, bool repeat = false)
        : key(k), scancode(scan), modifiers(mods), isRepeat(repeat)
    {
    }

    EventType type() const override
    {
        return EventType::KeyPress;
    }
    const char* name() const override
    {
        return "KeyPress";
    }

    Key key;
    int scancode;
    std::uint8_t modifiers;
    bool isRepeat;
};

struct KeyReleaseEvent final : Event {
    KeyReleaseEvent(Key k, int scan, std::uint8_t mods) : key(k), scancode(scan), modifiers(mods) {}

    EventType type() const override
    {
        return EventType::KeyRelease;
    }
    const char* name() const override
    {
        return "KeyRelease";
    }

    Key key;
    int scancode;
    std::uint8_t modifiers;
};

// Unicode text input, separate from key events: this is what text fields read.
struct TextInputEvent final : Event {
    explicit TextInputEvent(std::uint32_t utf32Codepoint) : codepoint(utf32Codepoint) {}

    EventType type() const override
    {
        return EventType::TextInput;
    }
    const char* name() const override
    {
        return "TextInput";
    }

    std::uint32_t codepoint;
};

// --- Mouse events -----------------------------------------------------------
struct MouseButtonPressEvent final : Event {
    explicit MouseButtonPressEvent(MouseButton b) : button(b) {}

    EventType type() const override
    {
        return EventType::MouseButtonPress;
    }
    const char* name() const override
    {
        return "MouseButtonPress";
    }

    MouseButton button;
};

struct MouseButtonReleaseEvent final : Event {
    explicit MouseButtonReleaseEvent(MouseButton b) : button(b) {}

    EventType type() const override
    {
        return EventType::MouseButtonRelease;
    }
    const char* name() const override
    {
        return "MouseButtonRelease";
    }

    MouseButton button;
};

struct MouseMoveEvent final : Event {
    MouseMoveEvent(double xCoord, double yCoord) : x(xCoord), y(yCoord) {}

    EventType type() const override
    {
        return EventType::MouseMove;
    }
    const char* name() const override
    {
        return "MouseMove";
    }

    double x;
    double y;
};

// Raw (unaccelerated) motion while the cursor is captured. deltas are relative.
struct MouseRawMoveEvent final : Event {
    MouseRawMoveEvent(double deltaX, double deltaY) : dx(deltaX), dy(deltaY) {}

    EventType type() const override
    {
        return EventType::MouseRawMove;
    }
    const char* name() const override
    {
        return "MouseRawMove";
    }

    double dx;
    double dy;
};

struct MouseScrollEvent final : Event {
    MouseScrollEvent(double offsetX, double offsetY) : dx(offsetX), dy(offsetY) {}

    EventType type() const override
    {
        return EventType::MouseScroll;
    }
    const char* name() const override
    {
        return "MouseScroll";
    }

    double dx;
    double dy;
};

// Maps a window-library key code to the engine enum. Implemented by the
// platform layer and exposed for tests that synthesize native events.
Key keyFromNativeCode(int nativeCode);
MouseButton mouseButtonFromNativeCode(int nativeCode);
std::uint8_t modifiersFromNativeBits(int shift, int control, int alt, int super, int capsLock,
                                     int numLock);

} // namespace ge
