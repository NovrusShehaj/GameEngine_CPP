// engine/src/animation/skeleton.cpp
// Skeleton and Clip construction over ozz-animation (M5-04).
//
// The engine's own data structures (SkeletonData, ClipData) are the source of
// truth; ozz objects are built from them once and then only sampled. That keeps
// the asset format independent of ozz's internal layout, which matters because
// the cooker writes these and the runtime reads them.
#include "animation/skeleton.h"

#include "animation_internal.h"

namespace ge::animation
{

int SkeletonData::findJoint(std::string_view name) const
{
    for (std::size_t i = 0; i < jointNames.size(); ++i) {
        if (jointNames[i] == name) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

// ---------------------------------------------------------------------------
// Skeleton
// ---------------------------------------------------------------------------
Skeleton::Skeleton(SkeletonData data) : m_data(std::move(data)), m_impl(std::make_unique<Impl>())
{
}

Skeleton::~Skeleton() = default;

const void* Skeleton::ozzSkeleton() const noexcept
{
    return m_impl ? static_cast<const void*>(&m_impl->skeleton) : nullptr;
}

// ---------------------------------------------------------------------------
// Clip
// ---------------------------------------------------------------------------
Clip::Clip(ClipData data) : m_data(std::move(data)), m_impl(std::make_unique<Impl>()) {}

Clip::~Clip() = default;

const void* Clip::ozzAnimation() const noexcept
{
    return m_impl ? static_cast<const void*>(&m_impl->animation) : nullptr;
}

// The builders live in animation_builders.cpp, which is compiled only into the
// tools (the cooker), never into the runtime: the runtime must not carry a
// source-format parser or an offline baker (D-12).

} // namespace ge::animation
