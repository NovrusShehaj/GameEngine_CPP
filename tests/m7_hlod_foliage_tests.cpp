// tests/m7_hlod_foliage_tests.cpp
// M7-04 HLOD proxies, impostors and foliage culling.
#include "testing_framework.h"
#include "world/foliage.h"
#include "world/hlod.h"

#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <vector>

using namespace ge::world;

namespace
{

HlodSourceMesh makeBox(const glm::vec3& center, const glm::vec3& halfExtents,
                       const glm::vec4& color)
{
    HlodSourceMesh mesh;
    mesh.name = "box";
    const glm::vec3 h = halfExtents;
    mesh.positions = {
        center + glm::vec3(-h.x, -h.y, -h.z), center + glm::vec3(h.x, -h.y, -h.z),
        center + glm::vec3(h.x, h.y, -h.z),   center + glm::vec3(-h.x, h.y, -h.z),
        center + glm::vec3(-h.x, -h.y, h.z),  center + glm::vec3(h.x, -h.y, h.z),
        center + glm::vec3(h.x, h.y, h.z),    center + glm::vec3(-h.x, h.y, h.z),
    };
    mesh.normals.resize(mesh.positions.size(), glm::vec3(0.0f, 1.0f, 0.0f));
    mesh.uvs.resize(mesh.positions.size(), glm::vec2(0.0f));
    mesh.colors.resize(mesh.positions.size(), color);
    mesh.indices = {0, 1, 2, 0, 2, 3, 4, 6, 5, 4, 7, 6, 0, 4, 5, 0, 5, 1,
                    3, 2, 6, 3, 6, 7, 0, 3, 7, 0, 7, 4, 1, 5, 6, 1, 6, 2};
    return mesh;
}

} // namespace

TEST_CASE("M7-04 HLOD merges a cluster and simplifies a deterministic LOD chain")
{
    HlodConfig config;
    config.levelCount = 4;
    config.mergeCellSize = 1.0f;
    config.targetTriangles = 4;
    config.impostorResolution = 32;
    config.impostorDirections = 8;

    const std::vector<HlodSourceMesh> meshes = {
        makeBox(glm::vec3(-4.0f, 1.0f, 0.0f), glm::vec3(2.0f), glm::vec4(0.8f, 0.5f, 0.2f, 1.0f)),
        makeBox(glm::vec3(4.0f, 2.0f, 0.0f), glm::vec3(3.0f), glm::vec4(0.2f, 0.7f, 0.4f, 1.0f)),
    };
    const HlodCluster cluster = HlodBuilder::buildCluster(CellCoord{1, 2}, meshes, config);
    CHECK(cluster.origin == (CellCoord{1, 2}));
    CHECK(cluster.sourceVertexCount == 16);
    CHECK(cluster.sourceTriangleCount == 24);
    CHECK(cluster.localBoundsMin.x < -4.0f);
    CHECK(cluster.localBoundsMax.x > 4.0f);
    REQUIRE(!cluster.levels.empty());
    CHECK(cluster.levels[0].triangleCount() == 24);
    CHECK(cluster.levels.size() >= 2);
    for (std::size_t i = 1; i < cluster.levels.size(); ++i) {
        CHECK(cluster.levels[i].triangleCount() <= cluster.levels[i - 1].triangleCount());
        CHECK(!cluster.levels[i].vertices.empty());
    }

    REQUIRE(!cluster.impostors.empty());
    CHECK(cluster.impostors.size() == 8);
    bool nonEmpty = false;
    for (const HlodImpostor& impostor : cluster.impostors) {
        CHECK(impostor.resolution == 32);
        CHECK(impostor.rgba.size() == std::size_t{32} * 32 * 4);
        CHECK(impostor.widthMeters > 0.0f);
        for (std::size_t i = 3; i < impostor.rgba.size(); i += 4) {
            if (impostor.rgba[i] > 0) {
                nonEmpty = true;
                break;
            }
        }
    }
    CHECK(nonEmpty);
    CHECK(cluster.impostorForDirection(glm::vec3(1.0f, 0.0f, 0.0f)) != nullptr);

    // Deterministic offline output.
    const HlodCluster again = HlodBuilder::buildCluster(CellCoord{1, 2}, meshes, config);
    const std::vector<std::uint8_t> bytesA = serializeHlod({cluster});
    const std::vector<std::uint8_t> bytesB = serializeHlod({again});
    CHECK(bytesA == bytesB);

    std::vector<HlodCluster> roundTrip;
    std::string error;
    REQUIRE(deserializeHlod(bytesA, roundTrip, &error));
    REQUIRE(roundTrip.size() == 1);
    CHECK(roundTrip[0].origin == cluster.origin);
    CHECK(roundTrip[0].levels.size() == cluster.levels.size());
    CHECK(roundTrip[0].levels[0].indices == cluster.levels[0].indices);
    CHECK(roundTrip[0].impostors.size() == cluster.impostors.size());
    CHECK(roundTrip[0].impostors[0].rgba == cluster.impostors[0].rgba);

    std::vector<std::uint8_t> corrupt = bytesA;
    corrupt[0] ^= 0xFFu;
    std::vector<HlodCluster> invalid;
    CHECK(!deserializeHlod(corrupt, invalid, &error));
    CHECK(!error.empty());
}

