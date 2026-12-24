// engine/include/ecs/Component.h
// Component type identity (PR-05). Components are plain value types; there is
// no polymorphic base. Each component type gets a unique, process-wide id from
// ONE shared counter (the previous per-type counters all started at 0, so
// distinct types collided). At most kMaxComponentTypes distinct component
// types can be used per process; exceeding the bound is a hard error.
#pragma once

#include <cstdint>

#include "ecs/Entity.h" // EntityIndex (used by pool interface users)

namespace ge
{

using ComponentTypeId = std::uint8_t;

// At most 64 distinct component types per process (matches the signature width).
inline constexpr ComponentTypeId kMaxComponentTypes = 64;

// Implemented in ecs_manager.cpp; allocates the next shared type id.
// Throws std::runtime_error when the kMaxComponentTypes bound is exceeded.
ComponentTypeId allocateComponentTypeId();

namespace detail
{
// Note: `id()` uses a function-local static initialized from the shared
// counter, so every component type resolves its id exactly once, process-wide.
} // namespace detail

template <typename T>
struct ComponentType {
    static ComponentTypeId id()
    {
        static const ComponentTypeId s_id = allocateComponentTypeId();
        return s_id;
    }
};

} // namespace ge
