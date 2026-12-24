// engine/src/physics/physics_world.cpp
// Jolt-backed PhysicsWorld (M5-01).
//
// This is the only translation unit in the engine that includes Jolt headers.
// Everything above it talks to physics/physics_world.h, which is Jolt-free, so
// the headless server and the CPU test suite link without Jolt's include path
// leaking into gameplay code (D-10).
//
// Jolt configuration that matters here:
//  - CROSS_PLATFORM_DETERMINISTIC is set in cmake/Dependencies.cmake, which is
//    what makes `step()` reproducible.
//  - OBJECT_LAYER_BITS=32 so the engine's 32-bit LayerMask maps 1:1 onto Jolt's
//    ObjectLayer.
//  - One broadphase layer per object layer would be wasteful; instead the
//    broadphase has two layers (static and moving), which is the standard Jolt
//    split and keeps the static tree small.
#include "physics/physics_world.h"

#include "core/Scene.h"
#include "core/log.h"
#include "scene/components.h"
#include "scene/reflection.h"

#include <Jolt/Jolt.h>

#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyActivationListener.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollidePointResult.h>
#include <Jolt/Physics/Collision/CollisionGroup.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/GroupFilter.h>
#include <Jolt/Physics/Collision/NarrowPhaseQuery.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/HeightFieldShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/Shape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/RegisterTypes.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <unordered_map>

JPH_SUPPRESS_WARNINGS

namespace ge::physics
{
namespace
{

// ---------------------------------------------------------------------------
// Jolt global lifetime
// ---------------------------------------------------------------------------
// JPH::RegisterDefaultAllocator / Factory::sInstance / RegisterTypes are
// process-wide and must be set up exactly once. A refcounted guard makes that
// safe when several PhysicsWorld instances exist (tests create many).
std::mutex& joltGlobalMutex()
{
    static std::mutex s_mutex;
    return s_mutex;
}

int& joltInstanceCount()
{
    static int s_count = 0;
    return s_count;
}

void acquireJoltGlobals()
{
    std::lock_guard<std::mutex> lock(joltGlobalMutex());
    if (joltInstanceCount()++ == 0) {
        JPH::RegisterDefaultAllocator();
        // Jolt's own global factory, created and destroyed with the runtime.
        JPH::Factory::sInstance = new JPH::Factory(); // NOLINT(cppcoreguidelines-owning-memory)
        JPH::RegisterTypes();
    }
}

void releaseJoltGlobals()
{
    std::lock_guard<std::mutex> lock(joltGlobalMutex());
    if (--joltInstanceCount() == 0) {
        JPH::UnregisterTypes();
        delete JPH::Factory::sInstance; // NOLINT(cppcoreguidelines-owning-memory)
        JPH::Factory::sInstance = nullptr;
    }
}

// ---------------------------------------------------------------------------
// Layer mapping
// ---------------------------------------------------------------------------
// Two broadphase layers: static geometry and everything that can move. This is
// the split Jolt's own samples use, and it keeps static-static pairs out of the
// broadphase entirely.
namespace BroadPhaseLayers
{
inline constexpr JPH::BroadPhaseLayer NonMoving(0);
inline constexpr JPH::BroadPhaseLayer Moving(1);
inline constexpr JPH::uint kCount = 2;
} // namespace BroadPhaseLayers

class BroadPhaseLayerImpl final : public JPH::BroadPhaseLayerInterface
{
public:
    JPH::uint GetNumBroadPhaseLayers() const override
    {
        return BroadPhaseLayers::kCount;
    }

    JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer inLayer) const override
    {
        // Static geometry lives in the non-moving tree; triggers and sensors
        // never move either, so they join it.
        const auto layer = static_cast<ObjectLayer>(inLayer);
        if (layer == ObjectLayer::Static || layer == ObjectLayer::Trigger ||
            layer == ObjectLayer::Sensor) {
            return BroadPhaseLayers::NonMoving;
        }
        return BroadPhaseLayers::Moving;
    }

#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer inLayer) const override
    {
        return inLayer == BroadPhaseLayers::NonMoving ? "NonMoving" : "Moving";
    }
#endif
};

class ObjectVsBroadPhaseLayerFilterImpl final : public JPH::ObjectVsBroadPhaseLayerFilter
{
public:
    bool ShouldCollide(JPH::ObjectLayer inLayer1, JPH::BroadPhaseLayer inLayer2) const override
    {
        const auto layer = static_cast<ObjectLayer>(inLayer1);
        if (inLayer2 == BroadPhaseLayers::NonMoving) {
            // Only movers need to test against static geometry.
            return layer != ObjectLayer::Static && layer != ObjectLayer::Trigger &&
                   layer != ObjectLayer::Sensor;
        }
        return true;
    }
};

// Per-body collision masks live in the world's side table, so the pair filter
// needs a way to look them up. Jolt's ObjectLayerPairFilter only receives the
// two layer ids, so the engine's per-body masks are enforced by the BodyFilter
// below plus this layer-level default matrix.
class ObjectLayerPairFilterImpl final : public JPH::ObjectLayerPairFilter
{
public:
    bool ShouldCollide(JPH::ObjectLayer inLayer1, JPH::ObjectLayer inLayer2) const override
    {
        const auto a = static_cast<ObjectLayer>(inLayer1);
        const auto b = static_cast<ObjectLayer>(inLayer2);
        return layersCollide(a, defaultCollisionMask(a), b, defaultCollisionMask(b));
    }
};

// The per-body half of collision filtering. The pair filter above applies each
// layer's default mask; this applies each body's own mask, which every body
// carries in its collision group (group id = mask, sub-group id = layer). A
// body's mask therefore narrows its layer's default; it cannot widen it.
class LayerMaskGroupFilter final : public JPH::GroupFilter
{
public:
    bool CanCollide(const JPH::CollisionGroup& inGroup1,
                    const JPH::CollisionGroup& inGroup2) const override
    {
        // A body created outside createBody() has no mask to apply.
        if (inGroup1.GetGroupFilter() != this || inGroup2.GetGroupFilter() != this) {
            return true;
        }
        return layersCollide(
            static_cast<ObjectLayer>(inGroup1.GetSubGroupID()), inGroup1.GetGroupID(),
            static_cast<ObjectLayer>(inGroup2.GetSubGroupID()), inGroup2.GetGroupID());
    }
};

// ---------------------------------------------------------------------------
// Shape building
// ---------------------------------------------------------------------------
JPH::ShapeRefC buildShape(const ShapeDesc& desc, std::string& outError)
{
    switch (desc.kind) {
    case ShapeDesc::Kind::Box: {
        const glm::vec3 he = glm::max(glm::abs(desc.halfExtents), glm::vec3(1e-4f));
        // Jolt shapes are reference counted; the returned ShapeRefC owns it.
        // NOLINTNEXTLINE(cppcoreguidelines-owning-memory)
        return new JPH::BoxShape(JPH::Vec3(he.x, he.y, he.z));
    }
    case ShapeDesc::Kind::Sphere: {
        const float r = std::max(desc.radius, 1e-4f);
        return new JPH::SphereShape(r);
    }
    case ShapeDesc::Kind::Capsule: {
        const float r = std::max(desc.radius, 1e-4f);
        const float hh = std::max(desc.halfHeight, 0.0f);
        return new JPH::CapsuleShape(hh, r);
    }
    case ShapeDesc::Kind::ConvexHull: {
        if (desc.points.size() < 4) {
            outError = "convex hull needs at least 4 points";
            return nullptr;
        }
        JPH::Array<JPH::Vec3> pts;
        pts.reserve(desc.points.size());
        for (const glm::vec3& p : desc.points) {
            pts.push_back(JPH::Vec3(p.x, p.y, p.z));
        }
        JPH::ConvexHullShapeSettings settings(pts.data(), static_cast<int>(pts.size()));
        // A cooked hull can be degenerate (coplanar points from a flat mesh);
        // Jolt reports that through the result rather than throwing.
        const JPH::ShapeSettings::ShapeResult result = settings.Create();
        if (result.HasError()) {
            outError = std::string("convex hull build failed: ") + result.GetError().c_str();
            return nullptr;
        }
        return result.Get();
    }
    case ShapeDesc::Kind::TriangleMesh: {
        if (desc.points.empty() || desc.indices.size() < 3) {
            outError = "triangle mesh needs points and at least one triangle";
            return nullptr;
        }
        if (desc.indices.size() % 3 != 0) {
            outError = "triangle mesh index count is not a multiple of 3";
            return nullptr;
        }
        JPH::VertexList vertices;
        vertices.reserve(desc.points.size());
        for (const glm::vec3& p : desc.points) {
            vertices.push_back(JPH::Float3(p.x, p.y, p.z));
        }
        JPH::IndexedTriangleList triangles;
        triangles.reserve(desc.indices.size() / 3);
        for (std::size_t i = 0; i + 2 < desc.indices.size(); i += 3) {
            const std::uint32_t a = desc.indices[i];
            const std::uint32_t b = desc.indices[i + 1];
            const std::uint32_t c = desc.indices[i + 2];
            if (a >= desc.points.size() || b >= desc.points.size() || c >= desc.points.size()) {
                outError = "triangle mesh index out of range";
                return nullptr;
            }
            triangles.push_back(JPH::IndexedTriangle(a, b, c));
        }
        JPH::MeshShapeSettings settings(std::move(vertices), std::move(triangles));
        const JPH::ShapeSettings::ShapeResult result = settings.Create();
        if (result.HasError()) {
            outError = std::string("triangle mesh build failed: ") + result.GetError().c_str();
            return nullptr;
        }
        return result.Get();
    }
    case ShapeDesc::Kind::HeightField: {
        if (desc.heightSampleCount < 2 ||
            desc.heightSamples.size() !=
                static_cast<std::size_t>(desc.heightSampleCount) * desc.heightSampleCount) {
            outError = "heightfield needs sampleCount >= 2 and sampleCount^2 heights";
            return nullptr;
        }
        JPH::HeightFieldShapeSettings settings(
            desc.heightSamples.data(), JPH::Vec3::sZero(),
            JPH::Vec3(desc.heightSampleSpacing, 1.0f, desc.heightSampleSpacing),
            desc.heightSampleCount);
        // 16 bits keeps a 1 km height range within ~1.5 cm, which is below the
        // character step and the physics contact tolerance.
        settings.mBitsPerSample = 16;
        settings.mBlockSize = 2;
        const JPH::ShapeSettings::ShapeResult result = settings.Create();
        if (result.HasError()) {
            outError = std::string("heightfield build failed: ") + result.GetError().c_str();
            return nullptr;
        }
        return result.Get();
    }
    }
    outError = "unknown shape kind";
    return nullptr;
}

JPH::EMotionType toJoltMotion(MotionType motion)
{
    switch (motion) {
    case MotionType::Static:
        return JPH::EMotionType::Static;
    case MotionType::Kinematic:
        return JPH::EMotionType::Kinematic;
    case MotionType::Dynamic:
    default:
        return JPH::EMotionType::Dynamic;
    }
}

MotionType fromJoltMotion(JPH::EMotionType motion)
{
    switch (motion) {
    case JPH::EMotionType::Static:
        return MotionType::Static;
    case JPH::EMotionType::Kinematic:
        return MotionType::Kinematic;
    case JPH::EMotionType::Dynamic:
    default:
        return MotionType::Dynamic;
    }
}

glm::dvec3 toGlm(JPH::RVec3Arg v)
{
    return glm::dvec3(v.GetX(), v.GetY(), v.GetZ());
}

// Named distinctly from the RVec3 overload: with JPH_DOUBLE_PRECISION off,
// JPH::RVec3 is JPH::Vec3 and the two overloads would collide.
glm::vec3 toGlmVec3(JPH::Vec3Arg v)
{
    return glm::vec3(v.GetX(), v.GetY(), v.GetZ());
}

// JPH_DOUBLE_PRECISION is off, so JPH::RVec3 stores floats (Real = float). The
// engine keeps world positions in double (D-13); the narrowing here is the
// single documented boundary where that happens, which is why it is explicit
// rather than an implicit conversion.
JPH::RVec3 toJolt(const glm::dvec3& v)
{
    return JPH::RVec3(static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z));
}

