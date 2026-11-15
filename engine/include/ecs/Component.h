// engine/include/ecs/Component.h
// Component type identity (PR-05). Components are plain value types; there is
// no polymorphic base. Each component type gets a unique, process-wide id from
// ONE shared counter (the previous per-type counters all started at 0, so
// distinct types collided). ECS v2 (M2-05): the count of component types is
// not fixed. Ids are 16-bit and every table indexed by them grows on demand.
#pragma once

#include <cstdint>

#include "ecs/Entity.h" // EntityIndex (used by pool interface users)

namespace ge
{

using ComponentTypeId = std::uint16_t;

// Implemented in ecs_manager.cpp; allocates the next shared type id.
// Thread-safe. Throws std::runtime_error only if 65,535 types are exhausted.
ComponentTypeId allocateComponentTypeId();

// Number of component type ids allocated so far in this process.
ComponentTypeId componentTypeCount();

template <typename T>
struct ComponentType {
    static ComponentTypeId id()
    {
        static const ComponentTypeId s_id = allocateComponentTypeId();
        return s_id;
    }
};

} // namespace ge
