// tests/m5_physics_tests.cpp
// M5-01: physics world, layers, queries, fixed-step integration, interpolation,
// determinism, and scene integration.
//
// These run on the CPU with no GPU and no window, which is exactly the headless
// dedicated-server configuration (D-10): if a test here fails, the server
// simulates a different world from the client.
#include "physics/physics_layers.h"
#include "physics/physics_world.h"

#include "core/Scene.h"
#include "scene/components.h"
#include "testing_framework.h"

#include <cmath>
#include <vector>

using namespace ge;
using namespace ge::physics;

namespace
{

// A world with a ground plane and nothing else. Gravity is Jolt's default.
struct GroundWorld {
    PhysicsWorld world;

    explicit GroundWorld(const PhysicsWorldConfig& config = {}) : world(config)
    {
        BodyDesc ground;
        ground.shape = ShapeDesc::box(glm::vec3(50.0f, 0.5f, 50.0f));
        ground.motion = MotionType::Static;
        ground.layer = ObjectLayer::Static;
        ground.position = glm::dvec3(0.0, -0.5, 0.0);
        groundId = world.createBody(ground);
    }

    std::uint32_t groundId = 0;
};

BodyDesc makeDynamicBox(const glm::dvec3& position, const glm::vec3& halfExtents = glm::vec3(0.5f))
{
    BodyDesc desc;
    desc.shape = ShapeDesc::box(halfExtents);
    desc.motion = MotionType::Dynamic;
    desc.layer = ObjectLayer::Dynamic;
    desc.position = position;
    return desc;
}

} // namespace

// ---------------------------------------------------------------------------
// Layers and filters
// ---------------------------------------------------------------------------
TEST_CASE("m5-01 layer bits and the default collision matrix")
{
    CHECK(layerBit(ObjectLayer::Static) == 1u);
    CHECK(layerBit(ObjectLayer::Dynamic) == 2u);
    CHECK(layerBit(ObjectLayer::Character) == 4u);
    // Out-of-range indices yield no layers rather than undefined shifts.
    CHECK(layerBit(static_cast<std::uint8_t>(32)) == 0u);
    CHECK(layerBit(static_cast<std::uint8_t>(200)) == 0u);

    // Static blocks movers.
    CHECK(layersCollide(ObjectLayer::Static, defaultCollisionMask(ObjectLayer::Static),
                        ObjectLayer::Dynamic, defaultCollisionMask(ObjectLayer::Dynamic)));
    // Triggers never see each other, in either direction.
    CHECK(!layersCollide(ObjectLayer::Trigger, defaultCollisionMask(ObjectLayer::Trigger),
                         ObjectLayer::Trigger, defaultCollisionMask(ObjectLayer::Trigger)));
    // Debris does not pair with debris.
    CHECK(!layersCollide(ObjectLayer::Debris, defaultCollisionMask(ObjectLayer::Debris),
                         ObjectLayer::Debris, defaultCollisionMask(ObjectLayer::Debris)));
    // Projectiles do not pair with debris.
    CHECK(!layersCollide(ObjectLayer::Projectile, defaultCollisionMask(ObjectLayer::Projectile),
                         ObjectLayer::Debris, defaultCollisionMask(ObjectLayer::Debris)));
    // A trigger still detects a character: the trigger's mask includes
    // Character and the character's mask includes Trigger. The sensor flag is
    // what stops the trigger from pushing, not the mask.
    CHECK(layersCollide(ObjectLayer::Trigger, defaultCollisionMask(ObjectLayer::Trigger),
                        ObjectLayer::Character, defaultCollisionMask(ObjectLayer::Character)));
    // A trigger never pairs with a sensor.
    CHECK(!layersCollide(ObjectLayer::Trigger, defaultCollisionMask(ObjectLayer::Trigger),
                         ObjectLayer::Sensor, defaultCollisionMask(ObjectLayer::Sensor)));

    // The rule is symmetric: one side refusing is enough to stop the pair.
    CHECK(!layersCollide(ObjectLayer::Dynamic, kNoLayers, ObjectLayer::Static,
                         defaultCollisionMask(ObjectLayer::Static)));
}

