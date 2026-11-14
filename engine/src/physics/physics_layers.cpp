// engine/src/physics/physics_layers.cpp
// Collision layer matrix (M5-01).
#include "physics/physics_layers.h"

namespace ge::physics
{

LayerMask defaultCollisionMask(ObjectLayer layer) noexcept
{
    const LayerMask all = kAllLayers;
    const LayerMask staticOnly = layerBit(ObjectLayer::Static);
    const LayerMask dynamic = layerBit(ObjectLayer::Dynamic);
    const LayerMask character = layerBit(ObjectLayer::Character);
    const LayerMask debris = layerBit(ObjectLayer::Debris);
    const LayerMask projectile = layerBit(ObjectLayer::Projectile);
    const LayerMask sensor = layerBit(ObjectLayer::Sensor);
    const LayerMask player = layerBit(ObjectLayer::Player);

    switch (layer) {
    case ObjectLayer::Static:
        // Level geometry blocks everything that can move, and nothing else.
        return dynamic | character | debris | projectile | player;
    case ObjectLayer::Dynamic:
        // Movers see triggers so a trigger volume can detect them; the sensor
        // flag is what stops a trigger from pushing.
        return all & ~sensor;
    case ObjectLayer::Character:
        return all & ~sensor;
    case ObjectLayer::Trigger:
        // A trigger detects movers. It never pairs with another trigger or a
        // sensor, so nested volumes do not double-fire.
        return dynamic | character | debris | projectile | player;
    case ObjectLayer::Debris:
        // Debris is cosmetic: no debris-debris pairs, no projectile pairs.
        return staticOnly | dynamic | character | player;
    case ObjectLayer::Projectile:
        return all & ~debris & ~projectile & ~sensor;
    case ObjectLayer::Sensor:
        return dynamic | character | debris | projectile | player;
    case ObjectLayer::Player:
        return all & ~sensor;
    default:
        // Custom layers collide with everything by default; game code narrows
        // them per body.
        return all;
    }
}

bool layersCollide(ObjectLayer layer, LayerMask layerMask, ObjectLayer other,
                   LayerMask otherMask) noexcept
{
    const LayerMask a = layerBit(layer);
    const LayerMask b = layerBit(other);
    // Both sides must accept the other. This is stricter than Jolt's default
    // (which asks only one side) and is what makes "trigger never pushes" hold
    // even if one side's mask is left at kAllLayers by mistake.
    return (layerMask & b) != 0 && (otherMask & a) != 0;
}

} // namespace ge::physics