JPH::Vec3 toJolt(const glm::vec3& v)
{
    return JPH::Vec3(v.x, v.y, v.z);
}

JPH::Quat toJolt(const glm::quat& q)
{
    return JPH::Quat(q.x, q.y, q.z, q.w);
}

glm::quat toGlm(JPH::QuatArg q)
{
    return glm::quat(q.GetW(), q.GetX(), q.GetY(), q.GetZ());
}

bool isFinite(const glm::dvec3& v)
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

// ---------------------------------------------------------------------------
// Filters
// ---------------------------------------------------------------------------
// Jolt's ObjectLayerFilter receives only the object layer, so the per-body
// LayerMask from QueryFilter is applied at the body level by BodyFilter, which
// does receive the body.
class QueryObjectLayerFilter final : public JPH::ObjectLayerFilter
{
public:
    explicit QueryObjectLayerFilter(LayerMask mask) : m_mask(mask) {}

    bool ShouldCollide(JPH::ObjectLayer inLayer) const override
    {
        return (m_mask & layerBit(static_cast<std::uint8_t>(inLayer))) != 0;
    }

private:
    LayerMask m_mask;
};

class QueryBodyFilter final : public JPH::BodyFilter
{
public:
    QueryBodyFilter(const QueryFilter& filter,
                    const std::unordered_map<std::uint32_t, bool>* sensorTable)
        : m_filter(filter), m_sensorTable(sensorTable)
    {
    }

    bool ShouldCollide(const JPH::BodyID& inBodyID) const override
    {
        // User data is not available from the id alone; the locked overload
        // below does the real filtering. Returning true here only means the
        // body is considered for locking.
        (void)inBodyID;
        return true;
    }

    bool ShouldCollideLocked(const JPH::Body& inBody) const override
    {
        const auto userData = static_cast<std::uint64_t>(inBody.GetUserData());
        if (m_filter.shouldIgnore(userData)) {
            return false;
        }
        if (m_filter.ignoreSensors && m_sensorTable != nullptr) {
            const auto it = m_sensorTable->find(inBody.GetID().GetIndexAndSequenceNumber());
            if (it != m_sensorTable->end() && it->second) {
                return false;
            }
        }
        return true;
    }

private:
    const QueryFilter& m_filter;
    const std::unordered_map<std::uint32_t, bool>* m_sensorTable;
};

// Collects every ray hit for rayCastAll.
class AllRayHitsCollector final : public JPH::CastRayCollector
{
public:
    explicit AllRayHitsCollector(std::size_t maxHits) : m_maxHits(maxHits)
    {
        mHits.reserve(std::min<std::size_t>(maxHits, 8));
    }

    void AddHit(const JPH::RayCastResult& inResult) override
    {
        if (mHits.size() >= m_maxHits) {
            // Stop the traversal once the cap is reached.
            ForceEarlyOut();
            return;
        }
        mHits.push_back(inResult);
    }

    const std::vector<JPH::RayCastResult>& hits() const noexcept
    {
        return mHits;
    }

private:
    std::size_t m_maxHits;
    std::vector<JPH::RayCastResult> mHits;
};

// Collects overlap hits.
class OverlapCollector final : public JPH::CollideShapeCollector
{
public:
    explicit OverlapCollector(std::size_t maxHits) : m_maxHits(maxHits) {}

    void AddHit(const JPH::CollideShapeResult& inResult) override
    {
        if (mHits.size() >= m_maxHits) {
            ForceEarlyOut();
            return;
        }
        mHits.push_back(inResult);
    }

