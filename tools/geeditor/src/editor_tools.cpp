// tools/geeditor/src/editor_tools.cpp (M4-05)
#include "editor/editor_tools.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <system_error>

namespace ge::editor
{

// ===========================================================================
// EditorCamera
// ===========================================================================

glm::dvec3 EditorCamera::forward() const
{
    const double cp = std::cos(static_cast<double>(pitchRadians));
    return glm::normalize(glm::dvec3(std::sin(static_cast<double>(yawRadians)) * cp,
                                     std::sin(static_cast<double>(pitchRadians)),
                                     -std::cos(static_cast<double>(yawRadians)) * cp));
}

glm::dvec3 EditorCamera::right() const
{
    return glm::normalize(glm::cross(forward(), glm::dvec3(0.0, 1.0, 0.0)));
}

void EditorCamera::fly(const glm::vec3& moveAxes, double deltaSeconds, bool fast)
{
    const double speed = static_cast<double>(moveSpeed) * (fast ? 4.0 : 1.0) * deltaSeconds;
    position += (right() * static_cast<double>(moveAxes.x) +
                 glm::dvec3(0.0, 1.0, 0.0) * static_cast<double>(moveAxes.y) +
                 forward() * static_cast<double>(moveAxes.z)) *
                speed;
}

void EditorCamera::look(const glm::vec2& d)
{
    yawRadians += d.x * lookSpeed;
    pitchRadians =
        std::clamp(pitchRadians - d.y * lookSpeed, glm::radians(-89.0f), glm::radians(89.0f));
}

void EditorCamera::orbit(const glm::vec2& d)
{
    const glm::dvec3 p = pivot();
    look(d);
    position = p - forward() * orbitDistance;
}

void EditorCamera::pan(const glm::vec2& d, const glm::vec2& viewportSize)
{
    const double worldPerPixel = 2.0 * orbitDistance *
                                 std::tan(static_cast<double>(fovRadians) * 0.5) /
                                 std::max(1.0, static_cast<double>(viewportSize.y));
    const glm::dvec3 up = glm::normalize(glm::cross(right(), forward()));
    position +=
        (-right() * static_cast<double>(d.x) + up * static_cast<double>(d.y)) * worldPerPixel;
}

void EditorCamera::dolly(float wheelSteps)
{
    const glm::dvec3 p = pivot();
    orbitDistance =
        std::clamp(orbitDistance * std::pow(0.85, static_cast<double>(wheelSteps)), 0.1, 100000.0);
    position = p - forward() * orbitDistance;
}

void EditorCamera::focus(const glm::dvec3& center, double radius)
{
    const double r = std::max(radius, 0.25);
    orbitDistance = r / std::sin(static_cast<double>(fovRadians) * 0.5) * 1.15;
    position = center - forward() * orbitDistance;
}

void EditorCamera::apply(Camera& camera, const glm::vec2& viewportSize) const
{
    camera.setPosition(position);
    camera.setTarget(position + forward());
    camera.setUp(glm::dvec3(0.0, 1.0, 0.0));
    camera.fovRadians = fovRadians;
    camera.nearPlane = nearPlane;
    camera.farPlane = farPlane;
    camera.setViewportSize(static_cast<std::uint32_t>(std::max(1.0f, viewportSize.x)),
                           static_cast<std::uint32_t>(std::max(1.0f, viewportSize.y)));
}

// ===========================================================================
// Asset browser
// ===========================================================================

std::vector<AssetBrowserEntry> listAssets(const assets::AssetDatabase& db, std::string_view filter,
                                          assets::AssetType type)
{
    std::string needle(filter);
    std::transform(needle.begin(), needle.end(), needle.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    std::vector<AssetBrowserEntry> out;
    for (const auto& [guid, rec] : db.records()) {
        if (type != assets::AssetType::Unknown && rec.meta.assetType != type) {
            continue;
        }
        std::string lower = rec.logicalPath;
        std::transform(lower.begin(), lower.end(), lower.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (!needle.empty() && lower.find(needle) == std::string::npos) {
            continue;
        }
        AssetBrowserEntry e;
        e.guid = guid;
        e.logicalPath = rec.logicalPath;
        e.type = rec.meta.assetType;
        e.cooked = db.cookCache().findEntry(guid) != nullptr;
        e.placeable = e.type == assets::AssetType::Prefab || e.type == assets::AssetType::Scene ||
                      e.type == assets::AssetType::Mesh;
        e.openable = e.type == assets::AssetType::Prefab || e.type == assets::AssetType::Level;
        out.push_back(std::move(e));
    }
    std::sort(out.begin(), out.end(), [](const AssetBrowserEntry& a, const AssetBrowserEntry& b) {
        return a.logicalPath < b.logicalPath;
    });
    return out;
}

// ===========================================================================
// SourceWatcher
// ===========================================================================

SourceWatcher::SourceWatcher(std::filesystem::path root)
{
    setRoot(std::move(root));
}

void SourceWatcher::setRoot(std::filesystem::path root)
{
    m_root = std::move(root);
    reset();
}

void SourceWatcher::reset()
{
    m_last = scan();
}

std::map<std::string, SourceWatcher::Stamp> SourceWatcher::scan() const
{
    std::map<std::string, Stamp> out;
    std::error_code ec;
    if (m_root.empty() || !std::filesystem::is_directory(m_root, ec)) {
        return out;
    }
    for (auto it = std::filesystem::recursive_directory_iterator(m_root, ec);
         it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        if (ec) {
            break;
        }
        const std::string fn = it->path().filename().string();
        if (!fn.empty() && fn.front() == '.') {
            if (it->is_directory(ec)) {
                it.disable_recursion_pending();
            }
            continue;
        }
        if (!it->is_regular_file(ec) || it->path().extension() == ".meta" ||
            it->path().extension() == ".tmp") {
            continue;
        }
        Stamp s;
        s.size = it->file_size(ec);
        s.mtime = it->last_write_time(ec);
        out.emplace(std::filesystem::relative(it->path(), m_root, ec).generic_string(), s);
    }
    return out;
}

std::vector<std::string> SourceWatcher::poll()
{
    std::map<std::string, Stamp> now = scan();
    std::vector<std::string> changed;
    for (const auto& [path, stamp] : now) {
        const auto it = m_last.find(path);
        if (it == m_last.end() || !(it->second == stamp)) {
            changed.push_back(path);
        }
    }
    for (const auto& [path, stamp] : m_last) {
        if (now.count(path) == 0u) {
            changed.push_back(path);
        }
    }
    m_last = std::move(now);
    return changed;
}

} // namespace ge::editor
