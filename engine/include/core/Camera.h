// engine/include/core/Camera.h
// Camera (PR-11): derives view/projection from eye/target/up and viewport
// aspect. Pure value type; the scene owns camera instances, never the renderer.
#pragma once

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <cstdint>

namespace ge {

class Camera {
public:
    // Perspective parameters (radians for fov).
    float fovRadians = glm::radians(60.0f);
    float nearPlane = 0.1f;
    float farPlane = 100.0f;
    float aspectRatio = 16.0f / 9.0f;

    glm::vec3 position{0.0f, 0.0f, 3.0f};
    glm::vec3 target{0.0f, 0.0f, 0.0f};
    glm::vec3 up{0.0f, 1.0f, 0.0f};

    Camera() = default;

    Camera(glm::vec3 eye, glm::vec3 lookAt, glm::vec3 upVector, float fovRad,
           float aspect, float nearZ, float farZ)
        : fovRadians(fovRad), nearPlane(nearZ), farPlane(farZ), aspectRatio(aspect),
          position(eye), target(lookAt), up(upVector) {}

    glm::mat4 viewMatrix() const {
        return glm::lookAt(position, target, up);
    }

    glm::mat4 projectionMatrix() const {
        return glm::perspective(fovRadians, aspectRatio, nearPlane, farPlane);
    }

    glm::mat4 viewProjectionMatrix() const {
        return projectionMatrix() * viewMatrix();
    }

    // Update aspect from a resized framebuffer (PR-11 viewport awareness).
    void setViewportSize(std::uint32_t width, std::uint32_t height) {
        if (height != 0) {
            aspectRatio = static_cast<float>(width) / static_cast<float>(height);
        }
    }
};

} // namespace ge
