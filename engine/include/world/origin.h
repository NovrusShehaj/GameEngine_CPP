// engine/include/world/origin.h
// M7-02 Origin handling: keep floating-point physics and scene coordinates
// near zero while the world is kilometres wide (built on D-13).
//
// The scene and gameplay code store *absolute* world positions in double
// precision. The GPU already receives camera-relative floats, so rendering is
// stable without rebasing. Physics is different: Jolt's `RVec3` is single
// precision in this build, so a body 20 km from the origin loses millimetres
// of precision and the solver starts to jitter. `WorldOrigin` periodically
// moves the simulation's coordinate origin to a grid point near the player and
// subtracts that offset from every root transform, every physics body, and the
// camera. Game code that needs the absolute position adds `offset()` back.
//
// Rebasing is deliberately explicit: `rebaseWorld` performs one atomic move
// after `WorldOrigin::update` decides it is needed. Nothing else in the frame
// observes a half-rebased world.
#pragma once

#include "core/Transform.h"
#include "ecs/Entity.h"

#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>

namespace ge
{
class Scene;
class Camera;
} // namespace ge

namespace ge::physics
{
class PhysicsWorld;
}

namespace ge::world
{

struct OriginConfig {
    // A rebase happens when the focus is farther than this from the current
    // origin. 2 km keeps float spacing below ~0.25 mm in Jolt.
    double rebaseDistance = 2048.0;
    // The new origin snaps to this grid, so repeated rebases are deterministic
    // and the origin does not chase sub-metre camera motion.
    double gridSize = 1024.0;
    // Never rebase for a delta smaller than this (protects against oscillation
    // exactly at the threshold).
    double minRebaseDelta = 1.0;
};

struct OriginRebase {
    bool rebased = false;
    glm::dvec3 oldOffset{0.0};
    glm::dvec3 newOffset{0.0};
    glm::dvec3 delta{0.0}; // newOffset - oldOffset; subtract from local positions

    explicit operator bool() const noexcept
    {
        return rebased;
    }
};

// Owns the current origin offset. Not thread-safe: it is main-thread state.
class WorldOrigin
{
public:
    explicit WorldOrigin(OriginConfig config = {});

    const OriginConfig& config() const noexcept
    {
        return m_config;
    }
    void setConfig(const OriginConfig& config)
    {
        m_config = config;
    }

    const glm::dvec3& offset() const noexcept
    {
        return m_offset;
    }
    void reset(const glm::dvec3& offset = glm::dvec3(0.0)) noexcept
    {
        m_offset = offset;
    }

    // World position in the current local coordinate system (double precision).
    glm::dvec3 toLocal(const glm::dvec3& absoluteWorld) const noexcept
    {
        return absoluteWorld - m_offset;
    }
    glm::dvec3 toWorld(const glm::dvec3& local) const noexcept
    {
        return local + m_offset;
    }

    // Decides whether a rebase is due. Does not move anything: pass the result
    // to `rebaseWorld` (or apply the delta yourself if the world is not the
    // engine scene).
    OriginRebase update(const glm::dvec3& focusAbsoluteWorld) noexcept;

    // Forces a rebase to a specific origin. Returns false for a zero delta.
    OriginRebase rebaseTo(const glm::dvec3& newOffset) noexcept;

    std::uint64_t rebaseCount() const noexcept
    {
        return m_rebaseCount;
    }

private:
    OriginConfig m_config;
    glm::dvec3 m_offset{0.0};
    std::uint64_t m_rebaseCount = 0;
};

// Applies one origin move to the scene and physics world. Root transforms are
// shifted (children are relative and need no change), the physics bodies are
// teleported by `-delta` with interpolation history reset, and the camera, when
// supplied, is shifted too so every coordinate in the frame is consistent.
//
// The caller remains responsible for systems holding their own coordinates:
// characters (CharacterController::shiftOrigin), vehicles (read positions from
// physics, so no work), audio listeners (re-set after the shift), and streaming
// focus (pass an updated focus next frame).
struct OriginShiftReport {
    OriginRebase rebase;
    std::size_t sceneRootsMoved = 0;
    std::size_t physicsBodiesMoved = 0;
    bool cameraMoved = false;
};

OriginShiftReport rebaseWorld(Scene& scene, physics::PhysicsWorld& physics, WorldOrigin& origin,
                              const glm::dvec3& focusAbsoluteWorld, Camera* camera = nullptr);

// Subtracts `delta` from every root transform (entities without a parent).
// Returns how many roots were moved.
std::size_t rebaseSceneRoots(Scene& scene, const glm::dvec3& delta);

} // namespace ge::world
