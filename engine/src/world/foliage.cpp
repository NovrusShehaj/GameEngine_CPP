// engine/src/world/foliage.cpp
#include "world/foliage.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <glm/gtc/matrix_transform.hpp>

namespace ge::world
{
namespace
{

struct Frustum {
    std::array<glm::vec4, 6> planes{};

    static Frustum fromViewProj(const glm::mat4& viewProj)
    {
        Frustum f;
        const glm::mat4 t = glm::transpose(viewProj);
        const glm::vec4 raw[6] = {t[3] + t[0], t[3] - t[0], t[3] + t[1],
                                  t[3] - t[1], t[3] + t[2], t[3] - t[2]};
        for (std::size_t i = 0; i < 6; ++i) {
            const float length = glm::length(glm::vec3(raw[i]));
            f.planes[i] = length > 1.0e-8f ? raw[i] / length : raw[i];
        }
        return f;
    }

    bool sphereVisible(const glm::vec3& center, float radius) const
    {
        for (const glm::vec4& plane : planes) {
            if (glm::dot(glm::vec3(plane), center) + plane.w < -radius) {
                return false;
            }
        }
        return true;
    }
};

std::uint64_t hashBytes(std::uint64_t h, const void* data, std::size_t bytes)
{
    const auto* p = static_cast<const std::uint8_t*>(data);
    for (std::size_t i = 0; i < bytes; ++i) {
        h ^= p[i];
        h *= 1099511628211ull;
    }
    return h;
}

} // namespace

FoliageSystem::FoliageSystem(FoliageConfig config) : m_config(std::move(config)) {}

void FoliageSystem::addSpecies(FoliageSpecies species)
{
    m_species.push_back(std::move(species));
}

const FoliageCell* FoliageSystem::findCell(const CellCoord& coord) const
{
    const auto it = m_cells.find(coord);
    return it != m_cells.end() ? &it->second : nullptr;
}

void FoliageSystem::addCell(FoliageCell cell)
{
    if (cell.instances.size() > m_config.maxInstancesPerCell) {
        cell.instances.resize(m_config.maxInstancesPerCell);
    }
    for (FoliageInstance& instance : cell.instances) {
        if (instance.species >= m_species.size() && !m_species.empty()) {
            instance.species = 0;
        }
    }
    m_cells[cell.coord] = std::move(cell);
}

void FoliageSystem::removeCell(const CellCoord& coord)
{
    m_cells.erase(coord);
}

bool FoliageSystem::hasCell(const CellCoord& coord) const
{
    return m_cells.find(coord) != m_cells.end();
}

void FoliageSystem::update(const glm::dvec3& cameraPosition,
                           const glm::mat4& cameraRelativeViewProj)
{
    m_visible.clear();
    m_batches.clear();
    m_stats = {};
    m_stats.residentCells = static_cast<std::uint32_t>(m_cells.size());
    for (const auto& [coord, cell] : m_cells) {
        (void)coord;
        m_stats.residentInstances += static_cast<std::uint32_t>(cell.instances.size());
    }
    if (m_species.empty() || m_cells.empty()) {
        return;
    }

    const Frustum frustum = Frustum::fromViewProj(cameraRelativeViewProj);
    m_visible.reserve(
        std::min<std::size_t>(m_stats.residentInstances, m_config.maxVisibleInstances));
    std::uint32_t instanceIndex = 0;
    bool hitCap = false;
    for (const auto& [coord, cell] : m_cells) {
        (void)coord;
        for (const FoliageInstance& instance : cell.instances) {
            const std::uint32_t speciesIndex = std::min<std::uint32_t>(
                instance.species, static_cast<std::uint32_t>(m_species.size() - 1));
            const FoliageSpecies& species = m_species[speciesIndex];
            const float scale = std::max(instance.scale, 0.01f);
            const glm::dvec3 relative = instance.position - cameraPosition;
            const float distance = static_cast<float>(glm::length(relative));
            if (distance > species.cullDistance) {
                ++m_stats.culledByDistance;
                ++instanceIndex;
                continue;
            }
            const float radius = std::max(0.01f, species.boundingRadius * scale);
            const glm::vec3 center(static_cast<float>(relative.x), static_cast<float>(relative.y),
                                   static_cast<float>(relative.z));
            if (!frustum.sphereVisible(center, radius)) {
                ++m_stats.culledByFrustum;
                ++instanceIndex;
                continue;
            }
            if (m_visible.size() >= m_config.maxVisibleInstances) {
                hitCap = true;
                break;
            }

            const float lodDistance = distance + m_config.lodBias;
            std::uint32_t lod = 0;
            const std::uint32_t lodCount = std::max<std::uint32_t>(species.meshLodCount, 1u);
            for (std::uint32_t candidate = 0; candidate + 1 < lodCount; ++candidate) {
                const float threshold = species.lodDistances[static_cast<glm::length_t>(candidate)];
                if (threshold <= 0.0f || lodDistance <= threshold) {
                    lod = candidate;
                    break;
                }
                lod = candidate + 1;
            }

            glm::mat4 model = glm::translate(glm::mat4(1.0f), center);
            model = glm::rotate(model, instance.yawRadians, glm::vec3(0.0f, 1.0f, 0.0f));
            model = glm::scale(model, glm::vec3(scale));
            FoliageDrawInstance draw;
            draw.cameraRelativeModel = model;
            draw.cameraRelativeCenter = center;
            draw.worldRadius = radius;
            draw.species = speciesIndex;
            draw.lod = lod;
            draw.distanceMeters = distance;
            draw.instanceIndex = instanceIndex;
            m_visible.push_back(draw);
            ++instanceIndex;
        }
        if (hitCap) {
            break;
        }
    }

    std::sort(m_visible.begin(), m_visible.end(),
              [](const FoliageDrawInstance& a, const FoliageDrawInstance& b) {
                  if (a.species != b.species) {
                      return a.species < b.species;
                  }
                  if (a.lod != b.lod) {
                      return a.lod < b.lod;
                  }
                  return a.instanceIndex < b.instanceIndex;
              });

    for (std::size_t i = 0; i < m_visible.size();) {
        const std::uint32_t species = m_visible[i].species;
        const std::uint32_t lod = m_visible[i].lod;
        std::size_t end = i + 1;
        while (end < m_visible.size() && m_visible[end].species == species &&
               m_visible[end].lod == lod) {
            ++end;
        }
        m_batches.push_back(
            {species, lod, static_cast<std::uint32_t>(i), static_cast<std::uint32_t>(end - i)});
        i = end;
    }

    m_stats.drawnInstances = static_cast<std::uint32_t>(m_visible.size());
    m_stats.instanceBufferBytes =
        static_cast<std::uint64_t>(m_visible.size()) * sizeof(FoliageDrawInstance);
}

std::uint64_t FoliageSystem::stateHash() const
{
    std::uint64_t h = 1469598103934665603ull;
    for (const FoliageSpecies& species : m_species) {
        h = hashBytes(h, species.name.data(), species.name.size());
        h = hashBytes(h, &species.lodDistances, sizeof(species.lodDistances));
        h = hashBytes(h, &species.cullDistance, sizeof(species.cullDistance));
    }
    for (const auto& [coord, cell] : m_cells) {
        h = hashBytes(h, &coord, sizeof(coord));
        h = hashBytes(h, cell.instances.data(), cell.instances.size() * sizeof(FoliageInstance));
    }
    return h;
}

} // namespace ge::world