TEST_CASE("m5-01 query filter ignores listed user data")
{
    QueryFilter filter;
    CHECK(!filter.shouldIgnore(7));
    filter.ignore(7);
    CHECK(filter.shouldIgnore(7));
    CHECK(!filter.shouldIgnore(8));
    // The ignore list is bounded; overflowing it must not write out of bounds.
    for (int i = 0; i < 20; ++i) {
        filter.ignore(std::uint64_t{100} + static_cast<std::uint64_t>(i));
    }
    CHECK(filter.ignoreUserDataCount == 4);
}

// ---------------------------------------------------------------------------
// Body lifecycle
// ---------------------------------------------------------------------------
TEST_CASE("m5-01 body creation rejects invalid input and reports why")
{
    PhysicsWorld world;
    CHECK(world.bodyCount() == 0);

    // Non-finite position.
    BodyDesc bad = makeDynamicBox(glm::dvec3(0.0));
    bad.position = glm::dvec3(std::nan(""), 0.0, 0.0);
    CHECK(world.createBody(bad) == 0);
    CHECK(!world.lastError().empty());

    // A convex hull with too few points.
    BodyDesc hull = makeDynamicBox(glm::dvec3(0.0));
    hull.shape = ShapeDesc::convexHull({glm::vec3(0.0f), glm::vec3(1.0f, 0.0f, 0.0f)});
    CHECK(world.createBody(hull) == 0);

    // A triangle mesh whose index count is not a multiple of three.
    BodyDesc mesh = makeDynamicBox(glm::dvec3(0.0));
    mesh.shape = ShapeDesc::triangleMesh(
        {glm::vec3(0.0f), glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f)}, {0, 1});
    CHECK(world.createBody(mesh) == 0);

    // A valid body still works after the failures.
    CHECK(world.createBody(makeDynamicBox(glm::dvec3(0.0, 5.0, 0.0))) != 0);
    CHECK(world.bodyCount() == 1);
}

TEST_CASE("m5-01 body ids are stable and destroying one is idempotent")
{
    PhysicsWorld world;
    const std::uint32_t a = world.createBody(makeDynamicBox(glm::dvec3(0.0, 1.0, 0.0)));
    const std::uint32_t b = world.createBody(makeDynamicBox(glm::dvec3(1.0, 1.0, 0.0)));
    REQUIRE(a != 0);
    REQUIRE(b != 0);
    CHECK(a != b);
    CHECK(world.isValidBody(a));
    CHECK(world.isValidBody(b));

    world.destroyBody(a);
    CHECK(!world.isValidBody(a));
    CHECK(world.isValidBody(b));
    CHECK(world.bodyCount() == 1);

    // Destroying twice is a no-op, not a crash.
    world.destroyBody(a);
    CHECK(world.bodyCount() == 1);

    // The id is never reused, so a stale id cannot alias a new body.
    const std::uint32_t c = world.createBody(makeDynamicBox(glm::dvec3(2.0, 1.0, 0.0)));
    CHECK(c != a);
}

// ---------------------------------------------------------------------------
// Fixed-step integration
// ---------------------------------------------------------------------------
TEST_CASE("m5-01 a dynamic body falls under gravity and lands on the ground")
{
    GroundWorld ground;
    REQUIRE(ground.groundId != 0);

    const std::uint32_t box = ground.world.createBody(makeDynamicBox(glm::dvec3(0.0, 5.0, 0.0)));
    REQUIRE(box != 0);

    // 2 seconds at 60 Hz is 120 steps: plenty of time to fall 5 m and settle.
    for (int i = 0; i < 120; ++i) {
        REQUIRE(ground.world.step());
    }

    glm::dvec3 position(0.0);
    glm::quat rotation(1.0f, 0.0f, 0.0f, 0.0f);
    REQUIRE(ground.world.bodyTransform(box, position, rotation));
    // The box is 1 m tall (half extent 0.5) and the ground's top is at y = 0,
    // so a resting box's centre sits at y = 0.5.
    CHECK(position.y > 0.4);
    CHECK(position.y < 0.62);
    CHECK(std::abs(position.x) < 0.05);
    CHECK(std::abs(position.z) < 0.05);
}

TEST_CASE("m5-01 a static body does not move under gravity")
{
    GroundWorld ground;
    glm::dvec3 before(0.0);
    glm::quat rotation(1.0f, 0.0f, 0.0f, 0.0f);
    REQUIRE(ground.world.bodyTransform(ground.groundId, before, rotation));

    for (int i = 0; i < 60; ++i) {
        REQUIRE(ground.world.step());
    }

    glm::dvec3 after(0.0);
    REQUIRE(ground.world.bodyTransform(ground.groundId, after, rotation));
    CHECK(after.y == before.y);
    CHECK(after.x == before.x);
}