    const std::vector<JPH::CollideShapeResult>& hits() const noexcept
    {
        return mHits;
    }

private:
    std::size_t m_maxHits;
    std::vector<JPH::CollideShapeResult> mHits;
};

// Collects shape-cast hits.
class ShapeCastCollector final : public JPH::CastShapeCollector
{
public:
    void AddHit(const JPH::ShapeCastResult& inResult) override
    {
        mHits.push_back(inResult);
    }

    const std::vector<JPH::ShapeCastResult>& hits() const noexcept
    {
        return mHits;
    }

private:
    std::vector<JPH::ShapeCastResult> mHits;
};

// Collects point-inside hits.
class PointCollector final : public JPH::CollidePointCollector
{
public:
    void AddHit(const JPH::CollidePointResult& inResult) override
    {
        mHits.push_back(inResult);
    }

    const std::vector<JPH::CollidePointResult>& hits() const noexcept
    {
        return mHits;
    }

private:
    std::vector<JPH::CollidePointResult> mHits;
};

} // namespace

// ---------------------------------------------------------------------------
// Implementation state
// ---------------------------------------------------------------------------
struct PhysicsWorldImpl { // NOLINT(clang-analyzer-optin.performance.Padding): one per world
    explicit PhysicsWorldImpl(const PhysicsWorldConfig& config)
        : tempAllocator(config.tempAllocatorBytes),
          jobSystem(JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers,
                    config.workerThreads > 0 ? config.workerThreads : -1)
    {
    }

    JPH::TempAllocatorImpl tempAllocator;
    JPH::JobSystemThreadPool jobSystem;
    BroadPhaseLayerImpl broadPhaseLayer;
    ObjectVsBroadPhaseLayerFilterImpl objectVsBroadPhase;
    ObjectLayerPairFilterImpl objectLayerPair;
    JPH::Ref<LayerMaskGroupFilter> groupFilter = new LayerMaskGroupFilter();
    JPH::PhysicsSystem system;

    JPH::CollisionGroup collisionGroup(ObjectLayer layer, LayerMask mask) const
    {
        return JPH::CollisionGroup(groupFilter, mask, static_cast<JPH::uint32>(layer));
    }

    // Per-body engine state, keyed by Jolt body id (index+sequence).
    struct BodyRecord {
        Entity entity;
        ObjectLayer layer = ObjectLayer::Static;
        LayerMask collisionMask = kAllLayers;
        bool sensor = false;
        // The collider's centre in the entity's local frame: the body sits at
        // entity position + rotation * offset, so writeback removes it.
        glm::vec3 entityOffset{0.0f};
        // Previous fixed-step transform, for render interpolation.
        glm::dvec3 prevPosition{0.0};
        glm::quat prevRotation{1.0f, 0.0f, 0.0f, 0.0f};
        glm::dvec3 currPosition{0.0};
        glm::quat currRotation{1.0f, 0.0f, 0.0f, 0.0f};
        bool hasHistory = false;
        // M7-03: heightfield metadata for in-place sculpt updates.
        bool isHeightField = false;
        std::uint32_t heightSampleCount = 0;
        float heightSampleSpacing = 1.0f;
    };
    std::unordered_map<std::uint32_t, BodyRecord> bodies;
    // Entity index -> body id, for syncToScene and hit resolution.
    std::unordered_map<std::uint32_t, std::uint32_t> entityToBody;
    // Body id -> sensor flag, for the query body filter.
    std::unordered_map<std::uint32_t, bool> sensorTable;
    std::uint32_t nextBodyId = 1;
};

// The character controller needs the PhysicsSystem and the temp allocator. It
// is the only friend that gets them, and it receives them as an opaque pointer
// so character_controller.cpp is the only other file that includes Jolt.
void* PhysicsWorld::joltSystemOpaque() const noexcept
{
    return m_impl ? static_cast<void*>(&m_impl->system) : nullptr;
}

// ---------------------------------------------------------------------------
// ShapeDesc factories
// ---------------------------------------------------------------------------
ShapeDesc ShapeDesc::box(const glm::vec3& halfExtents)
{
    ShapeDesc desc;
    desc.kind = Kind::Box;
    desc.halfExtents = halfExtents;
    return desc;
}

ShapeDesc ShapeDesc::sphere(float radius)
{
    ShapeDesc desc;
    desc.kind = Kind::Sphere;
    desc.radius = radius;
    return desc;
}

ShapeDesc ShapeDesc::capsule(float radius, float halfHeight)
{
    ShapeDesc desc;
    desc.kind = Kind::Capsule;
    desc.radius = radius;
    desc.halfHeight = halfHeight;
    return desc;
}

ShapeDesc ShapeDesc::convexHull(std::vector<glm::vec3> points)
{
    ShapeDesc desc;
    desc.kind = Kind::ConvexHull;
    desc.points = std::move(points);
    return desc;
}

ShapeDesc ShapeDesc::triangleMesh(std::vector<glm::vec3> points, std::vector<std::uint32_t> indices)
{
    ShapeDesc desc;
    desc.kind = Kind::TriangleMesh;
    desc.points = std::move(points);
    desc.indices = std::move(indices);
    return desc;
}

ShapeDesc ShapeDesc::heightField(std::vector<float> samples, std::uint32_t sampleCount,
                                 float sampleSpacing)
{
    ShapeDesc desc;
    desc.kind = Kind::HeightField;
    desc.heightSamples = std::move(samples);
    desc.heightSampleCount = sampleCount;
    desc.heightSampleSpacing = sampleSpacing;
    return desc;
}

// ---------------------------------------------------------------------------
// PhysicsWorld
// ---------------------------------------------------------------------------
PhysicsWorld::PhysicsWorld(const PhysicsWorldConfig& config) : m_config(config)
{
    acquireJoltGlobals();

    if (!(m_config.fixedStep > 0.0) || !std::isfinite(m_config.fixedStep)) {
        m_config.fixedStep = 1.0 / 60.0;
    }
    m_config.maxBodies = std::max<std::uint32_t>(m_config.maxBodies, 1u);
    m_config.maxBodyPairs = std::max<std::uint32_t>(m_config.maxBodyPairs, 1u);
    m_config.maxContactConstraints = std::max<std::uint32_t>(m_config.maxContactConstraints, 1u);
    m_config.collisionSteps = std::max(m_config.collisionSteps, 1);

    m_impl = std::make_unique<PhysicsWorldImpl>(m_config);
    m_impl->system.Init(m_config.maxBodies, 0, m_config.maxBodyPairs,
                        m_config.maxContactConstraints, m_impl->broadPhaseLayer,
                        m_impl->objectVsBroadPhase, m_impl->objectLayerPair);
    m_impl->system.SetGravity(toJolt(m_config.gravity));

    // Jolt derives its internal step from the delta passed to Update(); there
    // is no separate fixed-delta setting to keep in sync.
}

PhysicsWorld::~PhysicsWorld()
{
    // Bodies must be released before the system tears down its allocators.
    if (m_impl) {
        JPH::BodyInterface& bodyInterface = m_impl->system.GetBodyInterface();
        for (const auto& [id, record] : m_impl->bodies) {
            (void)record;
            const JPH::BodyID bodyId(id);
            if (bodyInterface.IsAdded(bodyId)) {
                bodyInterface.RemoveBody(bodyId);
            }
            bodyInterface.DestroyBody(bodyId);
        }
        m_impl->bodies.clear();
        m_impl->entityToBody.clear();
        m_impl->sensorTable.clear();
        m_impl.reset();
    }
    releaseJoltGlobals();
}

