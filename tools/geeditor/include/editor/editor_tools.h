// tools/geeditor/include/editor/editor_tools.h
// Editor camera, asset browser model and source watcher (M4-05).
#pragma once

#include "assets/asset_database.h"
#include "core/Camera.h"

#include <glm/glm.hpp>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace ge::editor
{

// Fly / orbit camera for the viewport. Position is double precision (D-13).
class EditorCamera
{
public:
    glm::dvec3 position{8.0, 6.0, 8.0};
    float yawRadians = glm::radians(-135.0f); // around +Y; 0 looks down -Z
    float pitchRadians = glm::radians(-25.0f);
    double orbitDistance = 12.0;
    float moveSpeed = 8.0f;    // units per second
    float lookSpeed = 0.0035f; // radians per pixel
    float fovRadians = glm::radians(60.0f);
    float nearPlane = 0.05f;
    float farPlane = 2000.0f;

    glm::dvec3 forward() const;
    glm::dvec3 right() const;
    glm::dvec3 pivot() const
    {
        return position + forward() * orbitDistance;
    }

    // WASD-style move in camera space (each component -1..1), scaled by dt.
    void fly(const glm::vec3& moveAxes, double deltaSeconds, bool fast);
    void look(const glm::vec2& mouseDeltaPixels);
    void orbit(const glm::vec2& mouseDeltaPixels);
    void pan(const glm::vec2& mouseDeltaPixels, const glm::vec2& viewportSize);
    void dolly(float wheelSteps);
    // Frames a sphere so it fills most of the view.
    void focus(const glm::dvec3& center, double radius);

    void apply(Camera& camera, const glm::vec2& viewportSize) const;
};

struct AssetBrowserEntry {
    assets::AssetGuid guid{};
    std::string logicalPath;
    assets::AssetType type = assets::AssetType::Unknown;
    bool cooked = false;
    bool placeable = false; // prefab, model or mesh
    bool openable = false;  // level or prefab document
};

// Records sorted by path, filtered by a case-insensitive substring and type
// (Unknown = all types).
std::vector<AssetBrowserEntry> listAssets(const assets::AssetDatabase& db, std::string_view filter,
                                          assets::AssetType type = assets::AssetType::Unknown);

// Detects edits under a source tree by size and modification time, without
// hashing (cheap enough to poll several times per second). Dot-directories
// (such as the .gecache cook cache) and .meta sidecars are ignored.
class SourceWatcher
{
public:
    explicit SourceWatcher(std::filesystem::path root = {});
    void setRoot(std::filesystem::path root);
    // Takes a fresh snapshot without reporting changes.
    void reset();
    // Returns the relative paths added, removed or modified since the last call.
    std::vector<std::string> poll();

private:
    struct Stamp {
        std::uintmax_t size = 0;
        std::filesystem::file_time_type mtime{};
        bool operator==(const Stamp&) const = default;
    };
    std::map<std::string, Stamp> scan() const;

    std::filesystem::path m_root;
    std::map<std::string, Stamp> m_last;
};

} // namespace ge::editor
