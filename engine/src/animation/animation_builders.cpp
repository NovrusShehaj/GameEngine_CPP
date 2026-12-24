// engine/src/animation/animation_builders.cpp
// Skeleton and Clip construction over ozz-animation's offline builders (M5-04).
//
// This file is compiled only into the tools target (gecook), never into
// libengine: the runtime reads cooked animation data and must not carry the
// offline baking path (D-12). It is the only place the cooker needs ozz's
// offline headers.
#include "animation/skeleton.h"

#include "animation_internal.h"

#include "core/log.h"

#include <ozz/animation/offline/animation_builder.h>
#include <ozz/animation/offline/raw_animation.h>
#include <ozz/animation/offline/raw_skeleton.h>
#include <ozz/animation/offline/skeleton_builder.h>
#include <ozz/animation/runtime/animation.h>
#include <ozz/animation/runtime/skeleton.h>
#include <ozz/base/maths/soa_transform.h>

#include <algorithm>
#include <cmath>

namespace ge::animation
{
namespace
{

ozz::math::Float3 toOzz(const glm::vec3& v)
{
    return ozz::math::Float3(v.x, v.y, v.z);
}

ozz::math::Quaternion toOzz(const glm::quat& q)
{
    return ozz::math::Quaternion(q.x, q.y, q.z, q.w);
}

} // namespace

SkeletonPtr buildSkeleton(SkeletonData data, std::string* outError)
{
    if (!data.valid()) {
        if (outError != nullptr) {
            *outError = "skeleton data is inconsistent (names, parents and rest poses must match)";
        }
        return nullptr;
    }
    if (data.jointCount() > static_cast<std::size_t>(ozz::animation::Skeleton::kMaxJoints)) {
        if (outError != nullptr) {
            *outError = "skeleton exceeds ozz's joint limit";
        }
        return nullptr;
    }

    // Validate the hierarchy: exactly one root, and every parent precedes its
    // child (ozz requires depth-first order).
    std::size_t rootCount = 0;
    for (std::size_t i = 0; i < data.jointParents.size(); ++i) {
        const std::int16_t parent = data.jointParents[i];
        if (parent == -1) {
            ++rootCount;
        } else if (parent < 0 || static_cast<std::size_t>(parent) >= i) {
            if (outError != nullptr) {
                *outError = "joint " + std::to_string(i) + " has parent " + std::to_string(parent) +
                            ", which does not precede it";
            }
            return nullptr;
        }
    }
    if (rootCount != 1) {
        if (outError != nullptr) {
            *outError =
                "skeleton must have exactly one root joint, found " + std::to_string(rootCount);
        }
        return nullptr;
    }

    // Build the tree in one forward pass. Parents always precede children (the
    // hierarchy is validated above), so a joint's parent already exists when it
    // is attached. The path from the root is walked fresh for every joint
    // rather than caching pointers, because appending a child can reallocate
    // the parent's child vector and invalidate every pointer into it.
    ozz::animation::offline::RawSkeleton raw;
    raw.roots.resize(1);

    auto fillJoint = [&data](ozz::animation::offline::RawSkeleton::Joint& joint,
                             std::size_t index) {
        joint.name = data.jointNames[index].c_str();
        joint.transform.translation = toOzz(data.restPoses[index].translation);
        joint.transform.rotation = toOzz(data.restPoses[index].rotation);
        joint.transform.scale = toOzz(data.restPoses[index].scale);
    };
    fillJoint(raw.roots[0], 0);

    // `childSlot[i]` is the index of joint i inside its parent's child list.
    std::vector<std::size_t> childSlot(data.jointCount(), 0);

    for (std::size_t i = 1; i < data.jointCount(); ++i) {
        const std::size_t parent = static_cast<std::size_t>(data.jointParents[i]);

        // Walk from the root down to `parent`, following the recorded slots.
        // The chain is built root-first, then traversed in reverse.
        std::vector<std::size_t> chain;
        for (std::size_t node = parent;; node = static_cast<std::size_t>(data.jointParents[node])) {
            chain.push_back(node);
            if (data.jointParents[node] == -1) {
                break;
            }
        }
        ozz::animation::offline::RawSkeleton::Joint* parentJoint = &raw.roots[0];
        for (auto it = chain.rbegin() + 1; it != chain.rend(); ++it) {
            parentJoint = &parentJoint->children[childSlot[*it]];
        }

        parentJoint->children.resize(parentJoint->children.size() + 1);
        fillJoint(parentJoint->children.back(), i);
        childSlot[i] = parentJoint->children.size() - 1;
    }

    if (!raw.Validate()) {
        if (outError != nullptr) {
            *outError = "ozz rejected the raw skeleton";
        }
        return nullptr;
    }

    ozz::animation::offline::SkeletonBuilder builder;
    ozz::unique_ptr<ozz::animation::Skeleton> ozzSkeleton = builder(raw);
    if (!ozzSkeleton) {
        if (outError != nullptr) {
            *outError = "ozz failed to build the skeleton";
        }
        return nullptr;
    }

    auto skeleton = std::make_shared<Skeleton>(std::move(data));
    skeleton->m_impl->skeleton = std::move(*ozzSkeleton);
    return skeleton;
}

ClipPtr buildClip(ClipData data, const Skeleton& skeleton, std::string* outError)
{
    if (!data.valid()) {
        if (outError != nullptr) {
            *outError = "clip data is inconsistent (track sizes do not match joint/sample counts)";
        }
        return nullptr;
    }
    if (data.jointCount != skeleton.jointCount()) {
        if (outError != nullptr) {
            *outError = "clip has " + std::to_string(data.jointCount) +
                        " joints but the skeleton has " + std::to_string(skeleton.jointCount());
        }
        return nullptr;
    }

    ozz::animation::offline::RawAnimation raw;
    raw.duration = data.duration;
    raw.tracks.resize(data.jointCount);

    for (std::size_t joint = 0; joint < data.jointCount; ++joint) {
        ozz::animation::offline::RawAnimation::JointTrack& track = raw.tracks[joint];
        track.translations.resize(data.sampleCount);
        track.rotations.resize(data.sampleCount);
        track.scales.resize(data.sampleCount);
        for (std::size_t sample = 0; sample < data.sampleCount; ++sample) {
            const std::size_t index = joint * data.sampleCount + sample;
            const float time = data.sampleTime(sample);
            track.translations[sample] = {time, toOzz(data.translations[index])};
            track.rotations[sample] = {time, toOzz(data.rotations[index])};
            track.scales[sample] = {time, toOzz(data.scales[index])};
        }
    }

    if (!raw.Validate()) {
        if (outError != nullptr) {
            *outError = "ozz rejected the raw animation";
        }
        return nullptr;
    }

    ozz::animation::offline::AnimationBuilder builder;
    ozz::unique_ptr<ozz::animation::Animation> ozzAnimation = builder(raw);
    if (!ozzAnimation) {
        if (outError != nullptr) {
            *outError = "ozz failed to build the animation";
        }
        return nullptr;
    }

    auto clip = std::make_shared<Clip>(std::move(data));
    clip->m_impl->animation = std::move(*ozzAnimation);
    return clip;
}

} // namespace ge::animation