TEST_CASE("m5-01 a kinematic body ignores gravity but moves when teleported")
{
    PhysicsWorld world;
    BodyDesc desc;
    desc.shape = ShapeDesc::box(glm::vec3(0.5f));
    desc.motion = MotionType::Kinematic;
    desc.layer = ObjectLayer::Dynamic;
    desc.position = glm::dvec3(0.0, 10.0, 0.0);
    const std::uint32_t body = world.createBody(desc);
    REQUIRE(body != 0);

    for (int i = 0; i < 60; ++i) {
        REQUIRE(world.step());
    }
    glm::dvec3 position(0.0);
    glm::quat rotation(1.0f, 0.0f, 0.0f, 0.0f);
    REQUIRE(world.bodyTransform(body, position, rotation));
    CHECK(std::abs(position.y - 10.0) < 1e-4);

    world.setBodyTransform(body, glm::dvec3(3.0, 10.0, 0.0), rotation);
    REQUIRE(world.bodyTransform(body, position, rotation));
    CHECK(std::abs(position.x - 3.0) < 1e-4);
}

TEST_CASE("m5-01 stepMultiple runs exactly the requested number of steps")
{
    GroundWorld ground;
    const std::uint32_t box = ground.world.createBody(makeDynamicBox(glm::dvec3(0.0, 5.0, 0.0)));
    REQUIRE(box != 0);
    CHECK(ground.world.stepCount() == 0);
    CHECK(ground.world.stepMultiple(10) == 10);
    CHECK(ground.world.stepCount() == 10);
    CHECK(ground.world.stepMultiple(5) == 5);
    CHECK(ground.world.stepCount() == 15);
}

// ---------------------------------------------------------------------------
// Determinism (M5-01's headless requirement)
// ---------------------------------------------------------------------------
TEST_CASE("m5-01 identical worlds stepped identically produce identical state hashes")
{
    // Two independent worlds, the same bodies, the same step count. This is the
    // property the dedicated server depends on: a replay of the same inputs
    // must reach the same state.
    auto build = [](PhysicsWorld& world) {
        BodyDesc ground;
        ground.shape = ShapeDesc::box(glm::vec3(50.0f, 0.5f, 50.0f));
        ground.motion = MotionType::Static;
        ground.position = glm::dvec3(0.0, -0.5, 0.0);
        world.createBody(ground);

        for (int i = 0; i < 8; ++i) {
            BodyDesc box = makeDynamicBox(
                glm::dvec3(static_cast<double>(i) * 1.5, 3.0 + static_cast<double>(i) * 0.5, 0.0));
            box.linearVelocity = glm::vec3(0.5f, 0.0f, 0.25f);
            world.createBody(box);
        }
    };

    // Single-threaded on both sides: worker count is part of the determinism
    // contract, and Jolt's multithreaded solver is deterministic only for a
    // fixed job count.
    PhysicsWorldConfig config;
    config.workerThreads = 1;

    PhysicsWorld a(config);
    PhysicsWorld b(config);
    build(a);
    build(b);
    REQUIRE(a.bodyCount() == b.bodyCount());

    for (int i = 0; i < 90; ++i) {
        REQUIRE(a.step());
        REQUIRE(b.step());
    }

    CHECK(a.stateHash() == b.stateHash());
    CHECK(a.stepCount() == b.stepCount());

    // And the hash is sensitive to state: stepping one world further changes it.
    const std::uint64_t before = a.stateHash();
    REQUIRE(a.step());
    CHECK(a.stateHash() != before);
}

TEST_CASE("m5-01 a world rebuilt with the same bodies hashes the same before stepping")
{
    PhysicsWorldConfig config;
    config.workerThreads = 1;
    PhysicsWorld a(config);
    PhysicsWorld b(config);

    for (PhysicsWorld* world : {&a, &b}) {
        BodyDesc ground;
        ground.shape = ShapeDesc::box(glm::vec3(20.0f, 0.5f, 20.0f));
        ground.motion = MotionType::Static;
        ground.position = glm::dvec3(0.0, -0.5, 0.0);
        world->createBody(ground);
        world->createBody(makeDynamicBox(glm::dvec3(0.0, 4.0, 0.0)));
    }
    CHECK(a.stateHash() == b.stateHash());
}

