// tools/geeditor/src/gizmo.cpp (M4-05)
#include "editor/gizmo.h"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace ge::editor
{

namespace
{

float distanceToSegment(const glm::vec2& p, const glm::vec2& a, const glm::vec2& b)
{
    const glm::vec2 ab = b - a;
    const float len2 = glm::dot(ab, ab);
    const float t = len2 > 1e-12f ? std::clamp(glm::dot(p - a, ab) / len2, 0.0f, 1.0f) : 0.0f;
    return glm::length(p - (a + ab * t));
}

double snapValue(double v, double step)
{
    return step > 0.0 ? std::round(v / step) * step : v;
}

int axisIndex(GizmoHandle h)
{
    switch (h) {
    case GizmoHandle::X:
        return 0;
    case GizmoHandle::Y:
        return 1;
    case GizmoHandle::Z:
        return 2;
    default:
        return -1;
    }
}

} // namespace

glm::dvec3 Gizmo::axis(GizmoHandle h) const noexcept
{
    switch (h) {
    case GizmoHandle::X:
        return m_axes[0];
    case GizmoHandle::Y:
        return m_axes[1];
    case GizmoHandle::Z:
        return m_axes[2];
    case GizmoHandle::YZ:
        return m_axes[0];
    case GizmoHandle::XZ:
        return m_axes[1];
    case GizmoHandle::XY:
        return m_axes[2];
    default:
        return glm::dvec3(0.0);
    }
}

void Gizmo::update(const Camera& camera, const glm::vec2& viewportSize,
                   const GizmoTransform& target)
{
    m_camera = camera;
    m_viewport = glm::max(viewportSize, glm::vec2(1.0f));
    if (!dragging()) {
        m_target = target;
    }
    const GizmoTransform& t = dragging() ? m_start : target;
    if (m_space == GizmoSpace::Local || m_mode == GizmoMode::Scale) {
        const glm::mat3 r = glm::mat3_cast(t.rotation);
        m_axes = {glm::dvec3(r[0]), glm::dvec3(r[1]), glm::dvec3(r[2])};
    } else {
        m_axes = {glm::dvec3(1, 0, 0), glm::dvec3(0, 1, 0), glm::dvec3(0, 0, 1)};
    }

    m_segments.clear();
    m_visible = projectToScreen(camera, target.position, m_viewport, m_originPx);
    if (!m_visible) {
        return;
    }
    // Constant on-screen size: world length that projects to handlePixels.
    const double dist = glm::length(target.position - camera.position());
    const double pixelsPerUnitAtOne =
        static_cast<double>(m_viewport.y) /
        (2.0 * std::tan(static_cast<double>(camera.fovRadians) * 0.5));
    m_worldSize = std::max(1e-6, dist * static_cast<double>(m_handlePixels) / pixelsPerUnitAtOne);

    const auto px = [&](const glm::dvec3& world, glm::vec2& out) {
        return projectToScreen(camera, world, m_viewport, out);
    };
    const GizmoHandle axisHandles[3] = {GizmoHandle::X, GizmoHandle::Y, GizmoHandle::Z};
    if (m_mode == GizmoMode::Rotate) {
        constexpr int kSegments = 48;
        for (int a = 0; a < 3; ++a) {
            const glm::dvec3 u = m_axes[static_cast<std::size_t>((a + 1) % 3)];
            const glm::dvec3 v = m_axes[static_cast<std::size_t>((a + 2) % 3)];
            glm::vec2 prev{};
            bool havePrev = false;
            for (int i = 0; i <= kSegments; ++i) {
                const double ang = 2.0 * std::numbers::pi * i / kSegments;
                const glm::dvec3 p =
                    target.position + (u * std::cos(ang) + v * std::sin(ang)) * m_worldSize;
                glm::vec2 cur{};
                const bool ok = px(p, cur);
                if (ok && havePrev) {
                    m_segments.push_back({prev, cur, axisHandles[a]});
                }
                prev = cur;
                havePrev = ok;
            }
        }
        return;
    }
    for (int a = 0; a < 3; ++a) {
        glm::vec2 tip{};
        if (px(target.position + m_axes[static_cast<std::size_t>(a)] * m_worldSize, tip)) {
            m_segments.push_back({m_originPx, tip, axisHandles[a]});
        }
    }
    if (m_mode == GizmoMode::Translate) {
        // Plane handles: small squares at 30% of the axis length.
        const double s = m_worldSize * 0.3;
        const struct {
            int u;
            int v;
            GizmoHandle h;
        } planes[3] = {{0, 1, GizmoHandle::XY}, {1, 2, GizmoHandle::YZ}, {0, 2, GizmoHandle::XZ}};
        for (const auto& pl : planes) {
            const glm::dvec3 u = m_axes[static_cast<std::size_t>(pl.u)] * s;
            const glm::dvec3 v = m_axes[static_cast<std::size_t>(pl.v)] * s;
            glm::vec2 c[4];
            if (px(target.position + u, c[0]) && px(target.position + u + v, c[1]) &&
                px(target.position + v, c[2])) {
                c[3] = m_originPx;
                m_segments.push_back({c[0], c[1], pl.h});
                m_segments.push_back({c[1], c[2], pl.h});
            }
        }
    }
    // Centre handle: a short cross at the origin (screen move / uniform scale).
    const glm::vec2 d(6.0f, 0.0f);
    m_segments.push_back({m_originPx - d, m_originPx + d, GizmoHandle::Center});
    m_segments.push_back(
        {m_originPx - glm::vec2(d.y, d.x), m_originPx + glm::vec2(d.y, d.x), GizmoHandle::Center});
}

GizmoHandle Gizmo::hitTest(const glm::vec2& mousePixel, float tolerancePixels) const
{
    if (!m_visible) {
        return GizmoHandle::None;
    }
    if (m_mode != GizmoMode::Rotate && glm::length(mousePixel - m_originPx) <= tolerancePixels) {
        return GizmoHandle::Center;
    }
    GizmoHandle best = GizmoHandle::None;
    float bestDist = tolerancePixels;
    for (const GizmoSegment& s : m_segments) {
        if (s.handle == GizmoHandle::Center) {
            continue;
        }
        const float d = distanceToSegment(mousePixel, s.a, s.b);
        // Plane handles win ties so the inner squares stay grabbable.
        const bool isPlane = s.handle == GizmoHandle::XY || s.handle == GizmoHandle::YZ ||
                             s.handle == GizmoHandle::XZ;
        if (d < bestDist || (isPlane && d <= bestDist)) {
            bestDist = d;
            best = s.handle;
        }
    }
    return best;
}

bool Gizmo::closestOnAxis(const Ray& ray, const glm::dvec3& axisDir, double& outT) const
{
    // Closest points between the axis line (origin + t*axis) and the ray.
    const glm::dvec3 w0 = m_start.position - ray.origin;
    const double b = glm::dot(axisDir, ray.direction);
    const double d = glm::dot(axisDir, w0);
    const double e = glm::dot(ray.direction, w0);
    const double denom = 1.0 - b * b;
    if (denom < 1e-9) {
        return false; // ray parallel to the axis
    }
    outT = (b * e - d) / denom;
    return true;
}

bool Gizmo::dragPlane(GizmoHandle handle, const Ray& ray, glm::dvec3& outNormal) const
{
    switch (handle) {
    case GizmoHandle::XY:
    case GizmoHandle::YZ:
    case GizmoHandle::XZ:
        outNormal = axis(handle);
        return true;
    case GizmoHandle::Center:
        outNormal = -ray.direction; // screen plane
        return true;
    default:
        if (m_mode == GizmoMode::Rotate) {
            outNormal = axis(handle);
            return true;
        }
        return false;
    }
}

bool Gizmo::beginDrag(GizmoHandle handle, const Ray& ray, const glm::vec2& mousePixel)
{
    if (handle == GizmoHandle::None) {
        return false;
    }
    m_start = m_target;
    m_startMouse = mousePixel;
    m_active = handle;
    const int ai = axisIndex(handle);
    if (m_mode != GizmoMode::Rotate && ai >= 0) {
        if (!closestOnAxis(ray, m_axes[static_cast<std::size_t>(ai)], m_startAxisT)) {
            m_active = GizmoHandle::None;
            return false;
        }
        return true;
    }
    glm::dvec3 n;
    double t = 0.0;
    if (!dragPlane(handle, ray, n) || !rayPlane(ray, m_start.position, n, t)) {
        if (m_mode == GizmoMode::Scale && handle == GizmoHandle::Center) {
            return true; // uniform scale uses mouse pixels only
        }
        m_active = GizmoHandle::None;
        return false;
    }
    m_planeNormal = n;
    m_startHit = ray.origin + ray.direction * t;
    return true;
}

bool Gizmo::updateDrag(const Ray& ray, const glm::vec2& mousePixel,
                       GizmoTransform& outTransform) const
{
    if (!dragging()) {
        return false;
    }
    outTransform = m_start;
    const int ai = axisIndex(m_active);

    if (m_mode == GizmoMode::Translate) {
        glm::dvec3 delta(0.0);
        if (ai >= 0) {
            double t = 0.0;
            if (!closestOnAxis(ray, m_axes[static_cast<std::size_t>(ai)], t)) {
                return false;
            }
            double amount = t - m_startAxisT;
            if (m_snap.enabled) {
                amount = snapValue(amount, m_snap.translate);
            }
            delta = m_axes[static_cast<std::size_t>(ai)] * amount;
        } else {
            double t = 0.0;
            if (!rayPlane(ray, m_start.position, m_planeNormal, t)) {
                return false;
            }
            delta = (ray.origin + ray.direction * t) - m_startHit;
            if (m_snap.enabled) {
                delta = glm::dvec3(snapValue(delta.x, m_snap.translate),
                                   snapValue(delta.y, m_snap.translate),
                                   snapValue(delta.z, m_snap.translate));
            }
        }
        outTransform.position = m_start.position + delta;
        return true;
    }

    if (m_mode == GizmoMode::Rotate) {
        if (ai < 0) {
            return false;
        }
        double t = 0.0;
        if (!rayPlane(ray, m_start.position, m_planeNormal, t)) {
            return false;
        }
        const glm::dvec3 hit = ray.origin + ray.direction * t;
        const glm::dvec3 a = m_startHit - m_start.position;
        const glm::dvec3 b = hit - m_start.position;
        if (glm::length(a) < 1e-9 || glm::length(b) < 1e-9) {
            return false;
        }
        double angle = std::atan2(glm::dot(glm::cross(a, b), m_planeNormal), glm::dot(a, b));
        if (m_snap.enabled) {
            angle = snapValue(angle, glm::radians(static_cast<double>(m_snap.rotateDegrees)));
        }
        const glm::quat delta = glm::angleAxis(static_cast<float>(angle), glm::vec3(m_planeNormal));
        outTransform.rotation = glm::normalize(delta * m_start.rotation);
        return true;
    }

    // Scale
    if (m_active == GizmoHandle::Center) {
        // Uniform: drag up/right grows, down/left shrinks (100 px doubles).
        const glm::vec2 d = mousePixel - m_startMouse;
        double factor = std::pow(2.0, static_cast<double>(d.x - d.y) / 100.0);
        if (m_snap.enabled) {
            factor = std::max(m_snap.scale, snapValue(factor, m_snap.scale));
        }
        outTransform.scale = m_start.scale * static_cast<float>(factor);
        return true;
    }
    if (ai < 0) {
        return false;
    }
    double t = 0.0;
    if (!closestOnAxis(ray, m_axes[static_cast<std::size_t>(ai)], t) ||
        std::abs(m_startAxisT) < 1e-9) {
        return false;
    }
    double factor = t / m_startAxisT;
    if (m_snap.enabled) {
        factor = snapValue(factor, m_snap.scale);
    }
    factor = std::max(factor, 1e-3);
    outTransform.scale[ai] = m_start.scale[ai] * static_cast<float>(factor);
    return true;
}

} // namespace ge::editor