std::uint32_t PhysicsWorld::createBody(const BodyDesc& desc)
{
    if (!m_impl) {
        m_lastError = "physics world is not initialised";
        return 0;
    }
    if (!isFinite(desc.position)) {
        m_lastError = "body position is not finite";
        return 0;
    }
    if (m_impl->bodies.size() >= m_config.maxBodies) {
        m_lastError = "body capacity exhausted";
        return 0;
    }

    std::string shapeError;
    JPH::ShapeRefC shape = buildShape(desc.shape, shapeError);
    if (!shape) {
        m_lastError = shapeError;
        return 0;
    }

    // The entity index is the body's user data, so a ray hit maps back to the
    // scene without a side table lookup.
    const JPH::uint64 userData = desc.entity.isValid()
                                     ? static_cast<JPH::uint64>(desc.entity.index())
                                     : static_cast<JPH::uint64>(0xFFFFFFFFu);

    JPH::BodyCreationSettings settings(shape, toJolt(desc.position), toJolt(desc.rotation),
                                       toJoltMotion(desc.motion),
                                       static_cast<JPH::ObjectLayer>(desc.layer));
    settings.mUserData = userData;
    settings.mFriction = std::max(desc.friction, 0.0f);
    settings.mRestitution = glm::clamp(desc.restitution, 0.0f, 1.0f);
    settings.mLinearDamping = std::max(desc.linearDamping, 0.0f);
    settings.mAngularDamping = std::max(desc.angularDamping, 0.0f);
    settings.mGravityFactor = desc.gravityFactor;
    settings.mIsSensor = desc.isSensor;
    settings.mCollisionGroup = m_impl->collisionGroup(desc.layer, desc.collisionMask);
    settings.mAllowSleeping = desc.allowSleeping;
    settings.mLinearVelocity = toJolt(desc.linearVelocity);
    settings.mAngularVelocity = toJolt(desc.angularVelocity);

    // MeshShape and TriangleShape cannot compute a mass from their volume, and
    // Jolt asserts (divides by zero) rather than returning an error. HeightField
    // has the same property (its shape has no closed volume). Any body built
    // from one needs an explicit mass. Static bodies never use it, but
    // HasMassProperties() is still true for them, so the override must be set
    // for every such body regardless of motion type.
    if (desc.shape.kind == ShapeDesc::Kind::TriangleMesh ||
        desc.shape.kind == ShapeDesc::Kind::HeightField) {
        const JPH::AABox bounds = shape->GetLocalBounds();
        const JPH::Vec3 extent = bounds.GetExtent();
        // 1000 kg/m^3 (water) is a sane default for level geometry.
        const float volume =
            std::max(extent.GetX() * extent.GetY() * extent.GetZ() * 8.0f, 1.0e-4f);
        const float mass = std::max(volume * 1000.0f, 1.0f);
        settings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
        settings.mMassPropertiesOverride.mMass = mass;
    }
    if (desc.mass > 0.0f) {
        settings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
        settings.mMassPropertiesOverride.mMass = desc.mass;
    }
    // Kinematic and static bodies never sleep in Jolt's sense; only dynamics
    // get the flag.
    settings.mAllowDynamicOrKinematic = true;

    JPH::BodyInterface& bodyInterface = m_impl->system.GetBodyInterface();
    JPH::Body* body = bodyInterface.CreateBody(settings);
    if (body == nullptr) {
        m_lastError = "Jolt failed to create the body";
        return 0;
    }

    const JPH::BodyID joltId = body->GetID();
    const std::uint32_t bodyId = joltId.GetIndexAndSequenceNumber();

    if (desc.startActive || desc.motion == MotionType::Static) {
        bodyInterface.AddBody(joltId, JPH::EActivation::Activate);
    } else {
        bodyInterface.AddBody(joltId, JPH::EActivation::DontActivate);
    }

    PhysicsWorldImpl::BodyRecord record;
    record.entity = desc.entity;
    record.layer = desc.layer;
    record.collisionMask = desc.collisionMask;
    record.sensor = desc.isSensor;
    record.prevPosition = desc.position;
    record.currPosition = desc.position;
    record.prevRotation = desc.rotation;
    record.currRotation = desc.rotation;
    record.hasHistory = true;
    m_impl->bodies.emplace(bodyId, record);
    m_impl->sensorTable[bodyId] = desc.isSensor;
    if (desc.entity.isValid()) {
        m_impl->entityToBody[desc.entity.index()] = bodyId;
    }

    return bodyId;
}

void PhysicsWorld::destroyBody(std::uint32_t bodyId)
{
    if (!m_impl) {
        return;
    }
    const auto it = m_impl->bodies.find(bodyId);
    if (it == m_impl->bodies.end()) {
        return;
    }
    JPH::BodyInterface& bodyInterface = m_impl->system.GetBodyInterface();
    const JPH::BodyID joltId(bodyId);
    if (bodyInterface.IsAdded(joltId)) {
        bodyInterface.RemoveBody(joltId);
    }
    bodyInterface.DestroyBody(joltId);

    if (it->second.entity.isValid()) {
        const auto entityIt = m_impl->entityToBody.find(it->second.entity.index());
        if (entityIt != m_impl->entityToBody.end() && entityIt->second == bodyId) {
            m_impl->entityToBody.erase(entityIt);
        }
    }
    m_impl->sensorTable.erase(bodyId);
    m_impl->bodies.erase(it);
}

bool PhysicsWorld::isValidBody(std::uint32_t bodyId) const noexcept
{
    return m_impl && m_impl->bodies.find(bodyId) != m_impl->bodies.end();
}

std::size_t PhysicsWorld::bodyCount() const noexcept
{
    return m_impl ? m_impl->bodies.size() : 0;
}

void PhysicsWorld::setBodyEntity(std::uint32_t bodyId, Entity entity)
{
    if (!m_impl) {
        return;
    }
    const auto it = m_impl->bodies.find(bodyId);
    if (it == m_impl->bodies.end()) {
        return;
    }
    if (it->second.entity.isValid()) {
        const auto old = m_impl->entityToBody.find(it->second.entity.index());
        if (old != m_impl->entityToBody.end() && old->second == bodyId) {
            m_impl->entityToBody.erase(old);
        }
    }
    it->second.entity = entity;
    if (entity.isValid()) {
        m_impl->entityToBody[entity.index()] = bodyId;
        m_impl->system.GetBodyInterface().SetUserData(JPH::BodyID(bodyId),
                                                      static_cast<JPH::uint64>(entity.index()));
    }
}

Entity PhysicsWorld::bodyEntity(std::uint32_t bodyId) const
{
    if (!m_impl) {
        return {};
    }
    const auto it = m_impl->bodies.find(bodyId);
    return it != m_impl->bodies.end() ? it->second.entity : Entity{};
}

std::uint32_t PhysicsWorld::entityBody(Entity entity) const
{
    if (!m_impl || !entity.isValid()) {
        return 0;
    }
    const auto it = m_impl->entityToBody.find(entity.index());
    return it != m_impl->entityToBody.end() ? it->second : 0;
}

MotionType PhysicsWorld::motionType(std::uint32_t bodyId) const noexcept
{
    if (!m_impl || !isValidBody(bodyId)) {
        return MotionType::Static;
    }
    return fromJoltMotion(m_impl->system.GetBodyInterface().GetMotionType(JPH::BodyID(bodyId)));
}

void PhysicsWorld::setMotionType(std::uint32_t bodyId, MotionType motion)
{
    if (!m_impl || !isValidBody(bodyId)) {
        return;
    }
    m_impl->system.GetBodyInterface().SetMotionType(JPH::BodyID(bodyId), toJoltMotion(motion),
                                                    JPH::EActivation::Activate);
}

ObjectLayer PhysicsWorld::objectLayer(std::uint32_t bodyId) const noexcept
{
    if (!m_impl) {
        return ObjectLayer::Static;
    }
    const auto it = m_impl->bodies.find(bodyId);
    return it != m_impl->bodies.end() ? it->second.layer : ObjectLayer::Static;
}

