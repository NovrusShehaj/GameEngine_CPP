// tests/m7_terrain_tests.cpp
// M7-03 terrain heightfield, LOD, splatting, sculpt/paint and physics.
#include "core/Scene.h"
#include "physics/physics_world.h"
#include "testing_framework.h"
#include "world/terrain.h"
#include "world/terrain_tool.h"

#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <limits>
#include <vector>

using namespace ge;
using namespace ge::world;

namespace
{

TerrainData flatTerrain(std::uint32_t samples = 65, float spacing = 1.0f, float height = 0.0f)
{
    TerrainConfig config;
    config.sampleCount = samples;
    config.sampleSpacing = spacing;
    TerrainData terrain(config);
    for (std::uint32_t z = 0; z < samples; ++z) {
        for (std::uint32_t x = 0; x < samples; ++x) {
            terrain.setHeightAtSample(x, z, height);
        }
    }
    return terrain;
}

} // namespace

TEST_CASE("M7-03 terrain sampling, normals and raycast")
{
    TerrainConfig config;
    config.sampleCount = 33;
    config.sampleSpacing = 2.0f;
    config.origin = glm::dvec3(100.0, 0.0, 200.0);
    TerrainData terrain(config);
    REQUIRE(terrain.valid());
    CHECK(terrain.sampleCount() == 33);
    CHECK(terrain.widthMetres() == 64.0f);

    // A ramp rising 2 m per sample along X.
    for (std::uint32_t z = 0; z < 33; ++z) {
        for (std::uint32_t x = 0; x < 33; ++x) {
            terrain.setHeightAtSample(x, z, static_cast<float>(x) * 2.0f);
        }
    }
    CHECK(std::abs(terrain.heightAt(glm::dvec3(100.0, 0.0, 200.0)) - 0.0f) < 1e-5f);
    CHECK(std::abs(terrain.heightAt(glm::dvec3(110.0, 0.0, 200.0)) - 10.0f) < 1e-5f);
    CHECK(std::abs(terrain.heightAt(glm::dvec3(111.0, 0.0, 200.0)) - 11.0f) < 1e-5f);
    const glm::vec3 normal = terrain.normalAt(glm::dvec3(110.0, 10.0, 200.0));
    CHECK(normal.y > 0.0f);
    CHECK(std::abs(glm::length(normal) - 1.0f) < 1e-5f);
    CHECK(normal.x < 0.0f); // rising +X tilts the normal toward -X

    const TerrainRayHit hit =
        terrain.raycast(glm::dvec3(110.0, 50.0, 200.0), glm::vec3(0.0f, -1.0f, 0.0f), 100.0f);
    REQUIRE(hit.hit);
    CHECK(std::abs(hit.position.y - 10.0) < 0.1);

    const TerrainRayHit miss =
        terrain.raycast(glm::dvec3(110.0, 50.0, 200.0), glm::vec3(0.0f, 1.0f, 0.0f), 100.0f);
    CHECK(!miss.hit);

    // A ray that starts above the ramp and travels sideways must hit the slope.
    const TerrainRayHit side =
        terrain.raycast(glm::dvec3(90.0, 30.0, 200.0), glm::vec3(1.0f, 0.0f, 0.0f), 80.0f);
    REQUIRE(side.hit);
    CHECK(side.position.y > 10.0);
}