// ---------------------------------------------------------------------------
// Interpolation
// ---------------------------------------------------------------------------
TEST_CASE("m5-01 interpolation blends between the last two fixed steps")
{
    GroundWorld ground;
    const std::uint32_t box = ground.world.createBody(makeDynamicBox(glm::dvec3(0.0, 20.0, 0.0)));
    REQUIRE(box != 0);

    REQUIRE(ground.world.step());

    RenderTransform atZero;
    RenderTransform atOne;
    RenderTransform atHalf;
    REQUIRE(ground.world.interpolatedTransform(box, 0.0f, atZero));
    REQUIRE(ground.world.interpolatedTransform(box, 1.0f, atOne));
    REQUIRE(ground.world.interpolatedTransform(box, 0.5f, atHalf));

    // alpha 0 is the previous step, alpha 1 the current one, and 0.5 sits
    // between them. A falling body moves down, so y decreases.
    CHECK(atZero.position.y >= atOne.position.y);
    CHECK(atHalf.position.y <= atZero.position.y + 1e-6);
    CHECK(atHalf.position.y >= atOne.position.y - 1e-6);
    const double expected = (atZero.position.y + atOne.position.y) * 0.5;
    CHECK(std::abs(atHalf.position.y - expected) < 1e-6);

    // Out-of-range alpha is clamped, not extrapolated.
    RenderTransform below;
    RenderTransform above;
    REQUIRE(ground.world.interpolatedTransform(box, -5.0f, below));
    REQUIRE(ground.world.interpolatedTransform(box, 5.0f, above));
    CHECK(std::abs(below.position.y - atZero.position.y) < 1e-9);
    CHECK(std::abs(above.position.y - atOne.position.y) < 1e-9);
}

TEST_CASE("m5-01 teleporting a body resets its interpolation history")
{
    PhysicsWorld world;
    const std::uint32_t box = world.createBody(makeDynamicBox(glm::dvec3(0.0, 5.0, 0.0)));
    REQUIRE(box != 0);
    REQUIRE(world.step());

    world.setBodyTransform(box, glm::dvec3(100.0, 5.0, 0.0), glm::quat(1.0f, 0.0f, 0.0f, 0.0f));

    // With history reset, every alpha reports the new position: the renderer
    // must not smear across a teleport.
    for (float alpha : {0.0f, 0.25f, 0.5f, 1.0f}) {
        RenderTransform transform;
        REQUIRE(world.interpolatedTransform(box, alpha, transform));
        CHECK(std::abs(transform.position.x - 100.0) < 1e-4);
    }
}

// ---------------------------------------------------------------------------
// Ray queries
// ---------------------------------------------------------------------------
TEST_CASE("m5-01 ray cast finds the closest body and reports its entity")
{
    PhysicsWorld world;
    ECSManager ecs;
    Scene scene(ecs);
    const Entity target = scene.createEntity("target");

    BodyDesc desc;
    desc.shape = ShapeDesc::box(glm::vec3(1.0f));
    desc.motion = MotionType::Static;
    desc.layer = ObjectLayer::Static;
    desc.position = glm::dvec3(0.0, 0.0, -10.0);
    desc.entity = target;
    const std::uint32_t body = world.createBody(desc);
    REQUIRE(body != 0);

    // A second box further away: the closest hit must win.
    BodyDesc far = desc;
    far.position = glm::dvec3(0.0, 0.0, -20.0);
    far.entity = Entity{};
    REQUIRE(world.createBody(far) != 0);

    const RayHit hit = world.rayCast(glm::dvec3(0.0), glm::vec3(0.0f, 0.0f, -1.0f), 100.0f);
    REQUIRE(hit.hit);
    CHECK(hit.bodyId == body);
    CHECK(hit.entity == target);
    CHECK(hit.layer == ObjectLayer::Static);
    // The box spans z in [-11, -9], so the near face is at z = -9.
    CHECK(std::abs(hit.position.z + 9.0) < 1e-3);
    CHECK(hit.fraction > 0.0f);
    CHECK(hit.fraction < 1.0f);
    // The near face's normal points back along +z.
    CHECK(hit.normal.z > 0.9f);
}

