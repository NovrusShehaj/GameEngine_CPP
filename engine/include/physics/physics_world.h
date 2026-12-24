// engine/include/physics/physics_world.h
// PhysicsWorld: the Jolt-backed simulation (M5-01).
//
// Design notes
//  - Jolt types never appear in this header. Everything here is engine-owned
//    (`glm`, `Entity`, `LayerMask`), so gameplay, the headless server and the
//    tests all compile without Jolt's include path. The implementation file is
//    the only place that includes `<Jolt/Jolt.h>`.
//  - The world is stepped at a fixed rate driven by FrameClock. Rendering
//    interpolates between the previous and current step transforms, so a
//    144 Hz display over a 60 Hz simulation shows smooth motion instead of
//    stutter. `interpolatedTransform` is what a renderer reads.
//  - Determinism: with Jolt built CROSS_PLATFORM_DETERMINISTIC, the same body
//    set, the same step order and the same fixed delta produce bit-identical
//    results. `stepCount()` and `stateHash()` expose that for tests and for the
//    dedicated server's future rollback.
//  - Every body is attached to an Entity. `userData` holds the entity index, so
//    a ray hit resolves back to the scene without a side table.
#pragma once

#include "core/Transform.h"
#include "ecs/Entity.h"
#include "physics/physics_layers.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace ge
{
class Scene;
}

namespace ge::physics
{

// Opaque Jolt handles. Defined in the implementation; the header only needs
// them to be complete for unique_ptr.
struct PhysicsWorldImpl;

// A body's motion type. Mirrors Jolt's EMotionType without exposing it.
enum class MotionType : std::uint8_t {
    Static = 0,    // never moves, infinite mass
    Kinematic = 1, // moved by code, pushes dynamics, unaffected by them
    Dynamic = 2,   // fully simulated
};

// Shape description for a body. Primitive shapes are fully described here;
// ConvexHull and TriangleMesh carry cooked geometry (see
// CookedCollisionShape in assets/cooked_formats.h).
struct ShapeDesc {
    enum class Kind : std::uint8_t {
        Box = 0,
        Sphere = 1,
        Capsule = 2,
        ConvexHull = 3,
        TriangleMesh = 4,
        HeightField = 5, // M7-03 terrain
    };

    Kind kind = Kind::Box;
    glm::vec3 halfExtents{0.5f, 0.5f, 0.5f}; // Box
    float radius = 0.5f;                     // Sphere, Capsule
    float halfHeight = 0.5f;                 // Capsule (cylindrical half-height)
    // ConvexHull: point cloud. TriangleMesh: triangle soup with `indices`.
    std::vector<glm::vec3> points;
    std::vector<std::uint32_t> indices;
    // HeightField: sampleCount x sampleCount heights in row-major order.
    // Local x = xIndex * heightSampleSpacing, local z = zIndex * spacing; the
    // body position supplies the origin.
    std::vector<float> heightSamples;
    std::uint32_t heightSampleCount = 0;
    float heightSampleSpacing = 1.0f;

    static ShapeDesc box(const glm::vec3& halfExtents);
    static ShapeDesc sphere(float radius);
    // `halfHeight` is the half-height of the cylindrical section, so the total
    // capsule height is 2*(halfHeight + radius).
    static ShapeDesc capsule(float radius, float halfHeight);
    static ShapeDesc convexHull(std::vector<glm::vec3> points);
    static ShapeDesc triangleMesh(std::vector<glm::vec3> points,
                                  std::vector<std::uint32_t> indices);
    static ShapeDesc heightField(std::vector<float> samples, std::uint32_t sampleCount,
                                 float sampleSpacing);
};

// Body creation parameters.
struct BodyDesc {
    ShapeDesc shape;
    MotionType motion = MotionType::Static;
    ObjectLayer layer = ObjectLayer::Static;
    LayerMask collisionMask = kAllLayers;
    glm::dvec3 position{0.0};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 linearVelocity{0.0f};
    glm::vec3 angularVelocity{0.0f};
    float friction = 0.5f;
    float restitution = 0.0f;
    float linearDamping = 0.05f;
    float angularDamping = 0.05f;
    float gravityFactor = 1.0f;
    // Explicit mass in kg; 0 derives it from shape volume and density. Required
    // for meshes and heightfields, and used by vehicles to keep a car's mass
    // independent of its bounding box.
    float mass = 0.0f;
    bool isSensor = false; // overlap events only, no contact response
    bool allowSleeping = true;
    bool startActive = true;
    // Entity this body belongs to. Stored as the body's user data so queries
    // resolve back to the scene.
    Entity entity;
};

// Result of a ray cast.
struct RayHit {
    bool hit = false;
    float fraction = 1.0f;    // along the ray, in [0, 1]
    glm::dvec3 position{0.0}; // world-space hit point
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    Entity entity;            // invalid when the body has no entity
    std::uint32_t bodyId = 0; // stable within this world's lifetime
    ObjectLayer layer = ObjectLayer::Static;
    bool isSensor = false;
};

// Result of a shape query (overlap test).
struct OverlapHit {
    Entity entity;
    std::uint32_t bodyId = 0;
    ObjectLayer layer = ObjectLayer::Static;
    bool isSensor = false;
};

// Result of a shape cast (sweep).
struct ShapeCastHit {
    bool hit = false;
    float fraction = 1.0f;
    glm::dvec3 position{0.0};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    Entity entity;
    std::uint32_t bodyId = 0;
};

// A body's interpolated render transform. `position` is double precision
// (D-13); `rotation` is a unit quaternion.
struct RenderTransform {
    glm::dvec3 position{0.0};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 scale{1.0f};
};

// Contact event delivered after a step. `entityA` is always the body with the
// lower body id, so a pair is reported in a stable order.
struct ContactEvent {
    Entity entityA;
    Entity entityB;
    std::uint32_t bodyIdA = 0;
    std::uint32_t bodyIdB = 0;
    glm::dvec3 position{0.0};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    float penetrationDepth = 0.0f;
    bool sensor = false; // true for sensor overlaps (no contact response)
    bool began = true;   // false on separation
};

struct PhysicsWorldConfig {
    // Fixed simulation rate. 60 Hz matches the frame clock default; a
    // competitive shooter would use 64 or 128 (M6-02).
    double fixedStep = 1.0 / 60.0;
    std::uint32_t maxBodies = 16384;
    std::uint32_t maxBodyPairs = 65536;
    std::uint32_t maxContactConstraints = 16384;
    // Jolt's temp allocator size. 10 MB is Jolt's own default and is enough for
    // a few thousand active bodies.
    std::size_t tempAllocatorBytes = 10u * 1024u * 1024u;
    // 0 = auto-detect (hardware_concurrency - 1). 1 forces single-threaded,
    // which is what the determinism tests use.
    int workerThreads = 0;
    glm::vec3 gravity{0.0f, -9.81f, 0.0f};
    // Number of collision sub-steps per fixed step. 1 is correct for the
    // speeds a shooter reaches; raise it if fast projectiles tunnel.
    int collisionSteps = 1;
};

class PhysicsWorld
{
public:
    explicit PhysicsWorld(const PhysicsWorldConfig& config = {});
    ~PhysicsWorld();

