// games/capstone_fps/common/saved_bindings.h
// The client's saved controls (gefps-bindings.cfg) applied over its defaults.
#pragma once

#include "core/input_mapping.h"

#include <string>
#include <string_view>
#include <utility>

namespace capstone
{

// Parses `text` into `out`: the saved bindings, plus the default binding of
// any control added since the file was written. A bindings file holds
// bindings only, and deserialize() leaves a mapping with no active context;
// every Gameplay binding is gated on its context, so the defaults' active
// contexts carry over (without them movement, firing and Escape do nothing).
// False, with `out` untouched, when the text does not parse.
inline bool applySavedBindings(const ge::InputMapping& defaults, std::string_view text,
                               ge::InputMapping& out, std::string* error = nullptr)
{
    ge::InputMapping loaded;
    if (!loaded.deserialize(text, error)) {
        return false;
    }
    const auto hasAction = [&](const std::string& name) {
        for (const auto& b : loaded.actionBindings()) {
            if (b.action == name) {
                return true;
            }
        }
        return false;
    };
    for (const auto& b : defaults.actionBindings()) {
        if (!hasAction(b.action)) {
            loaded.bindAction(b.action, b.sources, b.context);
        }
    }
    for (const std::string& context : defaults.activeContexts()) {
        loaded.pushContext(context); // bottom of the stack first, so the order holds
    }
    out = std::move(loaded);
    return true;
}

} // namespace capstone
