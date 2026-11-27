// engine/include/core/Transform.h
// Transform v2 (M2-06, D-13).
//
// Changes from the M1 component:
//  - Rotation is a quaternion, so composed rotations do not suffer the gimbal
//    lock and interpolation problems of Euler angles. Euler setters are kept
//    for authoring convenience and convert immediately.
//  - Position is double precision at the scene level. Large worlds lose
//    centimetre precision in float by a few kilometres; the GPU still receives
//    a camera-relative float matrix (that conversion is M3's job).
//  - World matrices are cached and only recomputed when a dirty bit is set.
//    Dirty propagates down to descendants, so a moved parent costs one update
//    per descendant rather than a full chain walk per query.
//
// M1 recomputed the whole parent chain on every worldMatrix() call.
#pragma once

#include "ecs/Entity.h"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace ge
{

// Double-precision world position (D-13).
using WorldPosition = glm::dvec3;

// Hierarchy component: parent plus child list, in ECS storage so a system with
// signature {Transform} and one with {Transform, Hierarchy} agree.
struct Hierarchy {
    EntityIndex parent = kInvalidEntityIndex;
    std::vector<EntityIndex> children;

    bool isRoot() const
    {
        return parent == kInvalidEntityIndex;
    }
};

struct Name {
    std::string value;
};

class Transform
{
public:
    Transform() = default;

    explicit Transform(const WorldPosition& position) : m_position(position) {}

    Transform(const WorldPosition& position, const glm::quat& rotation, const glm::vec3& scale)
        : m_position(position), m_rotation(rotation), m_scale(scale)
    {
    }

    // --- Position (double precision) --------------------------------------
    const WorldPosition& position() const
    {
        return m_position;
    }
    void setPosition(const WorldPosition& position)
    {
        m_position = position;
        markDirty();
    }

    // --- Rotation (quaternion) --------------------------------------------
    const glm::quat& rotation() const
    {
        return m_rotation;
    }
    void setRotation(const glm::quat& rotation)
    {
        // Already-unit input is stored bit-for-bit (M4-04): renormalizing a unit
        // quaternion can change its last bits, which would make a saved level
        // differ after one load/save round trip. The tolerance is a few ulps of
        // 1.0f, the residual glm::normalize itself leaves.
        const float lengthSq = glm::dot(rotation, rotation);
        m_rotation = (std::abs(lengthSq - 1.0f) <= 4.0e-7f) ? rotation : glm::normalize(rotation);
        markDirty();
        m_worldDirty = true;
    }
    // Euler angles in radians in GLM's convention (x=pitch, y=yaw, z=roll), the
    // same one glm::eulerAngles reports, so the getter and setter round-trip.
    // Convenience for authoring; stored as a quaternion.
    glm::vec3 eulerAngles() const
    {
        return glm::eulerAngles(m_rotation);
    }
    void setEulerAngles(const glm::vec3& radians)
    {
        // The angles go to GLM unchanged. Swapping x and z here (the M2-06
        // version) turned a pitch request into a roll.
        const glm::quat q = glm::quat(radians);
        setRotation(q);
    }

    // --- Scale ------------------------------------------------------------
    const glm::vec3& scale() const
    {
        return m_scale;
    }
    void setScale(const glm::vec3& scale)
    {
        m_scale = scale;
        markDirty();
    }

    // Convenience accessors kept so call sites can read components without
    // caring whether they are stored as Euler or quaternion.
    glm::vec3 positionF() const
    {
        return glm::vec3(static_cast<float>(m_position.x), static_cast<float>(m_position.y),
                         static_cast<float>(m_position.z));
    }

    // --- Matrices ---------------------------------------------------------
    // Local (parent-relative) matrix. Camera-relative float conversion happens
    // at the renderer boundary, not here.
    glm::mat4 localMatrix() const
    {
        glm::mat4 m = glm::translate(glm::mat4(1.0f), positionF());
        m *= glm::mat4_cast(m_rotation);
        return glm::scale(m, m_scale);
    }

    // Cached world matrix, valid after Scene refreshed the hierarchy.
    const glm::mat4& worldMatrix() const
    {
        return m_worldMatrix;
    }
    const WorldPosition& worldPosition() const
    {
        return m_worldPosition;
    }

    // --- Dirty propagation ------------------------------------------------
    bool isDirty() const
    {
        return m_dirty;
    }
    void clearDirty()
    {
        m_dirty = false;
        m_worldDirty = false;
    }
    bool isWorldDirty() const
    {
        return m_worldDirty;
    }
    void markWorldDirty()
    {
        m_worldDirty = true;
    }

    // Version-based invalidation (M2-06). A transform is stale when its own
    // local data changed, or when the parent version it composed against no
    // longer matches the parent's current version. This catches ancestor
    // changes without walking descendants on every mutation, and it also
    // catches direct field access that bypassed the setters.
    std::uint64_t worldVersion() const
    {
        return m_worldVersion;
    }
    std::uint64_t parentVersionUsed() const
    {
        return m_parentVersionUsed;
    }

    // Set by the scene when hierarchy composition changed.
    void setWorld(const glm::mat4& world, const WorldPosition& worldPos,
                  std::uint64_t parentVersion)
    {
        m_worldMatrix = world;
        m_worldPosition = worldPos;
        m_parentVersionUsed = parentVersion;
        m_worldDirty = false;
        m_dirty = false;
        m_worldVersion = ++s_nextVersion;
    }

    // Forces the next composition to recompute this transform.
    void invalidateWorld()
    {
        m_worldDirty = true;
        m_worldVersion = ++s_nextVersion;
    }

    // Composition from an ancestor chain ordered immediate parent first, as
    // Scene::ancestors returns it: world = root * ... * parent * local. Kept for
    // on-demand queries between update passes. (Walking the chain root-first
    // while left-multiplying produced parent * ... * root * local, which is
    // wrong for any chain deeper than one parent.)
    glm::mat4 composeWorld(const std::vector<const Transform*>& ancestors) const
    {
        glm::mat4 m = localMatrix();
        for (const Transform* ancestor : ancestors) {
            m = ancestor->localMatrix() * m;
        }
        return m;
    }

private:
    void markDirty()
    {
        m_dirty = true;
        m_worldDirty = true;
        m_worldVersion = ++s_nextVersion;
    }

    // Process-wide monotonic version counter. Only equality is ever compared,
    // so wraparound is not a practical concern.
    static inline std::uint64_t s_nextVersion = 1;

    WorldPosition m_position{0.0, 0.0, 0.0}; // double precision (D-13)
    glm::quat m_rotation{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 m_scale{1.0f, 1.0f, 1.0f};

    // Cached world state (M2-06).
    mutable glm::mat4 m_worldMatrix{1.0f};
    mutable WorldPosition m_worldPosition{0.0, 0.0, 0.0};

    std::uint64_t m_worldVersion = 0;
    std::uint64_t m_parentVersionUsed = 0;
    bool m_dirty = true;
    bool m_worldDirty = true;
};

} // namespace ge