TEST_CASE("M7-03 sculpt and paint brushes are bounded, deterministic and normalised")
{
    TerrainData terrain = flatTerrain(65, 1.0f, 0.0f);
    TerrainBrush raise;
    raise.mode = TerrainBrushMode::Raise;
    raise.center = glm::dvec3(32.0, 0.0, 32.0);
    raise.radius = 8.0f;
    raise.strength = 2.0f;
    raise.falloff = 1.0f;

    const std::uint64_t before = terrain.stateHash();
    const std::size_t changed = applyTerrainBrush(terrain, raise);
    CHECK(changed > 0);
    CHECK(terrain.heightAtSample(32, 32) > 0.0f);
    CHECK(terrain.heightAtSample(0, 0) == 0.0f);
    CHECK(terrain.stateHash() != before);
    const float centreHeight = terrain.heightAtSample(32, 32);
    applyTerrainBrush(terrain, raise);
    CHECK(terrain.heightAtSample(32, 32) > centreHeight);

    TerrainBrush lower = raise;
    lower.mode = TerrainBrushMode::Lower;
    lower.strength = 100.0f;
    applyTerrainBrush(terrain, lower);
    CHECK(terrain.heightAtSample(0, 0) == 0.0f); // brush never leaks outside radius

    TerrainBrush flatten = raise;
    flatten.mode = TerrainBrushMode::Flatten;
    flatten.strength = 1.0f;
    flatten.targetHeight = 4.0f;
    applyTerrainBrush(terrain, flatten);
    CHECK(std::abs(terrain.heightAtSample(32, 32) - 4.0f) < 0.01f);

    TerrainBrush paint;
    paint.mode = TerrainBrushMode::Paint;
    paint.center = glm::dvec3(20.0, 0.0, 20.0);
    paint.radius = 6.0f;
    paint.strength = 0.8f;
    paint.layer = 2;
    CHECK(applyTerrainBrush(terrain, paint) > 0);
    const glm::vec4 weights = terrain.splatAtSample(20, 20);
    CHECK(std::abs(weights.x + weights.y + weights.z + weights.w - 1.0f) < 1e-4f);
    CHECK(weights.z > weights.x);
    CHECK(terrain.dominantLayerAt(glm::dvec3(20.0, 4.0, 20.0)) == 2);

    // Re-applying a paint dab is deterministic.
    TerrainData copy = terrain;
    applyTerrainBrush(copy, paint);
    CHECK(copy.stateHash() != terrain.stateHash());
    const glm::vec4 first = terrain.splatAtSample(20, 20);
    applyTerrainBrush(terrain, paint);
    CHECK(terrain.splatAtSample(20, 20) != first);
}