TEST_CASE("m5-01 ray cast misses when nothing is in the way")
{
    PhysicsWorld world;
    const RayHit hit = world.rayCast(glm::dvec3(0.0), glm::vec3(0.0f, 0.0f, -1.0f), 100.0f);
    CHECK(!hit.hit);

    // A degenerate direction is rejected rather than producing NaN.
    CHECK(!world.rayCast(glm::dvec3(0.0), glm::vec3(0.0f), 100.0f).hit);
    // A non-finite origin is rejected.
    CHECK(
        !world.rayCast(glm::dvec3(std::nan(""), 0.0, 0.0), glm::vec3(0.0f, 0.0f, -1.0f), 1.0f).hit);
}

TEST_CASE("m5-01 ray cast respects the layer mask and the ignore list")
{
    PhysicsWorld world;
    BodyDesc desc;
    desc.shape = ShapeDesc::box(glm::vec3(1.0f));
    desc.motion = MotionType::Static;
    desc.layer = ObjectLayer::Static;
    desc.position = glm::dvec3(0.0, 0.0, -10.0);
    const std::uint32_t body = world.createBody(desc);
    REQUIRE(body != 0);

    // Filtering out the Static layer finds nothing.
    QueryFilter staticOff;
    staticOff.layers = layerBit(ObjectLayer::Dynamic);
    CHECK(!world.rayCast(glm::dvec3(0.0), glm::vec3(0.0f, 0.0f, -1.0f), 100.0f, staticOff).hit);

    // Ignoring the body's user data finds nothing. A body with no entity stores
    // 0xFFFFFFFF as its user data.
    QueryFilter ignoreIt;
    ignoreIt.ignore(0xFFFFFFFFu);
    CHECK(!world.rayCast(glm::dvec3(0.0), glm::vec3(0.0f, 0.0f, -1.0f), 100.0f, ignoreIt).hit);

    // The default filter still finds it.
    CHECK(world.rayCast(glm::dvec3(0.0), glm::vec3(0.0f, 0.0f, -1.0f), 100.0f).hit);
}

TEST_CASE("m5-01 rayCastAll returns every hit sorted by distance")
{
    PhysicsWorld world;
    for (int i = 1; i <= 3; ++i) {
        BodyDesc desc;
        desc.shape = ShapeDesc::box(glm::vec3(0.5f));
        desc.motion = MotionType::Static;
        desc.layer = ObjectLayer::Static;
        desc.position = glm::dvec3(0.0, 0.0, -static_cast<double>(i) * 5.0);
        REQUIRE(world.createBody(desc) != 0);
    }

    const std::vector<RayHit> hits =
        world.rayCastAll(glm::dvec3(0.0), glm::vec3(0.0f, 0.0f, -1.0f), 100.0f);
    REQUIRE(hits.size() == 3);
    for (std::size_t i = 1; i < hits.size(); ++i) {
        CHECK(hits[i].fraction >= hits[i - 1].fraction);
    }
    // The nearest box is at z = -5, so its near face is at -4.5.
    CHECK(std::abs(hits[0].position.z + 4.5) < 1e-2);

    // The cap is honoured.
    const std::vector<RayHit> capped =
        world.rayCastAll(glm::dvec3(0.0), glm::vec3(0.0f, 0.0f, -1.0f), 100.0f, {}, 2);
    CHECK(capped.size() == 2);
}