    PhysicsWorld(const PhysicsWorld&) = delete;
    PhysicsWorld& operator=(const PhysicsWorld&) = delete;
    PhysicsWorld(PhysicsWorld&&) = delete;
    PhysicsWorld& operator=(PhysicsWorld&&) = delete;

    // --- Configuration -----------------------------------------------------
    const PhysicsWorldConfig& config() const noexcept
    {
        return m_config;
    }
    double fixedStep() const noexcept
    {
        return m_config.fixedStep;
    }

    // --- Body lifecycle ----------------------------------------------------
    // Returns a body id, or 0 on failure (invalid shape, capacity exhausted,
    // or a non-finite transform). Body ids are stable for the world's lifetime
    // and never reused, so a stale id is detectable.
    std::uint32_t createBody(const BodyDesc& desc);
    void destroyBody(std::uint32_t bodyId);
    bool isValidBody(std::uint32_t bodyId) const noexcept;
    std::size_t bodyCount() const noexcept;

    // Attaches a body to an entity and records the mapping both ways.
    // createBody already does this when `desc.entity` is valid; this is for
    // binding after the fact.
    void setBodyEntity(std::uint32_t bodyId, Entity entity);
    Entity bodyEntity(std::uint32_t bodyId) const;
    std::uint32_t entityBody(Entity entity) const;

    // --- Body state --------------------------------------------------------
    MotionType motionType(std::uint32_t bodyId) const noexcept;
    void setMotionType(std::uint32_t bodyId, MotionType motion);
    ObjectLayer objectLayer(std::uint32_t bodyId) const noexcept;
    void setObjectLayer(std::uint32_t bodyId, ObjectLayer layer, LayerMask mask);
    bool isSensor(std::uint32_t bodyId) const noexcept;
    bool isActive(std::uint32_t bodyId) const noexcept;
    void activateBody(std::uint32_t bodyId);

    // Teleports a body. Also resets its interpolation history so the renderer
    // does not smear across the jump.
    void setBodyTransform(std::uint32_t bodyId, const glm::dvec3& position,
                          const glm::quat& rotation);

    // M7-02 origin rebasing. Subtracts `delta` from every body position and
    // resets interpolation history, so the frame after a rebase has no visual
    // smear. Velocities and constraint anchors are relative and stay unchanged.
    // Returns the number of bodies moved. Character controllers and other
    // external owners must be shifted separately (they hold their own Jolt
    // objects); `ge::world::rebaseWorld` documents this.
    std::size_t shiftOrigin(const glm::dvec3& delta);

