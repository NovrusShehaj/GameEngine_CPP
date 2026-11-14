// engine/src/world/origin.cpp
#include "world/origin.h"

#include "core/Camera.h"
#include "core/Scene.h"
#include "physics/physics_world.h"

#include <algorithm>
#include <cmath>

namespace ge::world
{

WorldOrigin::WorldOrigin(OriginConfig config) : m_config(config)
{
    if (!(m_config.rebaseDistance > 0.0)) {
        m_config.rebaseDistance = 2048.0;
    }
    if (!(m_config.gridSize > 0.0)) {
        m_config.gridSize = 1024.0;
    }
    m_config.minRebaseDelta = std::max(m_config.minRebaseDelta, 0.0);
}

OriginRebase WorldOrigin::update(const glm::dvec3& focusAbsoluteWorld) noexcept
{
    if (!std::isfinite(focusAbsoluteWorld.x) || !std::isfinite(focusAbsoluteWorld.y) ||
        !std::isfinite(focusAbsoluteWorld.z)) {
        return {};
    }
    const glm::dvec3 local = focusAbsoluteWorld - m_offset;
    if (glm::length(local) <= m_config.rebaseDistance) {
        return {};
    }
    const glm::dvec3 snapped =
        glm::round(focusAbsoluteWorld / m_config.gridSize) * m_config.gridSize;
    OriginRebase rebase = rebaseTo(snapped);
    if (!rebase.rebased) {
        // If snapping produced the current offset (a focus exactly on the
        // threshold), move by one grid so the world makes progress.
        rebase = rebaseTo(snapped + glm::dvec3(m_config.gridSize, 0.0, 0.0));
    }
    return rebase;
}

OriginRebase WorldOrigin::rebaseTo(const glm::dvec3& newOffset) noexcept
{
    // Amount to subtract from every local position: newLocal = oldLocal - delta.
    const glm::dvec3 delta = newOffset - m_offset;
    if (glm::length(delta) < m_config.minRebaseDelta) {
        return {};
    }
    OriginRebase result;
    result.rebased = true;
    result.oldOffset = m_offset;
    result.newOffset = newOffset;
    result.delta = delta;
    m_offset = newOffset;
    ++m_rebaseCount;
    return result;
}

std::size_t rebaseSceneRoots(Scene& scene, const glm::dvec3& delta)
{
    ECSManager& ecs = scene.ecs();
    std::size_t moved = 0;
    const std::size_t slots = ecs.capacity();
    for (EntityIndex index = 0; index < static_cast<EntityIndex>(slots); ++index) {
        const Entity entity = ecs.findEntity(index);
        if (!ecs.isAlive(entity)) {
            continue;
        }
        const Hierarchy* hierarchy = ecs.tryGetComponent<Hierarchy>(entity);
        if (hierarchy != nullptr && hierarchy->parent != kInvalidEntityIndex) {
            continue;
        }
        Transform* transform = scene.transform(entity);
        if (transform == nullptr) {
            continue;
        }
        transform->setPosition(transform->position() - delta);
        ++moved;
    }
    if (moved > 0) {
        scene.updateTransforms();
    }
    return moved;
}

OriginShiftReport rebaseWorld(Scene& scene, physics::PhysicsWorld& physics, WorldOrigin& origin,
                              const glm::dvec3& focusAbsoluteWorld, Camera* camera)
{
    OriginShiftReport report;
    report.rebase = origin.update(focusAbsoluteWorld);
    if (!report.rebase.rebased) {
        return report;
    }
    report.sceneRootsMoved = rebaseSceneRoots(scene, report.rebase.delta);
    report.physicsBodiesMoved = physics.shiftOrigin(report.rebase.delta);
    if (camera != nullptr) {
        camera->setPosition(camera->position() - report.rebase.delta);
        camera->setTarget(camera->target() - report.rebase.delta);
        report.cameraMoved = true;
    }
    scene.updateTransforms();
    return report;
}

} // namespace ge::world
