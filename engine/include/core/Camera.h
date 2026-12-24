// engine/include/core/Camera.h
// Camera: derives view/projection from eye/target/up and viewport aspect.
//
// Eye and target are double precision (D-13): a camera in a 4x4 km world cannot
// hold kilometre-scale coordinates in float without visible jitter. The view
// matrix is produced in float because that is what the GPU consumes; M3 adds
// camera-relative rendering, which is where the offset is subtracted.
#pragma once

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <cstdint>

namespace ge
{

class Camera
{
public:
    // Perspective parameters (radians for fov).
    float fovRadians = glm::radians(60.0f);
    float nearPlane = 0.1f;
    float farPlane = 100.0f;
    float aspectRatio = 16.0f / 9.0f;

    Camera() = default;

    Camera(glm::dvec3 eye, glm::dvec3 lookAt, glm::dvec3 upVector, float fovRad, float aspect,
           float nearZ, float farZ)
        : fovRadians(fovRad), nearPlane(nearZ), farPlane(farZ), aspectRatio(aspect),
          m_position(eye), m_target(lookAt), m_up(upVector)
    {
    }

    // --- Position (double precision) --------------------------------------
    const glm::dvec3& position() const
    {
        return m_position;
    }
    void setPosition(const glm::dvec3& position)
    {
        m_position = position;
    }

    const glm::dvec3& target() const
    {
        return m_target;
    }
    void setTarget(const glm::dvec3& target)
    {
        m_target = target;
    }

    const glm::dvec3& up() const
    {
        return m_up;
    }
    void setUp(const glm::dvec3& up)
    {
        m_up = up;
    }

    // --- Matrices ---------------------------------------------------------
    // Camera-relative view matrix (D-13): the world is translated so the camera
    // sits at the origin, then viewed along the camera's forward axis.
    //
    // glm::lookAt(eye, center, up) with eye at the origin returns identity, so
    // the naive camera-relative form silently collapses depth. The correct form
    // builds the basis from the view direction and applies it to the
    // camera-relative point: view = R * (world - eye).
    glm::mat4 viewMatrix() const
    {
        const glm::dvec3 forwardD = m_target - m_position;
        if (glm::length(forwardD) < 1e-12) {
            // Degenerate camera: no direction to look along.
            return glm::mat4(1.0f);
        }
        const glm::vec3 forward = glm::normalize(glm::vec3(forwardD));
        glm::vec3 up = glm::normalize(glm::vec3(m_up));
        glm::vec3 right = glm::cross(forward, up);
        if (glm::length(right) < 1e-6f) {
            // Looking straight up/down: pick a stable orthogonal basis.
            const glm::vec3 fallback = std::abs(forward.y) > 0.9f ? glm::vec3(0.0f, 0.0f, 1.0f)
                                                                  : glm::vec3(0.0f, 1.0f, 0.0f);
            right = glm::cross(forward, fallback);
        }
        right = glm::normalize(right);
        up = glm::normalize(glm::cross(right, forward));

        // Rows map world-relative vectors into camera space. GLM is
        // column-major, so writing the transposed basis as columns gives R.
        glm::mat4 view(1.0f);
        view[0][0] = right.x;
        view[1][0] = right.y;
        view[2][0] = right.z;
        view[0][1] = up.x;
        view[1][1] = up.y;
        view[2][1] = up.z;
        view[0][2] = -forward.x;
        view[1][2] = -forward.y;
        view[2][2] = -forward.z;
        return view;
    }

    // Absolute view matrix, for callers that work in a small world where the
    // double-precision offset does not matter.
    glm::mat4 absoluteViewMatrix() const
    {
        return glm::lookAt(glm::vec3(m_position), glm::vec3(m_target), glm::vec3(m_up));
    }

    glm::mat4 projectionMatrix() const
    {
        return glm::perspective(fovRadians, aspectRatio, nearPlane, farPlane);
    }

    // Camera-relative view-projection (D-13): the translation is subtracted in
    // double precision first, then converted, so precision is preserved far
    // from the origin.
    glm::mat4 viewProjectionMatrix() const
    {
        return projectionMatrix() * viewMatrix();
    }

    // Converts a world-space point to camera-relative float space.
    glm::vec3 relativeToCamera(const glm::dvec3& worldPoint) const
    {
        const glm::dvec3 relative = worldPoint - m_position;
        return glm::vec3(static_cast<float>(relative.x), static_cast<float>(relative.y),
                         static_cast<float>(relative.z));
    }

    // Camera-relative model matrix (D-13): translates the model by the negative
    // camera position in double precision before converting to float, then
    // applies the model's rotation/scale. Use this with viewMatrix(), not with
    // worldMatrix(), or the camera offset is applied twice.
    glm::mat4 relativeModelMatrix(const glm::mat4& worldMatrix,
                                  const glm::dvec3& worldPosition) const
    {
        glm::mat4 relative = worldMatrix;
        const glm::dvec3 offset = worldPosition - m_position;
        relative[3][0] = static_cast<float>(offset.x);
        relative[3][1] = static_cast<float>(offset.y);
        relative[3][2] = static_cast<float>(offset.z);
        relative[3][3] = 1.0f;
        return relative;
    }

    // Update aspect from a resized drawable (M1-10).
    void setViewportSize(std::uint32_t width, std::uint32_t height)
    {
        if (height != 0) {
            aspectRatio = static_cast<float>(width) / static_cast<float>(height);
        }
    }

private:
    glm::dvec3 m_position{0.0, 0.0, 3.0};
    glm::dvec3 m_target{0.0, 0.0, 0.0};
    glm::dvec3 m_up{0.0, 1.0, 0.0};
};

} // namespace ge
