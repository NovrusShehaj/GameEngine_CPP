// engine/src/core/events.cpp
#include "core/events.h"

namespace ge
{

// Out-of-line base destructor anchors Event's vtable/typeinfo in the engine
// library so consumer translation units resolve it through normal linking.
Event::~Event() = default;

Key keyFromNativeCode(int nativeCode)
{
    // The engine's enum values are chosen to match the window library's key
    // codes for every key the engine names (M1-13 documents this). Values the
    // engine does not define become Unknown rather than leaking a foreign code
    // into game logic.
    if (nativeCode < 0 || nativeCode > 512) {
        return Key::Unknown;
    }
    switch (static_cast<Key>(nativeCode)) {
    case Key::Space:
    case Key::Apostrophe:
    case Key::Comma:
    case Key::Minus:
    case Key::Period:
    case Key::Slash:
    case Key::Num0:
    case Key::Num1:
    case Key::Num2:
    case Key::Num3:
    case Key::Num4:
    case Key::Num5:
    case Key::Num6:
    case Key::Num7:
    case Key::Num8:
    case Key::Num9:
    case Key::Semicolon:
    case Key::Equal:
    case Key::A:
    case Key::B:
    case Key::C:
    case Key::D:
    case Key::E:
    case Key::F:
    case Key::G:
    case Key::H:
    case Key::I:
    case Key::J:
    case Key::K:
    case Key::L:
    case Key::M:
    case Key::N:
    case Key::O:
    case Key::P:
    case Key::Q:
    case Key::R:
    case Key::S:
    case Key::T:
    case Key::U:
    case Key::V:
    case Key::W:
    case Key::X:
    case Key::Y:
    case Key::Z:
    case Key::LeftBracket:
    case Key::Backslash:
    case Key::RightBracket:
    case Key::GraveAccent:
    case Key::Escape:
    case Key::Enter:
    case Key::Tab:
    case Key::Backspace:
    case Key::Insert:
    case Key::Delete:
    case Key::Right:
    case Key::Left:
    case Key::Down:
    case Key::Up:
    case Key::PageUp:
    case Key::PageDown:
    case Key::Home:
    case Key::End:
    case Key::CapsLock:
    case Key::ScrollLock:
    case Key::NumLock:
    case Key::PrintScreen:
    case Key::Pause:
    case Key::F1:
    case Key::F2:
    case Key::F3:
    case Key::F4:
    case Key::F5:
    case Key::F6:
    case Key::F7:
    case Key::F8:
    case Key::F9:
    case Key::F10:
    case Key::F11:
    case Key::F12:
    case Key::LeftShift:
    case Key::LeftControl:
    case Key::LeftAlt:
    case Key::LeftSuper:
    case Key::RightShift:
    case Key::RightControl:
    case Key::RightAlt:
    case Key::RightSuper:
        return static_cast<Key>(nativeCode);
    case Key::Unknown:
        break;
    }
    return Key::Unknown;
}

MouseButton mouseButtonFromNativeCode(int nativeCode)
{
    if (nativeCode >= 0 && nativeCode < static_cast<int>(MouseButton::Button8) + 1) {
        return static_cast<MouseButton>(nativeCode);
    }
    return MouseButton::Left;
}

std::uint8_t modifiersFromNativeBits(int shift, int control, int alt, int super, int capsLock,
                                     int numLock)
{
    std::uint8_t mods = 0;
    if (shift != 0) {
        mods |= kModShift;
    }
    if (control != 0) {
        mods |= kModControl;
    }
    if (alt != 0) {
        mods |= kModAlt;
    }
    if (super != 0) {
        mods |= kModSuper;
    }
    if (capsLock != 0) {
        mods |= kModCapsLock;
    }
    if (numLock != 0) {
        mods |= kModNumLock;
    }
    return mods;
}

} // namespace ge
