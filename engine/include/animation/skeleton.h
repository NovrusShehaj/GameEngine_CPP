// engine/include/animation/skeleton.h
// Skeleton and animation clip assets (M5-04).
//
// ozz-animation is the runtime (D-07). Its types stay behind this header for the
// same reason Jolt's do: gameplay and the headless server must not need ozz's
// include path, and the cooker is the only thing that parses source formats
// (D-12).
//
// A Skeleton owns a joint hierarchy in depth-first order with a parent index per
// joint, plus each joint's rest pose. A Clip owns sampled tracks for a skeleton.
// Both are immutable once built, so they can be shared across instances.
#pragma once

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace ge::animation
{

class Skeleton;
class Clip;
using SkeletonPtr = std::shared_ptr<const Skeleton>;
using ClipPtr = std::shared_ptr<const Clip>;

// One joint's local transform.
struct JointTransform {
    glm::vec3 translation{0.0f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 scale{1.0f};
};

// A skeleton's static description. Joints are in depth-first order, so a joint's
// parent always has a lower index.
struct SkeletonData {
    std::vector<std::string> jointNames;
    // Parent index per joint; -1 for the root.
    std::vector<std::int16_t> jointParents;
    std::vector<JointTransform> restPoses;

    std::size_t jointCount() const noexcept
    {
        return jointNames.size();
    }
    bool valid() const noexcept
    {
        return !jointNames.empty() && jointNames.size() == jointParents.size() &&
               jointNames.size() == restPoses.size();
    }
    // Index of a joint by name, or -1.
    int findJoint(std::string_view name) const;
};

// One animation clip: per-joint translation/rotation/scale tracks sampled at
// `sampleRate`, plus float tracks for animation events.
struct ClipData {
    std::string name;
    float duration = 0.0f;
    float sampleRate = 30.0f;
    // Per joint, per sample. Sizes are jointCount * sampleCount.
    std::size_t jointCount = 0;
    std::size_t sampleCount = 0;
    std::vector<glm::vec3> translations;
    std::vector<glm::quat> rotations;
    std::vector<glm::vec3> scales;
    // Optional event tracks: a named float curve that gameplay samples to fire
    // footsteps, weapon sounds and the like.
    struct EventTrack {
        std::string name;
        std::vector<float> values; // one per sample
        float threshold = 0.5f;
    };
    std::vector<EventTrack> eventTracks;

    bool valid() const noexcept
    {
        return jointCount > 0 && sampleCount > 0 &&
               translations.size() == jointCount * sampleCount &&
               rotations.size() == jointCount * sampleCount &&
               scales.size() == jointCount * sampleCount;
    }
    float sampleTime(std::size_t sample) const noexcept
    {
        return sampleRate > 0.0f ? static_cast<float>(sample) / sampleRate : 0.0f;
    }
};

// An immutable, shared skeleton.
class Skeleton
{
public:
    explicit Skeleton(SkeletonData data);
    ~Skeleton();

    Skeleton(const Skeleton&) = delete;
    Skeleton& operator=(const Skeleton&) = delete;
    Skeleton(Skeleton&&) = delete;
    Skeleton& operator=(Skeleton&&) = delete;

    const SkeletonData& data() const noexcept
    {
        return m_data;
    }
    std::size_t jointCount() const noexcept
    {
        return m_data.jointCount();
    }
    int findJoint(std::string_view name) const
    {
        return m_data.findJoint(name);
    }
    // The ozz skeleton, for the runtime jobs. Opaque so this header stays
    // ozz-free.
    const void* ozzSkeleton() const noexcept;

private:
    friend SkeletonPtr buildSkeleton(SkeletonData data, std::string* outError);
    friend SkeletonPtr buildSkeletonFromCooked(const SkeletonData& data, std::string* outError);

    SkeletonData m_data;
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

// An immutable, shared clip.
class Clip
{
public:
    explicit Clip(ClipData data);
    ~Clip();

    Clip(const Clip&) = delete;
    Clip& operator=(const Clip&) = delete;
    Clip(Clip&&) = delete;
    Clip& operator=(Clip&&) = delete;

    const ClipData& data() const noexcept
    {
        return m_data;
    }
    const std::string& name() const noexcept
    {
        return m_data.name;
    }
    float duration() const noexcept
    {
        return m_data.duration;
    }
    // The ozz animation, for the runtime jobs.
    const void* ozzAnimation() const noexcept;

private:
    friend ClipPtr buildClip(ClipData data, const Skeleton& skeleton, std::string* outError);
    friend ClipPtr buildClipFromCooked(const ClipData& data, const Skeleton& skeleton,
                                       std::string* outError);

    ClipData m_data;
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

// Builds a skeleton from its data, validating the hierarchy (parents precede
// children, exactly one root). Returns null on invalid data.
//
// Only the tools side (gecook) can define this: it runs ozz's offline
// SkeletonBuilder, which the shipped runtime does not carry (D-12). The runtime
// constructs skeletons from cooked payloads through `buildSkeletonFromCooked`.
SkeletonPtr buildSkeleton(SkeletonData data, std::string* outError = nullptr);
// Builds a clip from its data, validating the track sizes against `skeleton`.
// Tools-only, for the same reason as buildSkeleton.
ClipPtr buildClip(ClipData data, const Skeleton& skeleton, std::string* outError = nullptr);

// Runtime builders (R5-01). Both are defined in libengine and run ozz's runtime
// `Skeleton::Load` / `Animation::Load` over an in-memory archive, which is why
// the shipped runtime can construct these objects at all.
SkeletonPtr buildSkeletonFromCooked(const SkeletonData& data, std::string* outError = nullptr);
ClipPtr buildClipFromCooked(const ClipData& data, const Skeleton& skeleton,
                            std::string* outError = nullptr);

} // namespace ge::animation