void PhysicsWorld::setObjectLayer(std::uint32_t bodyId, ObjectLayer layer, LayerMask mask)
{
    if (!m_impl || !isValidBody(bodyId)) {
        return;
    }
    m_impl->system.GetBodyInterface().SetObjectLayer(JPH::BodyID(bodyId),
                                                     static_cast<JPH::ObjectLayer>(layer));
    m_impl->system.GetBodyInterface().SetCollisionGroup(JPH::BodyID(bodyId),
                                                        m_impl->collisionGroup(layer, mask));
    m_impl->bodies[bodyId].layer = layer;
    m_impl->bodies[bodyId].collisionMask = mask;
}

bool PhysicsWorld::isSensor(std::uint32_t bodyId) const noexcept
{
    if (!m_impl) {
        return false;
    }
    const auto it = m_impl->bodies.find(bodyId);
    return it != m_impl->bodies.end() && it->second.sensor;
}

bool PhysicsWorld::isActive(std::uint32_t bodyId) const noexcept
{
    if (!m_impl || !isValidBody(bodyId)) {
        return false;
    }
    return m_impl->system.GetBodyInterface().IsActive(JPH::BodyID(bodyId));
}

void PhysicsWorld::activateBody(std::uint32_t bodyId)
{
    if (!m_impl || !isValidBody(bodyId)) {
        return;
    }
    m_impl->system.GetBodyInterface().ActivateBody(JPH::BodyID(bodyId));
}

void PhysicsWorld::setBodyTransform(std::uint32_t bodyId, const glm::dvec3& position,
                                    const glm::quat& rotation)
{
    if (!m_impl || !isValidBody(bodyId) || !isFinite(position)) {
        return;
    }
    m_impl->system.GetBodyInterface().SetPositionAndRotation(
        JPH::BodyID(bodyId), toJolt(position), toJolt(rotation), JPH::EActivation::Activate);
    // Reset interpolation history: a teleport must not smear across the jump.
    auto& record = m_impl->bodies[bodyId];
    record.prevPosition = position;
    record.currPosition = position;
    record.prevRotation = rotation;
    record.currRotation = rotation;
    record.hasHistory = true;
}

std::size_t PhysicsWorld::shiftOrigin(const glm::dvec3& delta)
{
    if (!m_impl || delta == glm::dvec3(0.0)) {
        return 0;
    }
    JPH::BodyInterface& bodyInterface = m_impl->system.GetBodyInterface();
    std::size_t moved = 0;
    for (auto& [id, record] : m_impl->bodies) {
        const JPH::BodyID bodyId(id);
        if (!bodyInterface.IsAdded(bodyId)) {
            continue;
        }
        const JPH::RVec3 position = bodyInterface.GetPosition(bodyId);
        const JPH::Quat rotation = bodyInterface.GetRotation(bodyId);
        const glm::dvec3 shifted =
            glm::dvec3(position.GetX(), position.GetY(), position.GetZ()) - delta;
        // DontActivate: a rebase must not wake every sleeping prop in the
        // world. A body that was active stays active.
        bodyInterface.SetPositionAndRotation(bodyId, toJolt(shifted), rotation,
                                             JPH::EActivation::DontActivate);
        record.prevPosition = shifted;
        record.currPosition = shifted;
        record.hasHistory = true;
        ++moved;
    }
    // Broadphase and contacts are stale after a global teleport; the next step
    // rebuilds them. Queries between the rebase and the step see the new
    // positions through the bodies themselves.
    return moved;
}

std::uint32_t PhysicsWorld::createHeightFieldBody(const glm::dvec3& origin,
                                                  std::vector<float> heights,
                                                  std::uint32_t sampleCount, float sampleSpacing,
                                                  Entity entity, ObjectLayer layer)
{
    if (!m_impl) {
        m_lastError = "physics world is not initialised";
        return 0;
    }
    if (sampleCount < 2 || heights.size() != static_cast<std::size_t>(sampleCount) * sampleCount) {
        m_lastError = "heightfield requires sampleCount >= 2 and sampleCount^2 heights";
        return 0;
    }
    if (!(sampleSpacing > 0.0f) || !isFinite(origin)) {
        m_lastError = "heightfield has an invalid spacing or origin";
        return 0;
    }
    BodyDesc desc;
    desc.shape = ShapeDesc::heightField(std::move(heights), sampleCount, sampleSpacing);
    desc.motion = MotionType::Static;
    desc.layer = layer;
    desc.position = origin;
    desc.entity = entity;
    const std::uint32_t bodyId = createBody(desc);
    if (bodyId == 0) {
        return 0;
    }
    auto it = m_impl->bodies.find(bodyId);
    if (it != m_impl->bodies.end()) {
        it->second.isHeightField = true;
        it->second.heightSampleCount = sampleCount;
        it->second.heightSampleSpacing = sampleSpacing;
    }
    return bodyId;
}

bool PhysicsWorld::updateHeightFieldBody(std::uint32_t bodyId, std::vector<float> heights)
{
    if (!m_impl || !isValidBody(bodyId)) {
        m_lastError = "heightfield body is not valid";
        return false;
    }
    auto it = m_impl->bodies.find(bodyId);
    if (it == m_impl->bodies.end() || !it->second.isHeightField) {
        m_lastError = "body is not a heightfield";
        return false;
    }
    if (heights.size() !=
        static_cast<std::size_t>(it->second.heightSampleCount) * it->second.heightSampleCount) {
        m_lastError = "heightfield update has the wrong sample count";
        return false;
    }
    std::string shapeError;
    const ShapeDesc shape = ShapeDesc::heightField(std::move(heights), it->second.heightSampleCount,
                                                   it->second.heightSampleSpacing);
    JPH::ShapeRefC joltShape = buildShape(shape, shapeError);
    if (!joltShape) {
        m_lastError = shapeError;
        return false;
    }
    m_impl->system.GetBodyInterface().SetShape(JPH::BodyID(bodyId), joltShape, false,
                                               JPH::EActivation::Activate);
    // A sculpt can push geometry into a sleeping prop. Wake every dynamic body
    // so the solver moves it out of the new surface rather than leaving it
    // embedded until something else touches it.
    for (const auto& [id, record] : m_impl->bodies) {
        (void)record;
        const JPH::BodyID otherId(id);
        if (otherId != JPH::BodyID(bodyId) &&
            m_impl->system.GetBodyInterface().GetMotionType(otherId) == JPH::EMotionType::Dynamic) {
            m_impl->system.GetBodyInterface().ActivateBody(otherId);
        }
    }
    return true;
}

bool PhysicsWorld::isHeightFieldBody(std::uint32_t bodyId) const noexcept
{
    if (!m_impl) {
        return false;
    }
    const auto it = m_impl->bodies.find(bodyId);
    return it != m_impl->bodies.end() && it->second.isHeightField;
}

void PhysicsWorld::setBodyLinearVelocity(std::uint32_t bodyId, const glm::vec3& velocity)
{
    if (!m_impl || !isValidBody(bodyId)) {
        return;
    }
    m_impl->system.GetBodyInterface().SetLinearVelocity(JPH::BodyID(bodyId), toJolt(velocity));
}

void PhysicsWorld::setBodyAngularVelocity(std::uint32_t bodyId, const glm::vec3& velocity)
{
    if (!m_impl || !isValidBody(bodyId)) {
        return;
    }
    m_impl->system.GetBodyInterface().SetAngularVelocity(JPH::BodyID(bodyId), toJolt(velocity));
}

glm::vec3 PhysicsWorld::bodyLinearVelocity(std::uint32_t bodyId) const
{
    if (!m_impl || !isValidBody(bodyId)) {
        return glm::vec3(0.0f);
    }
    return toGlmVec3(m_impl->system.GetBodyInterface().GetLinearVelocity(JPH::BodyID(bodyId)));
}

glm::vec3 PhysicsWorld::bodyAngularVelocity(std::uint32_t bodyId) const
{
    if (!m_impl || !isValidBody(bodyId)) {
        return glm::vec3(0.0f);
    }
    return toGlmVec3(m_impl->system.GetBodyInterface().GetAngularVelocity(JPH::BodyID(bodyId)));
}