// ---------------------------------------------------------------------------
// Shape queries
// ---------------------------------------------------------------------------
TEST_CASE("m5-01 overlap and point queries find bodies by shape")
{
    PhysicsWorld world;
    BodyDesc desc;
    desc.shape = ShapeDesc::box(glm::vec3(1.0f));
    desc.motion = MotionType::Static;
    desc.layer = ObjectLayer::Static;
    desc.position = glm::dvec3(0.0, 0.0, -10.0);
    const std::uint32_t body = world.createBody(desc);
    REQUIRE(body != 0);

    // A sphere overlapping the box.
    const std::vector<OverlapHit> hits = world.overlapShape(
        ShapeDesc::sphere(1.0f), glm::dvec3(0.0, 0.0, -9.5), glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
    REQUIRE(!hits.empty());
    CHECK(hits[0].bodyId == body);

    // The same sphere far away overlaps nothing.
    CHECK(world
              .overlapShape(ShapeDesc::sphere(1.0f), glm::dvec3(0.0, 0.0, 50.0),
                            glm::quat(1.0f, 0.0f, 0.0f, 0.0f))
              .empty());
    CHECK(!world.overlapsAny(ShapeDesc::sphere(1.0f), glm::dvec3(0.0, 0.0, 50.0),
                             glm::quat(1.0f, 0.0f, 0.0f, 0.0f)));
    CHECK(world.overlapsAny(ShapeDesc::sphere(1.0f), glm::dvec3(0.0, 0.0, -9.5),
                            glm::quat(1.0f, 0.0f, 0.0f, 0.0f)));

    // Point inside / outside.
    CHECK(world.pointInside(glm::dvec3(0.0, 0.0, -10.0)));
    CHECK(!world.pointInside(glm::dvec3(0.0, 0.0, 50.0)));
}

TEST_CASE("m5-01 shape cast reports the first blocking surface")
{
    PhysicsWorld world;
    BodyDesc desc;
    desc.shape = ShapeDesc::box(glm::vec3(1.0f));
    desc.motion = MotionType::Static;
    desc.layer = ObjectLayer::Static;
    desc.position = glm::dvec3(0.0, 0.0, -10.0);
    REQUIRE(world.createBody(desc) != 0);

    // Sweep a small sphere from the origin toward the box.
    const ShapeCastHit hit =
        world.shapeCast(ShapeDesc::sphere(0.25f), glm::dvec3(0.0),
                        glm::quat(1.0f, 0.0f, 0.0f, 0.0f), glm::vec3(0.0f, 0.0f, -1.0f), 100.0f);
    REQUIRE(hit.hit);
    // The sphere's surface stops 0.25 m short of the box's near face at z = -9.
    CHECK(std::abs(hit.position.z + 8.75) < 0.05);

    // Sweeping away from the box hits nothing.
    const ShapeCastHit miss =
        world.shapeCast(ShapeDesc::sphere(0.25f), glm::dvec3(0.0),
                        glm::quat(1.0f, 0.0f, 0.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f), 100.0f);
    CHECK(!miss.hit);
}

// ---------------------------------------------------------------------------
// Scene integration
// ---------------------------------------------------------------------------
TEST_CASE("m5-01 buildFromScene creates one body per collider and syncs transforms back")
{
    ECSManager ecs;
    Scene scene(ecs);
    PhysicsWorld world;

    const Entity groundEntity = scene.createEntity("ground");
    ColliderComponent groundCollider;
    groundCollider.shape = ColliderShape::Box;
    groundCollider.halfExtents = glm::vec3(20.0f, 0.5f, 20.0f);
    groundCollider.isStatic = true;
    ecs.addComponent<ColliderComponent>(groundEntity, groundCollider);
    scene.transform(groundEntity)->setPosition(glm::dvec3(0.0, -0.5, 0.0));

    const Entity boxEntity = scene.createEntity("crate");
    ColliderComponent boxCollider;
    boxCollider.shape = ColliderShape::Box;
    boxCollider.halfExtents = glm::vec3(0.5f);
    boxCollider.isStatic = false;
    ecs.addComponent<ColliderComponent>(boxEntity, boxCollider);
    scene.transform(boxEntity)->setPosition(glm::dvec3(0.0, 6.0, 0.0));
    scene.updateTransforms();

    CHECK(world.buildFromScene(scene) == 2);
    CHECK(world.bodyCount() == 2);
    CHECK(world.entityBody(boxEntity) != 0);
    CHECK(world.entityBody(groundEntity) != 0);
    // The static collider is a static body, the other a dynamic one.
    CHECK(world.motionType(world.entityBody(groundEntity)) == MotionType::Static);
    CHECK(world.motionType(world.entityBody(boxEntity)) == MotionType::Dynamic);

    // Rebuilding must not stack duplicate bodies on the same entity.
    CHECK(world.buildFromScene(scene) == 0);
    CHECK(world.bodyCount() == 2);

    for (int i = 0; i < 120; ++i) {
        REQUIRE(world.step());
    }
    const std::size_t synced = world.syncToScene(scene, 1.0f);
    CHECK(synced == 1); // only the dynamic body is written back

    // The crate's Transform now reflects the simulation.
    const Transform* crate = scene.transform(boxEntity);
    REQUIRE(crate != nullptr);
    CHECK(crate->position().y > 0.4);
    CHECK(crate->position().y < 0.62);

    // The static ground's authored transform is untouched.
    const Transform* ground = scene.transform(groundEntity);
    REQUIRE(ground != nullptr);
    CHECK(std::abs(ground->position().y + 0.5) < 1e-9);
}

TEST_CASE("m5-01 trigger colliders become sensors that do not push")
{
    ECSManager ecs;
    Scene scene(ecs);
    PhysicsWorld world;

    const Entity triggerEntity = scene.createEntity("trigger");
    ColliderComponent trigger;
    trigger.shape = ColliderShape::Box;
    trigger.halfExtents = glm::vec3(2.0f);
    trigger.isStatic = true;
    trigger.isTrigger = true;
    ecs.addComponent<ColliderComponent>(triggerEntity, trigger);
    scene.updateTransforms();

    REQUIRE(world.buildFromScene(scene) == 1);
    const std::uint32_t body = world.entityBody(triggerEntity);
    REQUIRE(body != 0);
    CHECK(world.isSensor(body));
    CHECK(world.objectLayer(body) == ObjectLayer::Trigger);

    // A dynamic box dropped into the trigger falls straight through it.
    const std::uint32_t falling = world.createBody(makeDynamicBox(glm::dvec3(0.0, 5.0, 0.0)));
    REQUIRE(falling != 0);
    for (int i = 0; i < 90; ++i) {
        REQUIRE(world.step());
    }
    glm::dvec3 position(0.0);
    glm::quat rotation(1.0f, 0.0f, 0.0f, 0.0f);
    REQUIRE(world.bodyTransform(falling, position, rotation));
    // It passed the trigger's volume (which spans y in [-2, 2]) and kept going.
    CHECK(position.y < -2.0);
}

// ---------------------------------------------------------------------------
// Debug draw
// ---------------------------------------------------------------------------
TEST_CASE("m5-01 debug lines cover dynamic bodies and optionally static ones")
{
    GroundWorld ground;
    REQUIRE(ground.world.createBody(makeDynamicBox(glm::dvec3(0.0, 5.0, 0.0))) != 0);
    REQUIRE(ground.world.step());

    std::vector<PhysicsWorld::DebugLine> dynamicOnly;
    ground.world.collectDebugLines(dynamicOnly, false);
    CHECK(!dynamicOnly.empty());
    // A box contributes 12 edges plus one axis marker.
    CHECK(dynamicOnly.size() == 13);

    std::vector<PhysicsWorld::DebugLine> withStatic;
    ground.world.collectDebugLines(withStatic, true);
    CHECK(withStatic.size() > dynamicOnly.size());

    // Every line has finite endpoints.
    for (const PhysicsWorld::DebugLine& line : withStatic) {
        CHECK(std::isfinite(line.from.x));
        CHECK(std::isfinite(line.to.x));
    }
}

// ---------------------------------------------------------------------------
// Contact events
// ---------------------------------------------------------------------------
TEST_CASE("m5-01 contact events are cleared at the start of each step")
{
    GroundWorld ground;
    REQUIRE(ground.world.createBody(makeDynamicBox(glm::dvec3(0.0, 3.0, 0.0))) != 0);
    for (int i = 0; i < 120; ++i) {
        REQUIRE(ground.world.step());
    }
    // The event list is a per-step snapshot, never an unbounded accumulator.
    CHECK(ground.world.contactEvents().size() < 1000);
}

// ---------------------------------------------------------------------------
// Capacity and configuration
// ---------------------------------------------------------------------------
TEST_CASE("m5-01 a tiny body budget reports exhaustion instead of overrunning")
{
    PhysicsWorldConfig config;
    config.maxBodies = 4;
    PhysicsWorld world(config);

    std::size_t created = 0;
    for (int i = 0; i < 10; ++i) {
        if (world.createBody(makeDynamicBox(glm::dvec3(0.0, 1.0 + static_cast<double>(i), 0.0))) !=
            0) {
            ++created;
        }
    }
    CHECK(created == 4);
    CHECK(world.bodyCount() == 4);
    CHECK(!world.lastError().empty());
}

TEST_CASE("m5-01 an invalid fixed step falls back to 60 Hz")
{
    PhysicsWorldConfig config;
    config.fixedStep = 0.0;
    PhysicsWorld world(config);
    CHECK(std::abs(world.fixedStep() - 1.0 / 60.0) < 1e-12);

    config.fixedStep = std::nan("");
    PhysicsWorld other(config);
    CHECK(std::abs(other.fixedStep() - 1.0 / 60.0) < 1e-12);
}