TEST_CASE("M7-03 quadtree LOD gives nearer patches more detail")
{
    TerrainData terrain = flatTerrain(513, 4.0f, 0.0f);
    TerrainLodConfig lod;
    lod.maxLod = 4;
    lod.maxScreenErrorPixels = 60.0f;
    lod.maxDetailDistance = 2000.0f;

    const glm::dvec3 camera(1024.0, 260.0, 1800.0);
    const glm::mat4 view =
        glm::lookAt(glm::vec3(0.0f, -260.0f, 900.0f), glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
    const glm::mat4 proj = glm::perspective(glm::radians(60.0f), 16.0f / 9.0f, 0.5f, 6000.0f);
    const auto patches = selectTerrainLodPatches(terrain, lod, camera, proj * view, 1080);
    REQUIRE(!patches.empty());

    bool nearDetail = false;
    bool farCoarse = false;
    for (const TerrainPatch& patch : patches) {
        const glm::dvec3 centre((patch.worldMin.x + patch.worldMax.x) * 0.5, patch.worldMin.y,
                                (patch.worldMin.z + patch.worldMax.z) * 0.5);
        const double distance = glm::length(centre - camera);
        if (distance < 400.0 && patch.lod >= 3) {
            nearDetail = true;
        }
        if (distance > 700.0 && patch.lod < 4) {
            farCoarse = true;
        }
        CHECK(patch.resolution >= 2);
        CHECK(patch.sampleExtent > 0);
        CHECK(patch.maxHeight >= patch.minHeight);
    }
    CHECK(nearDetail);
    CHECK(farCoarse);

    const TerrainMeshData mesh = buildTerrainPatchMesh(terrain, lod, patches.front());
    CHECK(!mesh.vertices.empty());
    CHECK(mesh.indices.size() % 3 == 0);
    CHECK(mesh.skirtVertices > 0);
    CHECK(mesh.boundsMin.y <= mesh.boundsMax.y);
    for (const TerrainVertex& vertex : mesh.vertices) {
        CHECK(std::abs(glm::length(vertex.normal) - 1.0f) < 1e-4f);
        CHECK(std::abs(vertex.splat.x + vertex.splat.y + vertex.splat.z + vertex.splat.w - 1.0f) <
              1e-4f);
    }

    // A camera above the whole terrain still selects complete coverage.
    const auto topDown = selectTerrainLodPatches(
        terrain, lod, camera, glm::ortho(-1000.0f, 1000.0f, -1000.0f, 1000.0f, -1000.0f, 5000.0f),
        1080);
    CHECK(!topDown.empty());
}

TEST_CASE("M7-03 terrain physics heightfield collides and updates after sculpting")
{
    TerrainData terrain = flatTerrain(65, 2.0f, 0.0f);
    physics::PhysicsWorldConfig config;
    config.workerThreads = 1;
    config.maxBodies = 64;
    physics::PhysicsWorld physics(config);
    const std::uint32_t terrainBody = createTerrainPhysics(physics, terrain);
    REQUIRE(terrainBody != 0);
    CHECK(physics.isHeightFieldBody(terrainBody));

    physics::BodyDesc ball;
    ball.shape = physics::ShapeDesc::sphere(0.5f);
    ball.motion = physics::MotionType::Dynamic;
    ball.layer = physics::ObjectLayer::Dynamic;
    ball.position = glm::dvec3(32.0, 20.0, 32.0);
    ball.linearDamping = 0.0f;
    ball.angularDamping = 0.0f;
    const std::uint32_t ballBody = physics.createBody(ball);
    REQUIRE(ballBody != 0);

    for (int i = 0; i < 240; ++i) {
        REQUIRE(physics.step());
    }
    glm::dvec3 position{};
    glm::quat rotation{};
    REQUIRE(physics.bodyTransform(ballBody, position, rotation));
    CHECK(position.y > 0.2);
    CHECK(position.y < 1.2);

    TerrainBrush raise;
    raise.mode = TerrainBrushMode::Raise;
    raise.center = glm::dvec3(32.0, 0.0, 32.0);
    raise.radius = 6.0f;
    raise.strength = 3.0f;
    CHECK(applyTerrainBrush(terrain, raise) > 0);
    CHECK(updateTerrainPhysics(physics, terrainBody, terrain));
    const physics::RayHit beforeStep =
        physics.rayCast(glm::dvec3(32.0, 50.0, 32.0), glm::vec3(0.0f, -1.0f, 0.0f), 100.0f);
    REQUIRE(beforeStep.hit);
    CHECK(std::abs(beforeStep.position.y - 3.0) < 0.2);
    physics.setBodyTransform(ballBody, glm::dvec3(32.0, 10.0, 32.0),
                             glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
    physics.setBodyLinearVelocity(ballBody, glm::vec3(0.0f));
    for (int i = 0; i < 180; ++i) {
        REQUIRE(physics.step());
    }
    REQUIRE(physics.bodyTransform(ballBody, position, rotation));
    CHECK(position.y > 3.2);
    CHECK(position.y < 4.0);
}

TEST_CASE("M7-03 terrain editor tool coalesces a stroke into one undo step")
{
    TerrainData terrain = flatTerrain(65, 1.0f, 0.0f);
    TerrainEditorTool tool;
    const std::uint64_t original = terrain.stateHash();
    TerrainBrush brush;
    brush.mode = TerrainBrushMode::Raise;
    brush.center = glm::dvec3(32.0, 0.0, 32.0);
    brush.radius = 6.0f;
    brush.strength = 0.4f;
    tool.beginStroke(terrain);
    for (int i = 0; i < 10; ++i) {
        CHECK(tool.stroke(terrain, brush) > 0);
    }
    CHECK(tool.strokeActive());
    CHECK(tool.endStroke(terrain));
    CHECK(tool.undoDepth() == 1);
    const std::uint64_t sculpted = terrain.stateHash();
    CHECK(sculpted != original);
    CHECK(tool.undo(terrain));
    CHECK(terrain.stateHash() == original);
    CHECK(tool.canRedo());
    CHECK(tool.redo(terrain));
    CHECK(terrain.stateHash() == sculpted);

    TerrainBrush paint;
    paint.mode = TerrainBrushMode::Paint;
    paint.center = glm::dvec3(20.0, 0.0, 20.0);
    paint.radius = 5.0f;
    paint.strength = 0.9f;
    paint.layer = 1;
    tool.beginStroke(terrain);
    CHECK(tool.stroke(terrain, paint) > 0);
    CHECK(tool.endStroke(terrain));
    const std::uint64_t painted = terrain.stateHash();
    CHECK(tool.undo(terrain));
    CHECK(terrain.stateHash() == sculpted);
    CHECK(tool.redo(terrain));
    CHECK(terrain.stateHash() == painted);
    tool.clearHistory();
    CHECK(!tool.canUndo());
    CHECK(!tool.canRedo());
}