void PhysicsWorld::addImpulse(std::uint32_t bodyId, const glm::vec3& impulse,
                              const glm::dvec3& worldPoint)
{
    if (!m_impl || !isValidBody(bodyId)) {
        return;
    }
    m_impl->system.GetBodyInterface().AddImpulse(JPH::BodyID(bodyId), toJolt(impulse),
                                                 toJolt(worldPoint));
}

bool PhysicsWorld::bodyTransform(std::uint32_t bodyId, glm::dvec3& outPosition,
                                 glm::quat& outRotation) const
{
    if (!m_impl || !isValidBody(bodyId)) {
        return false;
    }
    const JPH::BodyInterface& bodyInterface = m_impl->system.GetBodyInterface();
    const JPH::RVec3 position = bodyInterface.GetPosition(JPH::BodyID(bodyId));
    const JPH::Quat rotation = bodyInterface.GetRotation(JPH::BodyID(bodyId));
    outPosition = toGlm(position);
    outRotation = toGlm(rotation);
    return true;
}

bool PhysicsWorld::interpolatedTransform(std::uint32_t bodyId, float alpha,
                                         RenderTransform& outTransform) const
{
    if (!m_impl) {
        return false;
    }
    const auto it = m_impl->bodies.find(bodyId);
    if (it == m_impl->bodies.end()) {
        return false;
    }
    const PhysicsWorldImpl::BodyRecord& record = it->second;
    const float t = glm::clamp(alpha, 0.0f, 1.0f);
    if (!record.hasHistory) {
        outTransform.position = record.currPosition;
        outTransform.rotation = record.currRotation;
        return true;
    }
    outTransform.position =
        glm::mix(record.prevPosition, record.currPosition, static_cast<double>(t));
    outTransform.rotation = glm::slerp(record.prevRotation, record.currRotation, t);
    return true;
}

bool PhysicsWorld::step()
{
    if (!m_impl) {
        return false;
    }
    m_contactEvents.clear();

    // Record the pre-step transform as the interpolation source. Doing this
    // before the update means a body that moved during the step interpolates
    // from where it was, which is what the renderer wants.
    JPH::BodyInterface& bodyInterface = m_impl->system.GetBodyInterface();
    for (auto& [id, record] : m_impl->bodies) {
        record.prevPosition = record.currPosition;
        record.prevRotation = record.currRotation;
        (void)id;
    }

    const JPH::EPhysicsUpdateError error =
        m_impl->system.Update(static_cast<float>(m_config.fixedStep), m_config.collisionSteps,
                              &m_impl->tempAllocator, &m_impl->jobSystem);

    if (error != JPH::EPhysicsUpdateError::None) {
        m_lastError = "Jolt reported a physics update error";
        GE_LOG_ERROR("PhysicsWorld: Jolt update error " << static_cast<int>(error));
        return false;
    }

    // Snapshot the post-step transform for interpolation and for stateHash().
    for (auto& [id, record] : m_impl->bodies) {
        const JPH::BodyID joltId(id);
        record.currPosition = toGlm(bodyInterface.GetPosition(joltId));
        record.currRotation = toGlm(bodyInterface.GetRotation(joltId));
        record.hasHistory = true;
    }

    ++m_stepCount;
    return true;
}

std::uint32_t PhysicsWorld::stepMultiple(std::uint32_t steps)
{
    std::uint32_t completed = 0;
    for (std::uint32_t i = 0; i < steps; ++i) {
        if (!step()) {
            break;
        }
        ++completed;
    }
    return completed;
}

std::uint64_t PhysicsWorld::stateHash() const
{
    if (!m_impl) {
        return 0;
    }
    // FNV-1a over each body's position and rotation, in body-id order. Body ids
    // are stable and never reused, so two worlds built the same way hash the
    // same way.
    std::vector<std::uint32_t> ids;
    ids.reserve(m_impl->bodies.size());
    for (const auto& [id, record] : m_impl->bodies) {
        (void)record;
        ids.push_back(id);
    }
    std::sort(ids.begin(), ids.end());

    std::uint64_t hash = 1469598103934665603ull;
    auto mix = [&hash](const void* data, std::size_t bytes) {
        const auto* bytesPtr = static_cast<const std::uint8_t*>(data);
        for (std::size_t i = 0; i < bytes; ++i) {
            hash ^= bytesPtr[i];
            hash *= 1099511628211ull;
        }
    };

    for (const std::uint32_t id : ids) {
        const PhysicsWorldImpl::BodyRecord& record = m_impl->bodies.at(id);
        mix(&id, sizeof(id));
        mix(&record.currPosition, sizeof(record.currPosition));
        mix(&record.currRotation, sizeof(record.currRotation));
    }
    return hash;
}

std::size_t PhysicsWorld::activeBodyCount() const noexcept
{
    if (!m_impl) {
        return 0;
    }
    std::size_t count = 0;
    const JPH::BodyInterface& bodyInterface = m_impl->system.GetBodyInterface();
    for (const auto& [id, record] : m_impl->bodies) {
        (void)record;
        if (bodyInterface.IsActive(JPH::BodyID(id))) {
            ++count;
        }
    }
    return count;
}

// ---------------------------------------------------------------------------
// Queries
// ---------------------------------------------------------------------------
namespace
{
// Resolves a Jolt body id to the engine's RayHit fields.
RayHit makeRayHit(const PhysicsWorldImpl& impl, const JPH::BodyID& bodyId, float fraction,
                  const glm::dvec3& origin, const glm::vec3& direction, float maxDistance)
{
    RayHit hit;
    hit.hit = true;
    hit.fraction = fraction;
    hit.bodyId = bodyId.GetIndexAndSequenceNumber();

    const JPH::BodyInterface& bodyInterface = impl.system.GetBodyInterface();
    const float distance = maxDistance > 0.0f ? maxDistance * fraction : fraction;
    hit.position = origin + glm::dvec3(direction) * static_cast<double>(distance);

    const auto recordIt = impl.bodies.find(hit.bodyId);
    if (recordIt != impl.bodies.end()) {
        hit.entity = recordIt->second.entity;
        hit.layer = recordIt->second.layer;
        hit.isSensor = recordIt->second.sensor;
    }

    // Surface normal needs the sub-shape id, which the single-hit overload does
    // not return; callers that need it use rayCastAll and resolve per hit. A
    // default up normal is still useful for decal orientation.
    hit.normal = glm::vec3(0.0f, 1.0f, 0.0f);
    (void)bodyInterface;
    return hit;
}
} // namespace

RayHit PhysicsWorld::rayCast(const glm::dvec3& origin, const glm::vec3& direction,
                             float maxDistance, const QueryFilter& filter) const
{
    RayHit hit;
    if (!m_impl) {
        return hit;
    }
    const float length = glm::length(direction);
    if (!isFinite(origin) || length < 1e-8f) {
        return hit;
    }
    const glm::vec3 dir = direction / length;
    const float distance = maxDistance > 0.0f ? maxDistance : 1.0e6f;

    const JPH::RRayCast ray(toJolt(origin), toJolt(dir * distance));
    JPH::RayCastResult result;
    const QueryObjectLayerFilter layerFilter(filter.layers);
    const QueryBodyFilter bodyFilter(filter, &m_impl->sensorTable);

    if (!m_impl->system.GetNarrowPhaseQuery().CastRay(ray, result, {}, layerFilter, bodyFilter)) {
        return hit;
    }

    hit = makeRayHit(*m_impl, result.mBodyID, result.mFraction, origin, dir, distance);

    // Resolve the real surface normal now that the sub-shape is known.
    const JPH::BodyLockInterfaceNoLock& lockInterface = m_impl->system.GetBodyLockInterfaceNoLock();
    JPH::BodyLockRead lock(lockInterface, result.mBodyID);
    if (lock.Succeeded()) {
        const JPH::Body& body = lock.GetBody();
        const JPH::RVec3 point = ray.GetPointOnRay(result.mFraction);
        hit.normal = toGlmVec3(body.GetWorldSpaceSurfaceNormal(result.mSubShapeID2, point));
    }
    return hit;
}