    // M7-03 terrain collision. Creates (or replaces) a static heightfield body.
    // Returns 0 on failure. Updating rebuilds the Jolt shape in place so query
    // caches and the body id stay valid.
    std::uint32_t createHeightFieldBody(const glm::dvec3& origin, std::vector<float> heights,
                                        std::uint32_t sampleCount, float sampleSpacing,
                                        Entity entity = {},
                                        ObjectLayer layer = ObjectLayer::Static);
    bool updateHeightFieldBody(std::uint32_t bodyId, std::vector<float> heights);
    bool isHeightFieldBody(std::uint32_t bodyId) const noexcept;
    void setBodyLinearVelocity(std::uint32_t bodyId, const glm::vec3& velocity);
    void setBodyAngularVelocity(std::uint32_t bodyId, const glm::vec3& velocity);
    glm::vec3 bodyLinearVelocity(std::uint32_t bodyId) const;
    glm::vec3 bodyAngularVelocity(std::uint32_t bodyId) const;
    // Applies an impulse at a world-space point (a bullet hit).
    void addImpulse(std::uint32_t bodyId, const glm::vec3& impulse, const glm::dvec3& worldPoint);

    // Current simulation transform (not interpolated).
    bool bodyTransform(std::uint32_t bodyId, glm::dvec3& outPosition, glm::quat& outRotation) const;
    // Transform interpolated by `alpha` between the last two fixed steps. This
    // is what a renderer should use.
    bool interpolatedTransform(std::uint32_t bodyId, float alpha,
                               RenderTransform& outTransform) const;

    // --- Stepping ----------------------------------------------------------
    // Runs exactly one fixed step. Returns false if Jolt reported an update
    // error (the error is logged). Deterministic for a fixed body set.
    bool step();
    // Runs `steps` fixed steps. Used by a headless server catching up.
    std::uint32_t stepMultiple(std::uint32_t steps);
    std::uint64_t stepCount() const noexcept
    {
        return m_stepCount;
    }

    // Hash of every body's position/rotation after the last step, in body-id
    // order. Two runs that produce the same hash stepped identically.
    std::uint64_t stateHash() const;

    // --- Queries -----------------------------------------------------------
    // Closest hit along a ray. `maxDistance` <= 0 means unbounded.
    RayHit rayCast(const glm::dvec3& origin, const glm::vec3& direction, float maxDistance,
                   const QueryFilter& filter = {}) const;
    // Every hit along a ray, sorted by fraction.
    std::vector<RayHit> rayCastAll(const glm::dvec3& origin, const glm::vec3& direction,
                                   float maxDistance, const QueryFilter& filter = {},
                                   std::size_t maxHits = 32) const;
    // Bodies overlapping a shape placed at `position`/`rotation`.
    std::vector<OverlapHit> overlapShape(const ShapeDesc& shape, const glm::dvec3& position,
                                         const glm::quat& rotation,
                                         const QueryFilter& filter = {}) const;
    // Sweeps a shape from `position` along `direction` for `maxDistance`.
    ShapeCastHit shapeCast(const ShapeDesc& shape, const glm::dvec3& position,
                           const glm::quat& rotation, const glm::vec3& direction, float maxDistance,
                           const QueryFilter& filter = {}) const;
    // True when any body overlaps the shape (cheap early-out).
    bool overlapsAny(const ShapeDesc& shape, const glm::dvec3& position, const glm::quat& rotation,
                     const QueryFilter& filter = {}) const;
    // Convenience: is `point` inside any solid body.
    bool pointInside(const glm::dvec3& point, const QueryFilter& filter = {}) const;

    // --- Contacts ----------------------------------------------------------
    // Contact events from the most recent step. Cleared at the start of each
    // step. Sensor overlaps are reported with `sensor = true`.
    const std::vector<ContactEvent>& contactEvents() const noexcept
    {
        return m_contactEvents;
    }

    // --- Scene integration -------------------------------------------------
    // Creates one body per entity that has a ColliderComponent, using the
    // component's shape/layer/flags and the entity's world transform. Bodies
    // are attached to their entities. Returns how many were created.
    std::size_t buildFromScene(Scene& scene);
    // Writes every dynamic body's simulated transform back into its entity's
    // Transform, using `alpha` to interpolate. Call after stepping, before
    // Scene::updateTransforms(). Returns how many transforms were updated.
    std::size_t syncToScene(Scene& scene, float alpha);

    // --- Debug draw --------------------------------------------------------
    // Appends wireframe geometry for every body to the caller's arrays. Kept
    // as plain vertex data so this header does not depend on render/debug_draw.h
    // (the physics module must build in a headless server, D-10).
    struct DebugLine {
        glm::vec3 from;
        glm::vec3 to;
        glm::vec4 color;
    };
    void collectDebugLines(std::vector<DebugLine>& outLines, bool includeStatic = false) const;

    // --- Diagnostics -------------------------------------------------------
    std::size_t activeBodyCount() const noexcept;
    const std::string& lastError() const noexcept
    {
        return m_lastError;
    }

private:
    friend struct PhysicsWorldImpl;
    // The character controller drives a Jolt CharacterVirtual, which needs the
    // PhysicsSystem. Exposed only to that one class through a friend so the
    // Jolt type never appears in this header.
    friend class CharacterController;
    friend class Vehicle;
    void* joltSystemOpaque() const noexcept;

    PhysicsWorldConfig m_config;
    std::unique_ptr<PhysicsWorldImpl> m_impl;
    std::vector<ContactEvent> m_contactEvents;
    std::uint64_t m_stepCount = 0;
    std::string m_lastError;
};

} // namespace ge::physics
