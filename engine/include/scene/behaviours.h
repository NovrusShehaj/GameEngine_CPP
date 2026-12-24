// engine/include/scene/behaviours.h
// Engine-provided behaviours (M4-05): simulation the editor's play mode and
// games can run before gameplay modules arrive in M5 (D-11).
#pragma once

#include "core/Scene.h"

#include <cstddef>

namespace ge::scene
{

// Rotates every entity with RotatorComponent around its axis (local space).
// Returns the number of entities rotated.
std::size_t updateRotators(Scene& scene, double deltaSeconds);

// One fixed step of every built-in behaviour, then the transform hierarchy.
void stepBuiltinBehaviours(Scene& scene, double deltaSeconds);

} // namespace ge::scene
