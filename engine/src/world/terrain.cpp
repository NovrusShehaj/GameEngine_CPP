// engine/src/world/terrain.cpp
#include "world/terrain.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <utility>

namespace ge::world
{
namespace
{

std::uint64_t mixHash(std::uint64_t h, const void* data, std::size_t bytes)
{
    const auto* p = static_cast<const std::uint8_t*>(data);
    for (std::size_t i = 0; i < bytes; ++i) {
        h ^= p[i];
        h *= 1099511628211ull;
    }
    return h;
}

float smoothFalloff(float t)
{
    t = glm::clamp(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

std::uint32_t clampSample(std::uint32_t value, std::uint32_t maxValue)
{
    return std::min(value, maxValue);
}

bool aabbOutsideFrustum(const glm::vec3& bmin, const glm::vec3& bmax, const glm::mat4& viewProj)
{
    const glm::mat4 t = glm::transpose(viewProj);
    const glm::vec4 planes[6] = {t[3] + t[0], t[3] - t[0], t[3] + t[1],
                                 t[3] - t[1], t[3] + t[2], t[3] - t[2]};
    for (const glm::vec4& plane : planes) {
        const glm::vec3 positive(plane.x >= 0.0f ? bmax.x : bmin.x,
                                 plane.y >= 0.0f ? bmax.y : bmin.y,
                                 plane.z >= 0.0f ? bmax.z : bmin.z);
        if (plane.x * positive.x + plane.y * positive.y + plane.z * positive.z + plane.w < 0.0f) {
            return true;
        }
    }
    return false;
}

} // namespace

TerrainData::TerrainData(const TerrainConfig& config)
{
    configure(config);
}

void TerrainData::configure(const TerrainConfig& config)
{
    m_config = config;
    m_config.sampleCount = std::clamp<std::uint32_t>(m_config.sampleCount, 2u, 4097u);
    if (!(m_config.sampleSpacing > 0.01f)) {
        m_config.sampleSpacing = 1.0f;
    }
    if (!(m_config.maxHeight > m_config.minHeight)) {
        m_config.minHeight = -512.0f;
        m_config.maxHeight = 1024.0f;
    }
    m_config.splatLayers = 4;
    const std::size_t sampleCount = m_config.sampleCount;
    m_heights.assign(sampleCount * sampleCount, 0.0f);
    m_splat.assign(sampleCount * sampleCount, glm::vec4(1.0f, 0.0f, 0.0f, 0.0f));
    m_layers.resize(4);
    for (std::size_t i = 0; i < m_layers.size(); ++i) {
        if (m_layers[i].name.empty()) {
            m_layers[i].name = "layer" + std::to_string(i);
        }
    }
}

bool TerrainData::valid() const noexcept
{
    const std::size_t expected =
        static_cast<std::size_t>(m_config.sampleCount) * m_config.sampleCount;
    return m_config.sampleCount >= 2 && m_heights.size() == expected &&
           m_splat.size() == expected && m_layers.size() == 4;
}

float TerrainData::heightAtSample(std::uint32_t x, std::uint32_t z) const noexcept
{
    if (!valid()) {
        return 0.0f;
    }
    const std::uint32_t last = m_config.sampleCount - 1;
    return m_heights[indexOf(clampSample(x, last), clampSample(z, last))];
}

void TerrainData::setHeightAtSample(std::uint32_t x, std::uint32_t z, float height)
{
    if (!valid()) {
        return;
    }
    const std::uint32_t last = m_config.sampleCount - 1;
    if (x > last || z > last) {
        return;
    }
    m_heights[indexOf(x, z)] = glm::clamp(height, m_config.minHeight, m_config.maxHeight);
}

glm::vec3 TerrainData::normalAtSample(std::uint32_t x, std::uint32_t z) const noexcept
{
    const std::uint32_t last = m_config.sampleCount - 1;
    const std::uint32_t x0 = x > 0 ? x - 1 : 0;
    const std::uint32_t x1 = std::min(x + 1, last);
    const std::uint32_t z0 = z > 0 ? z - 1 : 0;
    const std::uint32_t z1 = std::min(z + 1, last);
    const float dx = (heightAtSample(x1, z) - heightAtSample(x0, z)) /
                     (static_cast<float>(x1 - x0) * m_config.sampleSpacing);
    const float dz = (heightAtSample(x, z1) - heightAtSample(x, z0)) /
                     (static_cast<float>(z1 - z0) * m_config.sampleSpacing);
    return glm::normalize(glm::vec3(-dx, 1.0f, -dz));
}

glm::dvec3 TerrainData::worldPositionAtSample(std::uint32_t x, std::uint32_t z) const noexcept
{
    const double spacing = static_cast<double>(m_config.sampleSpacing);
    return m_config.origin + glm::dvec3(static_cast<double>(x) * spacing,
                                        static_cast<double>(heightAtSample(x, z)),
                                        static_cast<double>(z) * spacing);
}

glm::vec2 TerrainData::uvForWorld(const glm::dvec3& world) const noexcept
{
    return glm::vec2(static_cast<float>(world.x - m_config.origin.x),
                     static_cast<float>(world.z - m_config.origin.z));
}

float TerrainData::heightAt(const glm::dvec3& world) const noexcept
{
    if (!valid()) {
        return 0.0f;
    }
    const double spacing = static_cast<double>(m_config.sampleSpacing);
    const float fx = static_cast<float>((world.x - m_config.origin.x) / spacing);
    const float fz = static_cast<float>((world.z - m_config.origin.z) / spacing);
    const float last = static_cast<float>(m_config.sampleCount - 1);
    const float cx = glm::clamp(fx, 0.0f, last);
    const float cz = glm::clamp(fz, 0.0f, last);
    const std::uint32_t x0 = static_cast<std::uint32_t>(std::floor(cx));
    const std::uint32_t z0 = static_cast<std::uint32_t>(std::floor(cz));
    const std::uint32_t x1 = std::min(x0 + 1, m_config.sampleCount - 1);
    const std::uint32_t z1 = std::min(z0 + 1, m_config.sampleCount - 1);
    const float tx = cx - static_cast<float>(x0);
    const float tz = cz - static_cast<float>(z0);
    const float h00 = heightAtSample(x0, z0);
    const float h10 = heightAtSample(x1, z0);
    const float h01 = heightAtSample(x0, z1);
    const float h11 = heightAtSample(x1, z1);
    return glm::mix(glm::mix(h00, h10, tx), glm::mix(h01, h11, tx), tz);
}

glm::vec3 TerrainData::normalAt(const glm::dvec3& world) const noexcept
{
    const float e = m_config.sampleSpacing;
    const float hL = heightAt(world - glm::dvec3(e, 0.0, 0.0));
    const float hR = heightAt(world + glm::dvec3(e, 0.0, 0.0));
    const float hD = heightAt(world - glm::dvec3(0.0, 0.0, e));
    const float hU = heightAt(world + glm::dvec3(0.0, 0.0, e));
    return glm::normalize(glm::vec3(-(hR - hL) / (2.0f * e), 1.0f, -(hU - hD) / (2.0f * e)));
}

const glm::vec4& TerrainData::splatAtSample(std::uint32_t x, std::uint32_t z) const noexcept
{
    static const glm::vec4 fallback(1.0f, 0.0f, 0.0f, 0.0f);
    if (!valid()) {
        return fallback;
    }
    const std::uint32_t last = m_config.sampleCount - 1;
    return m_splat[indexOf(clampSample(x, last), clampSample(z, last))];
}

glm::vec4 TerrainData::splatAt(const glm::dvec3& world) const noexcept
{
    if (!valid()) {
        return glm::vec4(1.0f, 0.0f, 0.0f, 0.0f);
    }
    const double spacing = static_cast<double>(m_config.sampleSpacing);
    const float fx = static_cast<float>((world.x - m_config.origin.x) / spacing);
    const float fz = static_cast<float>((world.z - m_config.origin.z) / spacing);
    const float last = static_cast<float>(m_config.sampleCount - 1);
    const float cx = glm::clamp(fx, 0.0f, last);
    const float cz = glm::clamp(fz, 0.0f, last);
    const std::uint32_t x0 = static_cast<std::uint32_t>(std::floor(cx));
    const std::uint32_t z0 = static_cast<std::uint32_t>(std::floor(cz));
    const std::uint32_t x1 = std::min(x0 + 1, m_config.sampleCount - 1);
    const std::uint32_t z1 = std::min(z0 + 1, m_config.sampleCount - 1);
    const float tx = cx - static_cast<float>(x0);
    const float tz = cz - static_cast<float>(z0);
    const glm::vec4 a = glm::mix(splatAtSample(x0, z0), splatAtSample(x1, z0), tx);
    const glm::vec4 b = glm::mix(splatAtSample(x0, z1), splatAtSample(x1, z1), tx);
    return glm::mix(a, b, tz);
}

void TerrainData::setSplatAtSample(std::uint32_t x, std::uint32_t z, const glm::vec4& weights)
{
    if (!valid()) {
        return;
    }
    const std::uint32_t last = m_config.sampleCount - 1;
    if (x > last || z > last) {
        return;
    }
    glm::vec4 w = glm::max(weights, glm::vec4(0.0f));
    const float sum = w.x + w.y + w.z + w.w;
    if (sum > 1e-6f) {
        w /= sum;
    } else {
        w = glm::vec4(1.0f, 0.0f, 0.0f, 0.0f);
    }
    m_splat[indexOf(x, z)] = w;
}

std::uint8_t TerrainData::dominantLayerAt(const glm::dvec3& world) const noexcept
{
    const glm::vec4 w = splatAt(world);
    std::uint8_t best = 0;
    float bestWeight = w.x;
    if (w.y > bestWeight) {
        best = 1;
        bestWeight = w.y;
    }
    if (w.z > bestWeight) {
        best = 2;
        bestWeight = w.z;
    }
    if (w.w > bestWeight) {
        best = 3;
    }
    return best;
}

TerrainRayHit TerrainData::raycast(const glm::dvec3& origin, const glm::vec3& direction,
                                   float maxDistance) const
{
    TerrainRayHit hit;
    if (!valid() || maxDistance <= 0.0f) {
        return hit;
    }
    const float dirLength = glm::length(direction);
    if (dirLength < 1e-6f) {
        return hit;
    }
    const glm::dvec3 dir = glm::dvec3(direction / dirLength);

    const auto sample = [&](double t) {
        const glm::dvec3 p = origin + dir * t;
        return p.y - static_cast<double>(heightAt(p));
    };

    const double step = std::max(0.25, static_cast<double>(m_config.sampleSpacing) * 0.5);
    double previousT = 0.0;
    double previousDelta = sample(0.0);
    if (previousDelta <= 0.0) {
        hit.hit = true;
        hit.distance = 0.0f;
        hit.position = origin;
        hit.normal = normalAt(origin);
        return hit;
    }

    // An integer step count rather than an accumulating float counter. As
    // before, a NaN distance runs no steps and an infinite one runs until a hit.
    const double stepCount = std::floor(static_cast<double>(maxDistance) / step);
    const std::int64_t steps = !(stepCount >= 1.0)   ? 0
                               : stepCount >= 9.0e18 ? std::numeric_limits<std::int64_t>::max()
                                                     : static_cast<std::int64_t>(stepCount);
    for (std::int64_t k = 1; k <= steps; ++k) {
        const double t = step * static_cast<double>(k);
        const double delta = sample(t);
        if (delta <= 0.0) {
            double lo = previousT;
            double hi = t;
            for (int i = 0; i < 24; ++i) {
                const double mid = (lo + hi) * 0.5;
                if (sample(mid) > 0.0) {
                    lo = mid;
                } else {
                    hi = mid;
                }
            }
            const glm::dvec3 p = origin + dir * hi;
            hit.hit = true;
            hit.distance = static_cast<float>(hi);
            hit.position = p;
            hit.normal = normalAt(p);
            const double spacing = static_cast<double>(m_config.sampleSpacing);
            const double sx = (p.x - m_config.origin.x) / spacing;
            const double sz = (p.z - m_config.origin.z) / spacing;
            hit.sampleX = static_cast<std::uint32_t>(
                glm::clamp(sx, 0.0, static_cast<double>(m_config.sampleCount - 1)));
            hit.sampleZ = static_cast<std::uint32_t>(
                glm::clamp(sz, 0.0, static_cast<double>(m_config.sampleCount - 1)));
            return hit;
        }
        previousT = t;
        previousDelta = delta;
    }
    (void)previousDelta;
    return hit;
}

std::uint64_t TerrainData::stateHash() const
{
    std::uint64_t h = 1469598103934665603ull;
    h = mixHash(h, m_heights.data(), m_heights.size() * sizeof(float));
    h = mixHash(h, m_splat.data(), m_splat.size() * sizeof(glm::vec4));
    h = mixHash(h, &m_config.sampleCount, sizeof(m_config.sampleCount));
    h = mixHash(h, &m_config.sampleSpacing, sizeof(m_config.sampleSpacing));
    h = mixHash(h, &m_config.origin, sizeof(m_config.origin));
    for (const TerrainSplatLayer& layer : m_layers) {
        h = mixHash(h, layer.name.data(), layer.name.size());
        h = mixHash(h, &layer.albedo, sizeof(layer.albedo));
        h = mixHash(h, &layer.normal, sizeof(layer.normal));
        h = mixHash(h, &layer.roughness, sizeof(layer.roughness));
        h = mixHash(h, &layer.tiling, sizeof(layer.tiling));
    }
    return h;
}

std::size_t applyTerrainBrush(TerrainData& terrain, const TerrainBrush& brush)
{
    if (!terrain.valid() || brush.radius <= 0.0f) {
        return 0;
    }
    const TerrainConfig& config = terrain.config();
    const float spacing = config.sampleSpacing;
    const float radius = brush.radius;
    const double spacingD = static_cast<double>(spacing);
    const double cx = (brush.center.x - config.origin.x) / spacingD;
    const double cz = (brush.center.z - config.origin.z) / spacingD;
    const double rSamples = static_cast<double>(radius) / spacingD;
    const std::uint32_t last = config.sampleCount - 1;
    const auto minX = static_cast<std::uint32_t>(
        glm::clamp(std::floor(cx - rSamples), 0.0, static_cast<double>(last)));
    const auto maxX = static_cast<std::uint32_t>(
        glm::clamp(std::ceil(cx + rSamples), 0.0, static_cast<double>(last)));
    const auto minZ = static_cast<std::uint32_t>(
        glm::clamp(std::floor(cz - rSamples), 0.0, static_cast<double>(last)));
    const auto maxZ = static_cast<std::uint32_t>(
        glm::clamp(std::ceil(cz + rSamples), 0.0, static_cast<double>(last)));

    // Smoothing reads a snapshot so a dab does not depend on traversal order.
    const std::vector<float> before = terrain.heightStorage();
    std::size_t changed = 0;

    for (std::uint32_t z = minZ; z <= maxZ; ++z) {
        for (std::uint32_t x = minX; x <= maxX; ++x) {
            const double dx = static_cast<double>(x) - cx;
            const double dz = static_cast<double>(z) - cz;
            const double distance = std::sqrt(dx * dx + dz * dz) * spacingD;
            if (distance > static_cast<double>(radius)) {
                continue;
            }
            float weight = 1.0f;
            if (brush.falloff > 0.0f) {
                const float t = 1.0f - static_cast<float>(distance / static_cast<double>(radius));
                weight = smoothFalloff(t) * brush.falloff + (1.0f - brush.falloff) * t;
            }

            if (brush.mode == TerrainBrushMode::Paint) {
                glm::vec4 w = terrain.splatAtSample(x, z);
                const std::uint32_t layer = std::min<std::uint32_t>(brush.layer, 3);
                w[static_cast<glm::length_t>(layer)] += brush.strength * weight;
                // Pull the untouched channels down so the result normalises to
                // a clean blend instead of saturating at 1.
                for (std::uint32_t i = 0; i < 4; ++i) {
                    if (i != layer) {
                        w[static_cast<glm::length_t>(i)] =
                            std::max(0.0f, w[static_cast<glm::length_t>(i)] -
                                               brush.strength * weight * 0.5f);
                    }
                }
                terrain.setSplatAtSample(x, z, w);
                ++changed;
                continue;
            }

            float height = terrain.heightAtSample(x, z);
            float next = height;
            switch (brush.mode) {
            case TerrainBrushMode::Raise:
                next = height + brush.strength * weight;
                break;
            case TerrainBrushMode::Lower:
                next = height - brush.strength * weight;
                break;
            case TerrainBrushMode::Smooth: {
                float sum = 0.0f;
                float count = 0.0f;
                for (int oz = -1; oz <= 1; ++oz) {
                    for (int ox = -1; ox <= 1; ++ox) {
                        const int sx = static_cast<int>(x) + ox;
                        const int sz = static_cast<int>(z) + oz;
                        if (sx >= 0 && sz >= 0 && sx <= static_cast<int>(last) &&
                            sz <= static_cast<int>(last)) {
                            sum += before[static_cast<std::size_t>(sz) * config.sampleCount +
                                          static_cast<std::size_t>(sx)];
                            count += 1.0f;
                        }
                    }
                }
                const float average = count > 0.0f ? sum / count : height;
                next = glm::mix(height, average, glm::clamp(brush.strength * weight, 0.0f, 1.0f));
                break;
            }
            case TerrainBrushMode::Flatten:
                next = glm::mix(height, brush.targetHeight,
                                glm::clamp(brush.strength * weight, 0.0f, 1.0f));
                break;
            case TerrainBrushMode::Paint:
                break;
            }
            next = glm::clamp(next, config.minHeight, config.maxHeight);
            if (std::abs(next - height) > 1e-6f) {
                terrain.setHeightAtSample(x, z, next);
                ++changed;
            }
        }
    }
    return changed;
}

std::vector<TerrainPatch> selectTerrainLodPatches(const TerrainData& terrain,
                                                  const TerrainLodConfig& config,
                                                  const glm::dvec3& cameraPosition,
                                                  const glm::mat4& viewProj,
                                                  std::uint32_t viewportHeight)
{
    std::vector<TerrainPatch> leaves;
    if (!terrain.valid()) {
        return leaves;
    }
    const TerrainConfig& terrainConfig = terrain.config();
    const std::uint32_t lastSample = terrainConfig.sampleCount - 1;
    const std::uint32_t maxLod = std::clamp<std::uint32_t>(config.maxLod, 1u, 12u);
    const std::uint32_t rootExtent = lastSample; // sample-space width
    if (rootExtent == 0) {
        return leaves;
    }
    const float projScale = std::abs(viewProj[1][1]) > 1e-6f ? std::abs(viewProj[1][1]) : 1.0f;
    const float viewport = static_cast<float>(std::max(viewportHeight, 1u));

    struct Node {
        std::uint32_t sampleX;
        std::uint32_t sampleZ;
        std::uint32_t extent;
        std::uint32_t level;
    };
    std::vector<Node> stack{{0, 0, rootExtent, 0}};
    while (!stack.empty()) {
        const Node node = stack.back();
        stack.pop_back();
        const std::uint32_t step = std::max<std::uint32_t>(
            1u, 1u << std::max<std::uint32_t>(0u, maxLod - std::min(node.level, maxLod)));
        const float worldSize = static_cast<float>(node.extent) * terrainConfig.sampleSpacing;
        const float cellSize = static_cast<float>(step) * terrainConfig.sampleSpacing;
        const glm::dvec3 center = terrain.worldPositionAtSample(node.sampleX + node.extent / 2,
                                                                node.sampleZ + node.extent / 2);
        const float distance = std::max(
            1.0f, static_cast<float>(glm::length(center - cameraPosition)) - worldSize * 0.5f);
        const float screenError = cellSize * projScale * viewport / (2.0f * distance);

        bool subdivide = false;
        if (node.level < maxLod && node.extent > 1) {
            subdivide =
                screenError > config.maxScreenErrorPixels && distance < config.maxDetailDistance;
        }
        if (subdivide) {
            const std::uint32_t half = node.extent / 2;
            // Push in reverse so the recursion order is x-major when popped.
            stack.push_back({node.sampleX + half, node.sampleZ + half, half, node.level + 1});
            stack.push_back({node.sampleX, node.sampleZ + half, half, node.level + 1});
            stack.push_back({node.sampleX + half, node.sampleZ, half, node.level + 1});
            stack.push_back({node.sampleX, node.sampleZ, half, node.level + 1});
            continue;
        }

        TerrainPatch patch;
        patch.sampleX = node.sampleX;
        patch.sampleZ = node.sampleZ;
        patch.sampleExtent = node.extent;
        patch.lod = node.level;
        patch.resolution = node.extent / step + 1;

        float minH = std::numeric_limits<float>::max();
        float maxH = std::numeric_limits<float>::lowest();
        for (std::uint32_t z = node.sampleZ; z <= node.sampleZ + node.extent; z += step) {
            for (std::uint32_t x = node.sampleX; x <= node.sampleX + node.extent; x += step) {
                minH = std::min(minH, terrain.heightAtSample(x, z));
                maxH = std::max(maxH, terrain.heightAtSample(x, z));
            }
        }
        patch.minHeight = minH;
        patch.maxHeight = maxH;
        const glm::dvec3 worldMin =
            terrainConfig.origin + glm::dvec3(static_cast<double>(node.sampleX) *
                                                  static_cast<double>(terrainConfig.sampleSpacing),
                                              minH,
                                              static_cast<double>(node.sampleZ) *
                                                  static_cast<double>(terrainConfig.sampleSpacing));
        const glm::dvec3 worldMax =
            terrainConfig.origin + glm::dvec3(static_cast<double>(node.sampleX + node.extent) *
                                                  static_cast<double>(terrainConfig.sampleSpacing),
                                              maxH,
                                              static_cast<double>(node.sampleZ + node.extent) *
                                                  static_cast<double>(terrainConfig.sampleSpacing));
        patch.worldMin = worldMin;
        patch.worldMax = worldMax;

        const glm::vec3 relMin(static_cast<float>(worldMin.x - cameraPosition.x),
                               static_cast<float>(worldMin.y - cameraPosition.y),
                               static_cast<float>(worldMin.z - cameraPosition.z));
        const glm::vec3 relMax(static_cast<float>(worldMax.x - cameraPosition.x),
                               static_cast<float>(worldMax.y - cameraPosition.y),
                               static_cast<float>(worldMax.z - cameraPosition.z));
        if (aabbOutsideFrustum(relMin, relMax, viewProj)) {
            continue;
        }
        leaves.push_back(patch);
    }

    std::sort(leaves.begin(), leaves.end(), [](const TerrainPatch& a, const TerrainPatch& b) {
        if (a.sampleZ != b.sampleZ) {
            return a.sampleZ < b.sampleZ;
        }
        return a.sampleX < b.sampleX;
    });
    return leaves;
}

TerrainMeshData buildTerrainPatchMesh(const TerrainData& terrain, const TerrainLodConfig& config,
                                      const TerrainPatch& patch)
{
    TerrainMeshData mesh;
    mesh.patch = patch;
    if (!terrain.valid() || patch.resolution < 2 || patch.sampleExtent == 0) {
        return mesh;
    }
    const TerrainConfig& terrainConfig = terrain.config();
    const std::uint32_t step =
        std::max<std::uint32_t>(1, patch.sampleExtent / (patch.resolution - 1));
    const std::uint32_t resolution = patch.sampleExtent / step + 1;
    const std::uint32_t width = resolution;

    glm::vec3 bmin(std::numeric_limits<float>::max());
    glm::vec3 bmax(std::numeric_limits<float>::lowest());
    mesh.vertices.reserve(static_cast<std::size_t>(resolution) * resolution);
    for (std::uint32_t z = 0; z < resolution; ++z) {
        for (std::uint32_t x = 0; x < resolution; ++x) {
            const std::uint32_t sx = patch.sampleX + x * step;
            const std::uint32_t sz = patch.sampleZ + z * step;
            const float height = terrain.heightAtSample(sx, sz);
            TerrainVertex vertex;
            // Terrain-local float position: the renderer subtracts the camera
            // origin in double precision before upload.
            // Terrain-local: the origin is a double-precision world offset and
            // is supplied to the shader as a camera-relative uniform.
            vertex.position =
                glm::vec3(static_cast<float>(sx) * terrainConfig.sampleSpacing, height,
                          static_cast<float>(sz) * terrainConfig.sampleSpacing);
            vertex.normal = terrain.normalAtSample(sx, sz);
            vertex.uv = glm::vec2(static_cast<float>(sx) * terrainConfig.sampleSpacing,
                                  static_cast<float>(sz) * terrainConfig.sampleSpacing);
            vertex.splat = terrain.splatAtSample(sx, sz);
            mesh.vertices.push_back(vertex);
            bmin = glm::min(bmin, vertex.position);
            bmax = glm::max(bmax, vertex.position);
        }
    }

    const std::uint32_t baseIndexCount =
        static_cast<std::uint32_t>((resolution - 1) * (resolution - 1) * 6);
    mesh.indices.reserve(baseIndexCount + static_cast<std::size_t>(resolution) * 24);
    for (std::uint32_t z = 0; z < resolution - 1; ++z) {
        for (std::uint32_t x = 0; x < resolution - 1; ++x) {
            const std::uint32_t i0 = z * width + x;
            const std::uint32_t i1 = i0 + 1;
            const std::uint32_t i2 = i0 + width;
            const std::uint32_t i3 = i2 + 1;
            mesh.indices.push_back(i0);
            mesh.indices.push_back(i2);
            mesh.indices.push_back(i1);
            mesh.indices.push_back(i1);
            mesh.indices.push_back(i2);
            mesh.indices.push_back(i3);
        }
    }

    // Skirts: duplicate each edge lowered by a deterministic depth. Adjacent
    // LOD patches in different levels meet over this vertical strip instead of
    // leaving a pinhole.
    const float heightRange = std::max(0.0f, patch.maxHeight - patch.minHeight);
    const float skirtDepth =
        std::max(config.minSkirtDepth, heightRange * std::max(0.0f, config.skirtScale));
    const auto addSkirt = [&](std::uint32_t edgeStart, std::uint32_t edgeStep,
                              std::uint32_t edgeCount) {
        const std::uint32_t skirtStart = static_cast<std::uint32_t>(mesh.vertices.size());
        for (std::uint32_t i = 0; i < edgeCount; ++i) {
            TerrainVertex v = mesh.vertices[edgeStart + i * edgeStep];
            v.position.y -= skirtDepth;
            v.normal = glm::vec3(0.0f, -1.0f, 0.0f);
            mesh.vertices.push_back(v);
            bmin = glm::min(bmin, v.position);
            bmax = glm::max(bmax, v.position);
        }
        for (std::uint32_t i = 0; i + 1 < edgeCount; ++i) {
            const std::uint32_t a = edgeStart + i * edgeStep;
            const std::uint32_t b = a + edgeStep;
            const std::uint32_t c = skirtStart + i;
            const std::uint32_t d = c + 1;
            mesh.indices.push_back(a);
            mesh.indices.push_back(c);
            mesh.indices.push_back(b);
            mesh.indices.push_back(b);
            mesh.indices.push_back(c);
            mesh.indices.push_back(d);
        }
        mesh.skirtVertices += edgeCount;
    };
    addSkirt(0, 1, resolution);                        // top edge
    addSkirt((resolution - 1) * width, 1, resolution); // bottom edge
    addSkirt(0, width, resolution);                    // left edge
    addSkirt(resolution - 1, width, resolution);       // right edge

    mesh.boundsMin = bmin;
    mesh.boundsMax = bmax;
    return mesh;
}

std::vector<float> terrainCollisionHeights(const TerrainData& terrain)
{
    return terrain.heightStorage();
}

std::uint32_t createTerrainPhysics(const physics::PhysicsWorld& physics, const TerrainData& terrain,
                                   physics::ObjectLayer layer)
{
    if (!terrain.valid()) {
        return 0;
    }
    // PhysicsWorld::createHeightFieldBody is non-const because it mutates the
    // world; the const reference here is a deliberate API guard. Callers pass a
    // world they own, and the const_cast is local to this adapter.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    auto& mutablePhysics = const_cast<physics::PhysicsWorld&>(physics);
    return mutablePhysics.createHeightFieldBody(
        terrain.config().origin, terrainCollisionHeights(terrain), terrain.sampleCount(),
        terrain.sampleSpacing(), Entity{}, layer);
}

bool updateTerrainPhysics(const physics::PhysicsWorld& physics, std::uint32_t bodyId,
                          const TerrainData& terrain)
{
    if (!terrain.valid()) {
        return false;
    }
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    auto& mutablePhysics = const_cast<physics::PhysicsWorld&>(physics);
    return mutablePhysics.updateHeightFieldBody(bodyId, terrainCollisionHeights(terrain));
}

} // namespace ge::world
