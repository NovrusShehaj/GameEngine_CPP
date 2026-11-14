// tools/geeditor/include/editor/gizmo.h
// Transform gizmo math (M4-05): handle geometry, hit testing and drag solving.
//
// Pure math so it is unit-tested without a window. The UI draws the 2D handle
// geometry this produces and feeds mouse rays back in.
//   Translate: axis arrows (X/Y/Z), plane squares (XY/YZ/XZ), and a screen-plane
//              centre handle.
//   Rotate:    rings around X/Y/Z.
//   Scale:     axis handles plus a centre handle for uniform scale.
// Handles keep a constant on-screen size. World or local orientation, with
// optional snapping (translation step, rotation degrees, scale step).
#pragma once

#include "core/Camera.h"
#include "editor/picking.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <array>
#include <cstdint>
#include <vector>

namespace ge::editor
{

enum class GizmoMode : std::uint8_t { Translate, Rotate, Scale };
enum class GizmoSpace : std::uint8_t { World, Local };
enum class GizmoHandle : std::uint8_t { None, X, Y, Z, XY, YZ, XZ, Center };

// Snap increments. All double: the gizmo math is double-precision throughout
// (world positions are dvec3, D-13), and mixing float members in here forces
// lossy conversions at every use site.
struct GizmoSnap {
    bool enabled = false;
    double translate = 0.5; // world units
    double rotateDegrees = 15.0;
    double scale = 0.1;
};

struct GizmoSegment {
    glm::vec2 a{0.0f};
    glm::vec2 b{0.0f};
    GizmoHandle handle = GizmoHandle::None;
};

struct GizmoTransform {
    glm::dvec3 position{0.0};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 scale{1.0f};
};

class Gizmo
{
public:
    void setMode(GizmoMode mode) noexcept
    {
        m_mode = mode;
    }
    GizmoMode mode() const noexcept
    {
        return m_mode;
    }
    void setSpace(GizmoSpace space) noexcept
    {
        m_space = space;
    }
    GizmoSpace space() const noexcept
    {
        return m_space;
    }
    GizmoSnap& snap() noexcept
    {
        return m_snap;
    }
    float handlePixels() const noexcept
    {
        return m_handlePixels;
    }
    void setHandlePixels(float px) noexcept
    {
        m_handlePixels = px;
    }

    // Rebuilds handle geometry for an object at `target` seen through `camera`.
    void update(const Camera& camera, const glm::vec2& viewportSize, const GizmoTransform& target);

    // Screen-space segments per handle (rings are polylines).
    const std::vector<GizmoSegment>& segments() const noexcept
    {
        return m_segments;
    }
    glm::vec2 originPixel() const noexcept
    {
        return m_originPx;
    }
    bool visible() const noexcept
    {
        return m_visible;
    }
    // World axis directions the handles use (world or local space).
    glm::dvec3 axis(GizmoHandle h) const noexcept;
    // World length of the handles (constant on screen).
    double worldSize() const noexcept
    {
        return m_worldSize;
    }

    // Handle under the mouse (within `tolerancePixels`), or None.
    GizmoHandle hitTest(const glm::vec2& mousePixel, float tolerancePixels = 8.0f) const;

    bool dragging() const noexcept
    {
        return m_active != GizmoHandle::None;
    }
    GizmoHandle activeHandle() const noexcept
    {
        return m_active;
    }
    bool beginDrag(GizmoHandle handle, const Ray& ray, const glm::vec2& mousePixel);
    // New transform for the current ray; false when the ray cannot be solved
    // (e.g. parallel to the drag plane).
    bool updateDrag(const Ray& ray, const glm::vec2& mousePixel,
                    GizmoTransform& outTransform) const;
    void endDrag() noexcept
    {
        m_active = GizmoHandle::None;
    }

private:
    bool dragPlane(GizmoHandle handle, const Ray& ray, glm::dvec3& outNormal) const;
    bool closestOnAxis(const Ray& ray, const glm::dvec3& axis, double& outT) const;

    GizmoMode m_mode = GizmoMode::Translate;
    GizmoSpace m_space = GizmoSpace::World;
    GizmoSnap m_snap;
    float m_handlePixels = 110.0f;

    Camera m_camera;
    glm::vec2 m_viewport{1.0f};
    GizmoTransform m_target;
    std::array<glm::dvec3, 3> m_axes{glm::dvec3(1, 0, 0), glm::dvec3(0, 1, 0), glm::dvec3(0, 0, 1)};
    double m_worldSize = 1.0;
    glm::vec2 m_originPx{0.0f};
    bool m_visible = false;
    std::vector<GizmoSegment> m_segments;

    // Drag state
    GizmoHandle m_active = GizmoHandle::None;
    GizmoTransform m_start;
    glm::dvec3 m_startHit{0.0};
    double m_startAxisT = 0.0;
    glm::vec2 m_startMouse{0.0f};
    glm::dvec3 m_planeNormal{0.0, 1.0, 0.0};
};

} // namespace ge::editor
