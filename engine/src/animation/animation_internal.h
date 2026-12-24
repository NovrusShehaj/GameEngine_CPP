// engine/src/animation/animation_internal.h
// The ozz object storage for Skeleton and Clip, shared between the runtime
// accessors (skeleton.cpp) and the offline builders (animation_builders.cpp).
//
// The builders live on the tools side of the D-12 boundary, so they cannot be
// friends of the runtime classes without dragging the offline headers into the
// public header. Putting the Impl definitions here gives both translation units
// the same layout without exposing ozz to gameplay code.
#pragma once

#include <ozz/animation/runtime/animation.h>
#include <ozz/animation/runtime/skeleton.h>

namespace ge::animation
{

struct Skeleton::Impl {
    ozz::animation::Skeleton skeleton;
};

struct Clip::Impl {
    ozz::animation::Animation animation;
};

} // namespace ge::animation
