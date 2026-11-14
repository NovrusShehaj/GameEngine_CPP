// engine/src/world/world_map.cpp
#include "world/world_map.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace ge::world
{
namespace
{

std::uint8_t toByte(float value)
{
    return static_cast<std::uint8_t>(glm::clamp(value, 0.0f, 1.0f) * 255.0f + 0.5f);
}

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

const std::uint8_t* MapImage::pixel(std::uint32_t x, std::uint32_t y) const
{
    static const std::uint8_t zero[4] = {0, 0, 0, 0};
    if (x >= width || y >= height) {
        return zero;
    }
    return rgba.data() + (static_cast<std::size_t>(y) * width + x) * 4u;
}

WorldMap::WorldMap(WorldMapConfig config)
{
    configure(config);
}

void WorldMap::configure(const WorldMapConfig& config)
{
    m_config = config;
    if (m_config.boundsMax.x <= m_config.boundsMin.x) {
        m_config.boundsMax.x = m_config.boundsMin.x + 1.0;
    }
    if (m_config.boundsMax.z <= m_config.boundsMin.z) {
        m_config.boundsMax.z = m_config.boundsMin.z + 1.0;
    }
    if (m_config.boundsMax.y <= m_config.boundsMin.y) {
        m_config.boundsMax.y = m_config.boundsMin.y + 1.0;
    }
    m_config.worldResolution = glm::clamp<std::uint32_t>(m_config.worldResolution, 16u, 4096u);
    m_config.minimapResolution = glm::clamp<std::uint32_t>(m_config.minimapResolution, 16u, 2048u);
    m_config.explorationResolution =
        glm::clamp<std::uint32_t>(m_config.explorationResolution, 8u, 1024u);
    m_exploredWidth = m_config.explorationResolution;
    m_exploredHeight = m_config.explorationResolution;
    m_explored.assign(static_cast<std::size_t>(m_exploredWidth) * m_exploredHeight, 0u);
}

void WorldMap::setHeightProvider(std::function<float(const glm::dvec3&)> provider)
{
    m_height = std::move(provider);
}

void WorldMap::setRoadProvider(std::function<bool(const glm::dvec3&)> provider)
{
    m_road = std::move(provider);
}

void WorldMap::addMarker(MapMarker marker)
{
    m_markers.push_back(std::move(marker));
}

void WorldMap::clearMarkers()
{
    m_markers.clear();
}

std::size_t WorldMap::exploredIndex(std::uint32_t x, std::uint32_t z) const
{
    return static_cast<std::size_t>(z) * m_exploredWidth + x;
}

void WorldMap::reveal(const glm::dvec3& worldPosition, float radiusMeters)
{
    const float radius = radiusMeters > 0.0f ? radiusMeters : m_config.revealRadiusMeters;
    const double radiusD = static_cast<double>(radius);
    const double worldWidth = m_config.boundsMax.x - m_config.boundsMin.x;
    const double worldDepth = m_config.boundsMax.z - m_config.boundsMin.z;
    const double cellX = worldWidth / std::max<std::uint32_t>(m_exploredWidth, 1u);
    const double cellZ = worldDepth / std::max<std::uint32_t>(m_exploredHeight, 1u);
    const int minX = static_cast<int>(std::floor((worldPosition.x - radiusD - m_config.boundsMin.x) /
                                                 cellX));
    const int maxX = static_cast<int>(std::ceil((worldPosition.x + radiusD - m_config.boundsMin.x) /
                                                cellX));
    const int minZ = static_cast<int>(std::floor((worldPosition.z - radiusD - m_config.boundsMin.z) /
                                                 cellZ));
    const int maxZ = static_cast<int>(std::ceil((worldPosition.z + radiusD - m_config.boundsMin.z) /
                                                cellZ));
    for (int z = std::max(minZ, 0); z <= std::min(maxZ, static_cast<int>(m_exploredHeight) - 1);
         ++z) {
        for (int x = std::max(minX, 0); x <= std::min(maxX, static_cast<int>(m_exploredWidth) - 1);
             ++x) {
            const double wx = m_config.boundsMin.x + (static_cast<double>(x) + 0.5) * cellX;
            const double wz = m_config.boundsMin.z + (static_cast<double>(z) + 0.5) * cellZ;
            const double dx = wx - worldPosition.x;
            const double dz = wz - worldPosition.z;
            if (dx * dx + dz * dz <= radiusD * radiusD) {
                m_explored[exploredIndex(static_cast<std::uint32_t>(x),
                                         static_cast<std::uint32_t>(z))] = 1u;
            }
        }
    }
}

bool WorldMap::isRevealedAt(const glm::dvec3& worldPosition) const
{
    if (m_explored.empty()) {
        return false;
    }
    const double worldWidth = m_config.boundsMax.x - m_config.boundsMin.x;
    const double worldDepth = m_config.boundsMax.z - m_config.boundsMin.z;
    const int x = static_cast<int>(std::floor((worldPosition.x - m_config.boundsMin.x) /
                                              worldWidth * static_cast<double>(m_exploredWidth)));
    const int z = static_cast<int>(std::floor((worldPosition.z - m_config.boundsMin.z) /
                                              worldDepth * static_cast<double>(m_exploredHeight)));
    if (x < 0 || z < 0 || x >= static_cast<int>(m_exploredWidth) ||
        z >= static_cast<int>(m_exploredHeight)) {
        return false;
    }
    return m_explored[exploredIndex(static_cast<std::uint32_t>(x),
                                    static_cast<std::uint32_t>(z))] != 0u;
}

std::uint32_t WorldMap::revealedCells() const
{
    return static_cast<std::uint32_t>(
        std::count(m_explored.begin(), m_explored.end(), static_cast<std::uint8_t>(1u)));
}

void WorldMap::resetExploration()
{
    std::fill(m_explored.begin(), m_explored.end(), 0u);
}

glm::vec4 WorldMap::baseColorAt(const glm::dvec3& world) const
{
    const float height = m_height ? m_height(world) : 0.0f;
    const float range = static_cast<float>(m_config.boundsMax.y - m_config.boundsMin.y);
    const float t = range > 0.0f
                        ? glm::clamp((height - static_cast<float>(m_config.boundsMin.y)) / range,
                                     0.0f, 1.0f)
                        : 0.0f;
    glm::vec3 color = glm::mix(glm::vec3(0.20f, 0.42f, 0.18f),
                               glm::vec3(0.48f, 0.42f, 0.30f), t);
    if (m_road && m_road(world)) {
        color = glm::vec3(0.32f, 0.32f, 0.34f);
    }
    const float detail =
        std::sin(static_cast<float>(world.x) * 0.03f) *
        std::cos(static_cast<float>(world.z) * 0.03f) * 0.025f;
    color += glm::vec3(detail);
    return glm::vec4(color, 1.0f);
}

WorldMap::Projection WorldMap::projection(std::uint32_t width, std::uint32_t height,
                                           const glm::dvec3& center, double radius) const
{
    Projection p;
    p.width = width;
    p.height = height;
    p.minX = m_config.boundsMin.x;
    p.minZ = m_config.boundsMin.z;
    p.scaleX = static_cast<double>(width) / (m_config.boundsMax.x - m_config.boundsMin.x);
    if (radius > 0.0) {
        p.minX = center.x - radius;
        p.minZ = center.z - radius;
        p.scaleX = static_cast<double>(width) / (2.0 * radius);
        p.scaleZ = static_cast<double>(height) / (2.0 * radius);
    } else {
        p.scaleZ = static_cast<double>(height) / (m_config.boundsMax.z - m_config.boundsMin.z);
    }
    p.valid = width > 0 && height > 0;
    return p;
}

void WorldMap::drawMarker(MapImage& image, const Projection& projection,
                          const MapMarker& marker) const
{
    const double px = (marker.position.x - projection.minX) * projection.scaleX;
    const double py = (marker.position.z - projection.minZ) * projection.scaleZ;
    if (px < -4.0 || py < -4.0 || px >= static_cast<double>(image.width) + 4.0 ||
        py >= static_cast<double>(image.height) + 4.0) {
        return;
    }
    glm::vec3 color(1.0f);
    switch (marker.type) {
    case MapMarkerType::PointOfInterest:
        color = glm::vec3(0.95f, 0.82f, 0.22f);
        break;
    case MapMarkerType::Mission:
        color = glm::vec3(1.0f, 0.52f, 0.12f);
        break;
    case MapMarkerType::Vehicle:
        color = glm::vec3(0.2f, 0.75f, 0.95f);
        break;
    case MapMarkerType::Player:
        color = glm::vec3(1.0f);
        break;
    case MapMarkerType::Danger:
        color = glm::vec3(0.95f, 0.18f, 0.18f);
        break;
    }
    const int cx = static_cast<int>(px);
    const int cy = static_cast<int>(py);
    const int radius = marker.type == MapMarkerType::Player ? 3 : 2;
    for (int y = cy - radius; y <= cy + radius; ++y) {
        for (int x = cx - radius; x <= cx + radius; ++x) {
            if (x < 0 || y < 0 || x >= static_cast<int>(image.width) ||
                y >= static_cast<int>(image.height)) {
                continue;
            }
            const int dx = x - cx;
            const int dy = y - cy;
            if (dx * dx + dy * dy > radius * radius) {
                continue;
            }
            std::uint8_t* texel =
                image.rgba.data() + (static_cast<std::size_t>(y) * image.width +
                                     static_cast<std::uint32_t>(x)) * 4u;
            texel[0] = toByte(color.r);
            texel[1] = toByte(color.g);
            texel[2] = toByte(color.b);
            texel[3] = 255u;
        }
    }
}

MapImage WorldMap::renderWorldMap() const
{
    MapImage image;
    image.width = m_config.worldResolution;
    image.height = m_config.worldResolution;
    image.rgba.resize(static_cast<std::size_t>(image.width) * image.height * 4u, 0u);
    const Projection p = projection(image.width, image.height);
    const double worldWidth = m_config.boundsMax.x - m_config.boundsMin.x;
    const double worldDepth = m_config.boundsMax.z - m_config.boundsMin.z;
    for (std::uint32_t y = 0; y < image.height; ++y) {
        for (std::uint32_t x = 0; x < image.width; ++x) {
            const glm::dvec3 world(m_config.boundsMin.x +
                                       (static_cast<double>(x) + 0.5) / p.scaleX,
                                   0.0,
                                   m_config.boundsMin.z +
                                       (static_cast<double>(y) + 0.5) / p.scaleZ);
            glm::vec4 color = baseColorAt(world);
            if (!isRevealedAt(world)) {
                color = glm::mix(glm::vec4(0.04f, 0.055f, 0.08f, 1.0f), color, 0.08f);
            }
            std::uint8_t* texel =
                image.rgba.data() + (static_cast<std::size_t>(y) * image.width + x) * 4u;
            texel[0] = toByte(color.r);
            texel[1] = toByte(color.g);
            texel[2] = toByte(color.b);
            texel[3] = 255u;
        }
    }
    for (const MapMarker& marker : m_markers) {
        drawMarker(image, p, marker);
    }
    (void)worldWidth;
    (void)worldDepth;
    return image;
}

MapImage WorldMap::renderMinimap(const glm::dvec3& center, float radiusMeters,
                                 const glm::dvec3& playerPosition) const
{
    MapImage image;
    image.width = m_config.minimapResolution;
    image.height = m_config.minimapResolution;
    image.rgba.resize(static_cast<std::size_t>(image.width) * image.height * 4u, 0u);
    const float radius = std::max(radiusMeters, 1.0f);
    const Projection p = projection(image.width, image.height, center,
                                    static_cast<double>(radius));
    for (std::uint32_t y = 0; y < image.height; ++y) {
        for (std::uint32_t x = 0; x < image.width; ++x) {
            const glm::dvec3 world(center.x + ((static_cast<double>(x) + 0.5) /
                                               p.scaleX - static_cast<double>(radius)),
                                   0.0,
                                   center.z + ((static_cast<double>(y) + 0.5) /
                                               p.scaleZ - static_cast<double>(radius)));
            const bool inside = world.x >= m_config.boundsMin.x &&
                                world.x <= m_config.boundsMax.x &&
                                world.z >= m_config.boundsMin.z &&
                                world.z <= m_config.boundsMax.z;
            glm::vec4 color(0.02f, 0.025f, 0.035f, 1.0f);
            if (inside) {
                color = baseColorAt(world);
                if (!isRevealedAt(world)) {
                    color = glm::mix(glm::vec4(0.04f, 0.055f, 0.08f, 1.0f), color, 0.15f);
                }
            }
            std::uint8_t* texel =
                image.rgba.data() + (static_cast<std::size_t>(y) * image.width + x) * 4u;
            texel[0] = toByte(color.r);
            texel[1] = toByte(color.g);
            texel[2] = toByte(color.b);
            texel[3] = 255u;
        }
    }
    for (const MapMarker& marker : m_markers) {
        drawMarker(image, p, marker);
    }
    MapMarker player;
    player.type = MapMarkerType::Player;
    player.position = playerPosition;
    drawMarker(image, p, player);
    return image;
}

std::uint64_t WorldMap::stateHash() const
{
    std::uint64_t h = 1469598103934665603ull;
    h = hashBytes(h, m_explored.data(), m_explored.size());
    h = hashBytes(h, &m_config.boundsMin, sizeof(m_config.boundsMin));
    h = hashBytes(h, &m_config.boundsMax, sizeof(m_config.boundsMax));
    for (const MapMarker& marker : m_markers) {
        h = hashBytes(h, &marker.type, sizeof(marker.type));
        h = hashBytes(h, &marker.position, sizeof(marker.position));
        h = hashBytes(h, marker.label.data(), marker.label.size());
    }
    return h;
}

WorldMap::SavedState WorldMap::captureState() const
{
    SavedState state;
    state.explored = m_explored;
    state.markers = m_markers;
    return state;
}

void WorldMap::restoreState(const SavedState& state)
{
    if (state.explored.size() == m_explored.size()) {
        m_explored = state.explored;
    }
    m_markers = state.markers;
}

} // namespace ge::world
