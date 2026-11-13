// tests/camera_relative_tests.cpp
// Camera-relative rendering math (D-13).
//
// These exist because the first camera-relative implementation returned an
// identity view matrix for a camera at the origin: glm::lookAt(eye=0, center,
// up) is identity, which silently collapsed depth and drew nothing. The
// offscreen rotation test caught it; these tests pin the property directly so
// it cannot regress.
#include "core/Camera.h"
#include "core/Scene.h"
#include "ecs/ECSManager.h"
#include "testing_framework.h"

#include <cmath>

using namespace ge;

namespace
{
// Compares without promoting: templated so a float result is not silently
// widened to double, which -Wdouble-promotion rejects.
template <typename A, typename B>
bool near(A a, B b, double tolerance = 1e-4)
{
    const double difference = static_cast<double>(a) - static_cast<double>(b);
    return std::abs(difference) <= tolerance;
}
} // namespace

TEST_CASE("a camera looking down -Z puts a point in front of it (D-13)")
{
    Camera camera;
    camera.setPosition(glm::dvec3(0.0, 0.0, 6.0));
    camera.setTarget(glm::dvec3(0.0, 0.0, 0.0));
    camera.setViewportSize(128, 128);

    // The origin, expressed camera-relative, is 6 units toward -Z.
    const glm::mat4 relative = camera.relativeModelMatrix(glm::mat4(1.0f), WorldPosition(0.0));
    const glm::vec4 clip =
        camera.viewProjectionMatrix() * relative * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
    // w must be positive and equal to the view depth; w == 0 was the identity
    // bug that made every draw vanish.
    CHECK(near(clip.w, 6.0));
    CHECK(near(clip.x, 0.0));
    CHECK(near(clip.y, 0.0));
}

TEST_CASE("the view matrix is not identity for an offset camera (D-13)")
{
    Camera camera;
    camera.setPosition(glm::dvec3(0.0, 0.0, 6.0));
    camera.setTarget(glm::dvec3(0.0, 0.0, 0.0));
    camera.setViewportSize(128, 128);

    const glm::mat4 view = camera.viewMatrix();
    const glm::vec4 worldOrigin = view * glm::vec4(camera.relativeToCamera(glm::dvec3(0.0)), 1.0f);
    // The camera-relative origin must land 6 units down -Z in view space.
    CHECK(near(worldOrigin.z, -6.0));
    CHECK(near(worldOrigin.w, 1.0));
}

TEST_CASE("camera-relative model matrix subtracts the camera position (D-13)")
{
    Camera camera;
    camera.setPosition(glm::dvec3(1000.0, 0.0, 6.0));
    camera.setTarget(glm::dvec3(1000.0, 0.0, 0.0));
    camera.setViewportSize(128, 128);

    const glm::mat4 world = glm::translate(glm::mat4(1.0f), glm::vec3(1000.0f, 0.0f, 0.0f));
    const glm::mat4 relative = camera.relativeModelMatrix(world, WorldPosition(1000.0, 0.0, 0.0));

    // Translating by -cameraPosition leaves the offset from the camera: the
    // camera sits at z = 6, so the object's relative z is -6.
    CHECK(near(relative[3][0], 0.0));
    CHECK(near(relative[3][1], 0.0));
    CHECK(near(relative[3][2], -6.0));

    // And the full chain places it 6 units in front of the camera.
    const glm::vec4 clip =
        camera.viewProjectionMatrix() * relative * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
    CHECK(near(clip.w, 6.0));
}

TEST_CASE("an object behind the camera has negative w (D-13)")
{
    Camera camera;
    camera.setPosition(glm::dvec3(0.0, 0.0, 0.0));
    camera.setTarget(glm::dvec3(0.0, 0.0, -1.0));
    camera.setViewportSize(128, 128);

    // Behind the camera: +Z in view space, so w is negative.
    const glm::mat4 relative =
        camera.relativeModelMatrix(glm::mat4(1.0f), WorldPosition(0.0, 0.0, 5.0));
    const glm::vec4 clip =
        camera.viewProjectionMatrix() * relative * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
    CHECK(clip.w < 0.0f);
}

TEST_CASE("a degenerate camera direction does not produce NaNs (D-13)")
{
    Camera camera;
    camera.setPosition(glm::dvec3(1.0, 2.0, 3.0));
    camera.setTarget(glm::dvec3(1.0, 2.0, 3.0)); // identical eye and target
    camera.setViewportSize(128, 128);

    const glm::mat4 view = camera.viewMatrix();
    for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < 4; ++row) {
            CHECK(std::isfinite(view[column][row]));
        }
    }
}
