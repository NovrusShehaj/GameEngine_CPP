// engine/include/world/world_map.h
// M7-10 minimap and world map.
//
// The map is a top-down raster generated from the world's height field and a
// fog-of-war grid. It renders both a player-centred minimap and the full 4 km
// world map with mission, POI and vehicle markers. The output is plain RGBA8,
// so it can be uploaded as a texture or written to a PNG by the capture harness
// without coupling the map code to the RHI.
#pragma once

#include <glm/glm.hpp>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace ge::world
{

enum class MapMarkerType : std::uint8_t { PointOfInterest = 0, Mission = 1, Vehicle = 2, Player = 3, Danger = 4 };

struct MapMarker {
    MapMarkerType type = MapMarkerType::PointOfInterest;
    glm::dvec3 position{0.0};
    std::string label;
    float radiusMeters = 0.0f;
};

struct MapImage {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> rgba; // row-major RGBA8, top row first

    const std::uint8_t* pixel(std::uint32_t x, std::uint32_t y) const;
};

struct WorldMapConfig {
    glm::dvec3 boundsMin{-2048.0, -100.0, -2048.0};
    glm::dvec3 boundsMax{2048.0, 900.0, 2048.0};
    std::uint32_t worldResolution = 512;
    std::uint32_t minimapResolution = 256;
    std::uint32_t explorationResolution = 128;
    float revealRadiusMeters = 220.0f;
};

class WorldMap
{
public:
    explicit WorldMap(WorldMapConfig config = {});

    void configure(const WorldMapConfig& config);
    const WorldMapConfig& config() const noexcept
    {
        return m_config;
    }

    // Optional terrain sampling function (world x/z -> height). When absent a
    // low-contrast procedural ground colour is used.
    void setHeightProvider(std::function<float(const glm::dvec3&)> provider);
    void setRoadProvider(std::function<bool(const glm::dvec3&)> provider);

    void addMarker(MapMarker marker);
    void clearMarkers();
    const std::vector<MapMarker>& markers() const noexcept
    {
        return m_markers;
    }

    void reveal(const glm::dvec3& worldPosition, float radiusMeters = -1.0f);
    bool isRevealedAt(const glm::dvec3& worldPosition) const;
    std::uint32_t revealedCells() const;
    void resetExploration();

    // Full map and a player-centred minimap. `center`/`radiusMeters` select the
    // minimap view; the player marker is always drawn on top.
    MapImage renderWorldMap() const;
    MapImage renderMinimap(const glm::dvec3& center, float radiusMeters,
                           const glm::dvec3& playerPosition) const;

    std::uint64_t stateHash() const;

    struct SavedState {
        std::vector<std::uint8_t> explored;
        std::vector<MapMarker> markers;
    };
    SavedState captureState() const;
    void restoreState(const SavedState& state);

private:
    struct Projection {
        bool valid = false;
        double minX = 0.0;
        double minZ = 0.0;
        double scaleX = 1.0;
        double scaleZ = 1.0;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
    };
    Projection projection(std::uint32_t width, std::uint32_t height,
                          const glm::dvec3& center = glm::dvec3(0.0),
                          double radius = -1.0) const;
    void drawMarker(MapImage& image, const Projection& projection, const MapMarker& marker) const;
    std::size_t exploredIndex(std::uint32_t x, std::uint32_t z) const;
    glm::vec4 baseColorAt(const glm::dvec3& world) const;

    WorldMapConfig m_config;
    std::function<float(const glm::dvec3&)> m_height;
    std::function<bool(const glm::dvec3&)> m_road;
    std::vector<MapMarker> m_markers;
    std::vector<std::uint8_t> m_explored;
    std::uint32_t m_exploredWidth = 0;
    std::uint32_t m_exploredHeight = 0;
};

} // namespace ge::world