std::vector<RayHit> PhysicsWorld::rayCastAll(const glm::dvec3& origin, const glm::vec3& direction,
                                             float maxDistance, const QueryFilter& filter,
                                             std::size_t maxHits) const
{
    std::vector<RayHit> hits;
    if (!m_impl) {
        return hits;
    }
    const float length = glm::length(direction);
    if (!isFinite(origin) || length < 1e-8f || maxHits == 0) {
        return hits;
    }
    const glm::vec3 dir = direction / length;
    const float distance = maxDistance > 0.0f ? maxDistance : 1.0e6f;

    const JPH::RRayCast ray(toJolt(origin), toJolt(dir * distance));
    JPH::RayCastSettings settings;
    settings.SetBackFaceMode(JPH::EBackFaceMode::IgnoreBackFaces);

    AllRayHitsCollector collector(maxHits);
    const QueryObjectLayerFilter layerFilter(filter.layers);
    const QueryBodyFilter bodyFilter(filter, &m_impl->sensorTable);
    m_impl->system.GetNarrowPhaseQuery().CastRay(ray, settings, collector, {}, layerFilter,
                                                 bodyFilter);

    hits.reserve(collector.hits().size());
    for (const JPH::RayCastResult& result : collector.hits()) {
        hits.push_back(
            makeRayHit(*m_impl, result.mBodyID, result.mFraction, origin, dir, distance));
    }
    std::sort(hits.begin(), hits.end(),
              [](const RayHit& a, const RayHit& b) { return a.fraction < b.fraction; });
    return hits;
}

std::vector<OverlapHit> PhysicsWorld::overlapShape(const ShapeDesc& shape,
                                                   const glm::dvec3& position,
                                                   const glm::quat& rotation,
                                                   const QueryFilter& filter) const
{
    std::vector<OverlapHit> hits;
    if (!m_impl || !isFinite(position)) {
        return hits;
    }
    std::string shapeError;
    JPH::ShapeRefC joltShape = buildShape(shape, shapeError);
    if (!joltShape) {
        return hits;
    }

    JPH::CollideShapeSettings settings;
    settings.mMaxSeparationDistance = 0.0f;
    OverlapCollector collector(256);
    const QueryObjectLayerFilter layerFilter(filter.layers);
    const QueryBodyFilter bodyFilter(filter, &m_impl->sensorTable);

    const JPH::RMat44 transform =
        JPH::RMat44::sRotationTranslation(toJolt(rotation), toJolt(position));
    m_impl->system.GetNarrowPhaseQuery().CollideShape(joltShape, JPH::Vec3::sReplicate(1.0f),
                                                      transform, settings, toJolt(position),
                                                      collector, {}, layerFilter, bodyFilter);

    hits.reserve(collector.hits().size());
    for (const JPH::CollideShapeResult& result : collector.hits()) {
        OverlapHit hit;
        hit.bodyId = result.mBodyID2.GetIndexAndSequenceNumber();
        const auto recordIt = m_impl->bodies.find(hit.bodyId);
        if (recordIt != m_impl->bodies.end()) {
            hit.entity = recordIt->second.entity;
            hit.layer = recordIt->second.layer;
            hit.isSensor = recordIt->second.sensor;
        }
        hits.push_back(hit);
    }
    return hits;
}

ShapeCastHit PhysicsWorld::shapeCast(const ShapeDesc& shape, const glm::dvec3& position,
                                     const glm::quat& rotation, const glm::vec3& direction,
                                     float maxDistance, const QueryFilter& filter) const
{
    ShapeCastHit hit;
    if (!m_impl || !isFinite(position)) {
        return hit;
    }
    const float length = glm::length(direction);
    if (length < 1e-8f) {
        return hit;
    }
    std::string shapeError;
    JPH::ShapeRefC joltShape = buildShape(shape, shapeError);
    if (!joltShape) {
        return hit;
    }

    const glm::vec3 dir = direction / length;
    const float distance = maxDistance > 0.0f ? maxDistance : 1.0e6f;
    const JPH::RMat44 start = JPH::RMat44::sRotationTranslation(toJolt(rotation), toJolt(position));
    const JPH::RShapeCast shapeCastArgs(joltShape, JPH::Vec3::sReplicate(1.0f), start,
                                        toJolt(dir * distance));

    JPH::ShapeCastSettings settings;
    settings.mBackFaceModeTriangles = JPH::EBackFaceMode::IgnoreBackFaces;
    ShapeCastCollector collector;
    const QueryObjectLayerFilter layerFilter(filter.layers);
    const QueryBodyFilter bodyFilter(filter, &m_impl->sensorTable);
    m_impl->system.GetNarrowPhaseQuery().CastShape(shapeCastArgs, settings, toJolt(position),
                                                   collector, {}, layerFilter, bodyFilter);

    const std::vector<JPH::ShapeCastResult>& results = collector.hits();
    if (results.empty()) {
        return hit;
    }
    // Jolt does not guarantee order; pick the closest.
    const JPH::ShapeCastResult* closest = &results.front();
    for (const JPH::ShapeCastResult& result : results) {
        if (result.mFraction < closest->mFraction) {
            closest = &result;
        }
    }

    hit.hit = true;
    hit.fraction = closest->mFraction;
    hit.bodyId = closest->mBodyID2.GetIndexAndSequenceNumber();
    hit.position = position + glm::dvec3(dir) * static_cast<double>(distance * hit.fraction);
    hit.normal = toGlmVec3(closest->mPenetrationAxis.Normalized());
    const auto recordIt = m_impl->bodies.find(hit.bodyId);
    if (recordIt != m_impl->bodies.end()) {
        hit.entity = recordIt->second.entity;
    }
    return hit;
}

bool PhysicsWorld::overlapsAny(const ShapeDesc& shape, const glm::dvec3& position,
                               const glm::quat& rotation, const QueryFilter& filter) const
{
    if (!m_impl || !isFinite(position)) {
        return false;
    }
    std::string shapeError;
    JPH::ShapeRefC joltShape = buildShape(shape, shapeError);
    if (!joltShape) {
        return false;
    }
    JPH::CollideShapeSettings settings;
    settings.mMaxSeparationDistance = 0.0f;
    // One hit is enough; the collector early-outs after the first.
    OverlapCollector collector(1);
    const QueryObjectLayerFilter layerFilter(filter.layers);
    const QueryBodyFilter bodyFilter(filter, &m_impl->sensorTable);
    const JPH::RMat44 transform =
        JPH::RMat44::sRotationTranslation(toJolt(rotation), toJolt(position));
    m_impl->system.GetNarrowPhaseQuery().CollideShape(joltShape, JPH::Vec3::sReplicate(1.0f),
                                                      transform, settings, toJolt(position),
                                                      collector, {}, layerFilter, bodyFilter);
    return !collector.hits().empty();
}

bool PhysicsWorld::pointInside(const glm::dvec3& point, const QueryFilter& filter) const
{
    if (!m_impl || !isFinite(point)) {
        return false;
    }
    PointCollector collector;
    const QueryObjectLayerFilter layerFilter(filter.layers);
    const QueryBodyFilter bodyFilter(filter, &m_impl->sensorTable);
    m_impl->system.GetNarrowPhaseQuery().CollidePoint(toJolt(point), collector, {}, layerFilter,
                                                      bodyFilter);
    return !collector.hits().empty();
}