TEST_CASE("M7-04 HLOD representation selection follows distance")
{
    HlodConfig config;
    config.targetTriangles = 4;
    config.proxyDistanceMeters = 200.0f;
    config.impostorDistanceMeters = 1000.0f;
    config.cullDistanceMeters = 2000.0f;
    config.cellSizeMeters = 256.0f;
    const std::vector<HlodSourceMesh> meshes = {
        makeBox(glm::vec3(0.0f), glm::vec3(1.0f), glm::vec4(1.0f))};
    const HlodCluster cluster = HlodBuilder::buildCluster(CellCoord{0, 0}, meshes, config);
    REQUIRE(!cluster.levels.empty());
    CHECK(cluster.selectRepresentation(10.0f) == 0);
    CHECK(cluster.selectRepresentation(500.0f) == 1);
    CHECK(cluster.selectRepresentation(1500.0f) == static_cast<int>(cluster.levels.size()));
    CHECK(cluster.selectRepresentation(3000.0f) == -1);
    CHECK(selectHlodRepresentation(cluster, glm::dvec3(10.0, 0.0, 0.0)) == 0);
    CHECK(selectHlodRepresentation(cluster, glm::dvec3(5000.0, 0.0, 0.0)) == -1);
}

TEST_CASE("M7-04 foliage culls by frustum and distance and chooses LODs")
{
    FoliageSystem foliage;
    FoliageSpecies species;
    species.name = "tree";
    species.lodDistances = glm::vec4(20.0f, 60.0f, 120.0f, 400.0f);
    species.cullDistance = 500.0f;
    species.meshLodCount = 4;
    species.boundingRadius = 2.0f;
    foliage.addSpecies(species);

    FoliageCell front;
    front.coord = CellCoord{0, 0};
    for (int i = 0; i < 60; ++i) {
        FoliageInstance instance;
        const int row = i / 10; // rows of ten
        instance.position = glm::dvec3(static_cast<double>(i % 10) - 5.0, 0.0,
                                       -10.0 - static_cast<double>(row) * 8.0);
        instance.scale = 1.0f;
        instance.species = 0;
        front.instances.push_back(instance);
    }
    FoliageCell behind;
    behind.coord = CellCoord{1, 0};
    for (int i = 0; i < 40; ++i) {
        FoliageInstance instance;
        const int row = i / 10; // rows of ten
        instance.position = glm::dvec3(static_cast<double>(i % 10) - 5.0, 0.0,
                                       50.0 + static_cast<double>(row) * 8.0);
        instance.species = 0;
        behind.instances.push_back(instance);
    }
    foliage.addCell(front);
    foliage.addCell(behind);

    const glm::mat4 proj = glm::perspective(glm::radians(60.0f), 16.0f / 9.0f, 0.1f, 600.0f);
    const glm::mat4 view =
        glm::lookAt(glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, -1.0f), glm::vec3(0.0f, 1.0f, 0.0f));
    foliage.update(glm::dvec3(0.0), proj * view);

    CHECK(foliage.stats().residentCells == 2);
    CHECK(foliage.stats().residentInstances == 100);
    CHECK(foliage.stats().drawnInstances > 0);
    CHECK(foliage.stats().drawnInstances <= 60);
    CHECK(foliage.stats().culledByFrustum >= 40);
    CHECK(foliage.visibleInstances().size() == foliage.stats().drawnInstances);
    CHECK(!foliage.batches().empty());
    for (const FoliageSystem::Batch& batch : foliage.batches()) {
        CHECK(batch.instanceCount > 0);
        CHECK(batch.firstInstance + batch.instanceCount <= foliage.visibleInstances().size());
    }

    bool sawLod0 = false;
    bool sawLodGt0 = false;
    for (const FoliageDrawInstance& draw : foliage.visibleInstances()) {
        sawLod0 = sawLod0 || draw.lod == 0;
        sawLodGt0 = sawLodGt0 || draw.lod > 0;
        CHECK(draw.distanceMeters >= 0.0f);
        CHECK(draw.worldRadius > 0.0f);
    }
    CHECK(sawLod0);
    CHECK(sawLodGt0);

    const std::uint64_t hash = foliage.stateHash();
    foliage.addCell(front);
    CHECK(foliage.stateHash() == hash);
    foliage.removeCell(CellCoord{1, 0});
    CHECK(foliage.cellCount() == 1);
    CHECK(foliage.stateHash() != hash);

    foliage.update(glm::dvec3(0.0), proj * view);
    CHECK(foliage.stats().residentInstances == 60);
}

TEST_CASE("M7-04 foliage caps visible instances with a deterministic result")
{
    FoliageConfig config;
    config.maxVisibleInstances = 10;
    FoliageSystem foliage(config);
    FoliageSpecies species;
    species.cullDistance = 1000.0f;
    species.boundingRadius = 1.0f;
    foliage.addSpecies(species);
    FoliageCell cell;
    for (int i = 0; i < 50; ++i) {
        FoliageInstance instance;
        instance.position = glm::dvec3(static_cast<double>(i % 5), 0.0, -20.0);
        cell.instances.push_back(instance);
    }
    foliage.addCell(cell);
    const glm::mat4 proj = glm::perspective(glm::radians(60.0f), 16.0f / 9.0f, 0.1f, 1000.0f);
    foliage.update(glm::dvec3(0.0), proj);
    CHECK(foliage.visibleInstances().size() == 10);
    CHECK(foliage.batches().size() == 1);
    CHECK(foliage.batches()[0].instanceCount == 10);
}