// ---------------------------------------------------------------------------
// Scene integration
// ---------------------------------------------------------------------------
namespace
{
// Maps the authored ColliderComponent onto a ShapeDesc. ConvexHull and
// TriangleMesh carry no geometry in the component itself: the cooker baked it
// into the source asset (`bakedSource` + `bakedShapeIndex`), and the runtime
// resolves it through the asset system. When that geometry is unavailable the
// collider falls back to its authored primitive so a level still loads with
// collision rather than silently losing it.
ShapeDesc shapeFromCollider(const ColliderComponent& collider)
{
    switch (collider.shape) {
    case ColliderShape::Box:
        return ShapeDesc::box(collider.halfExtents);
    case ColliderShape::Sphere:
        return ShapeDesc::sphere(collider.radius);
    case ColliderShape::Capsule:
        return ShapeDesc::capsule(collider.radius, collider.halfHeight);
    case ColliderShape::ConvexHull:
    case ColliderShape::TriangleMesh:
        // Geometry is supplied by the caller that has the cooked asset; this
        // fallback keeps the body present and blocking.
        return ShapeDesc::box(collider.halfExtents);
    }
    return ShapeDesc::box(collider.halfExtents);
}

ObjectLayer layerFromCollider(const ColliderComponent& collider)
{
    if (collider.isTrigger) {
        return ObjectLayer::Trigger;
    }
    if (collider.isStatic) {
        return ObjectLayer::Static;
    }
    // A non-static collider is a dynamic prop. `layer` is the author's explicit
    // override, but its default of 0 means "unset", not "Static": mapping it
    // literally would make every default dynamic prop a static body and it
    // would never fall. Only an explicit non-zero layer is honoured.
    if (collider.layer == 0) {
        return ObjectLayer::Dynamic;
    }
    return collider.layer < kNamedObjectLayers ? static_cast<ObjectLayer>(collider.layer)
                                               : ObjectLayer::Dynamic;
}
} // namespace

std::size_t PhysicsWorld::buildFromScene(Scene& scene)
{
    if (!m_impl) {
        return 0;
    }
    ECSManager& ecs = scene.ecs();
    std::size_t created = 0;

    // Sweep every slot; the ECS reuses indices, so a stale slot is skipped by
    // findEntity returning an invalid handle.
    const std::size_t capacity = ecs.capacity();
    for (EntityIndex index = 0; index < capacity; ++index) {
        const Entity entity = ecs.findEntity(index);
        if (!entity.isValid()) {
            continue;
        }
        const ColliderComponent* collider = ecs.tryGetComponent<ColliderComponent>(entity);
        if (collider == nullptr) {
            continue;
        }
        // One body per entity: a rebuild after a hot reload must not stack
        // duplicates.
        if (entityBody(entity) != 0) {
            continue;
        }

        const Transform* transform = scene.transform(entity);
        const glm::dvec3 worldPosition =
            transform != nullptr ? transform->worldPosition() : glm::dvec3(0.0);
        const glm::quat worldRotation =
            transform != nullptr ? transform->rotation() : glm::quat(1.0f, 0.0f, 0.0f, 0.0f);

        BodyDesc desc;
        desc.shape = shapeFromCollider(*collider);
        desc.motion = collider->isStatic ? MotionType::Static : MotionType::Dynamic;
        desc.layer = layerFromCollider(*collider);
        desc.collisionMask = defaultCollisionMask(desc.layer);
        // The collider's `center` is an offset in the entity's local space.
        desc.position = worldPosition + glm::dvec3(worldRotation * collider->center);
        desc.rotation = worldRotation;
        desc.isSensor = collider->isTrigger;
        desc.entity = entity;

        const std::uint32_t bodyId = createBody(desc);
        if (bodyId != 0) {
            m_impl->bodies[bodyId].entityOffset = collider->center;
            ++created;
        }
    }
    return created;
}

std::size_t PhysicsWorld::syncToScene(Scene& scene, float alpha)
{
    if (!m_impl) {
        return 0;
    }
    std::size_t updated = 0;
    for (const auto& [bodyId, record] : m_impl->bodies) {
        (void)bodyId;
        if (!record.entity.isValid()) {
            continue;
        }
        // Static bodies are authored, not simulated: writing them back would
        // fight the level data.
        const JPH::BodyID joltId(bodyId);
        if (m_impl->system.GetBodyInterface().GetMotionType(joltId) == JPH::EMotionType::Static) {
            continue;
        }
        Transform* transform = scene.transform(record.entity);
        if (transform == nullptr) {
            continue;
        }
        RenderTransform interpolated;
        if (!interpolatedTransform(bodyId, alpha, interpolated)) {
            continue;
        }
        // The body sits at the collider's centre; the entity is offset from it.
        transform->setPosition(interpolated.position -
                               glm::dvec3(interpolated.rotation * record.entityOffset));
        transform->setRotation(interpolated.rotation);
        ++updated;
    }
    return updated;
}

// ---------------------------------------------------------------------------
// Debug draw
// ---------------------------------------------------------------------------
namespace
{
void appendBoxLines(std::vector<PhysicsWorld::DebugLine>& out, const glm::dvec3& center,
                    const glm::quat& rotation, const glm::vec3& halfExtents, const glm::vec4& color)
{
    // 8 corners in local space, then 12 edges.
    const glm::vec3 he = glm::abs(halfExtents);
    glm::vec3 corners[8];
    for (int i = 0; i < 8; ++i) {
        corners[i] =
            glm::vec3((i & 1) ? he.x : -he.x, (i & 2) ? he.y : -he.y, (i & 4) ? he.z : -he.z);
    }
    static constexpr int kEdges[12][2] = {{0, 1}, {1, 3}, {3, 2}, {2, 0}, {4, 5}, {5, 7},
                                          {7, 6}, {6, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    for (const auto& edge : kEdges) {
        const glm::vec3 a = glm::vec3(center) + rotation * corners[edge[0]];
        const glm::vec3 b = glm::vec3(center) + rotation * corners[edge[1]];
        out.push_back({a, b, color});
    }
}

} // namespace

void PhysicsWorld::collectDebugLines(std::vector<DebugLine>& outLines, bool includeStatic) const
{
    if (!m_impl) {
        return;
    }
    const glm::vec4 dynamicColor(0.25f, 0.85f, 0.35f, 1.0f);
    const glm::vec4 staticColor(0.55f, 0.58f, 0.62f, 1.0f);
    const glm::vec4 sensorColor(0.95f, 0.75f, 0.20f, 1.0f);
    const glm::vec4 sleepingColor(0.35f, 0.45f, 0.55f, 1.0f);

    const JPH::BodyInterface& bodyInterface = m_impl->system.GetBodyInterface();
    for (const auto& [bodyId, record] : m_impl->bodies) {
        const JPH::BodyID joltId(bodyId);
        const JPH::EMotionType motion = bodyInterface.GetMotionType(joltId);
        if (motion == JPH::EMotionType::Static && !includeStatic) {
            continue;
        }

        glm::vec4 color = dynamicColor;
        if (record.sensor) {
            color = sensorColor;
        } else if (motion == JPH::EMotionType::Static) {
            color = staticColor;
        } else if (!bodyInterface.IsActive(joltId)) {
            color = sleepingColor;
        }

        const glm::dvec3 position = record.currPosition;
        const glm::quat rotation = record.currRotation;

        // Draw the body's bounding box rather than its exact shape. A hull or
        // mesh outline would need the shape's triangles; the AABB is what a
        // physics debug view is actually read for, and it is cheap.
        const JPH::AABox bounds = bodyInterface.GetTransformedShape(joltId).GetWorldSpaceBounds();
        const glm::dvec3 center = toGlm(bounds.GetCenter());
        const glm::vec3 halfExtents = toGlmVec3(bounds.GetExtent());
        appendBoxLines(outLines, center, glm::quat(1.0f, 0.0f, 0.0f, 0.0f), halfExtents, color);

        // A short axis marker makes rotation visible on a symmetric AABB.
        const glm::vec3 forward = rotation * glm::vec3(0.0f, 0.0f, 1.0f);
        outLines.push_back({glm::vec3(position), glm::vec3(position) + forward * 0.5f, color});
    }
}

} // namespace ge::physics
