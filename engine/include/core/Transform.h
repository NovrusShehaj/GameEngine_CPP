// engine/include/core/Transform.h
// Transform (PR-11): position/rotation/scale with parent composition. Rotations
// are yaw/pitch/roll in radians, applied in engine-default order (X, then Y,
// then Z: pitch, yaw, roll) when composing the local matrix. GLM is the math
// library; there is no custom math code.
#pragma once

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <vector>

namespace ge {

class Transform {
public:
    glm::vec3 position{0.0f, 0.0f, 0.0f};
    glm::vec3 rotation{0.0f, 0.0f, 0.0f}; // radians: x=pitch, y=yaw, z=roll
    glm::vec3 scale{1.0f, 1.0f, 1.0f};

    Transform() = default;

    explicit Transform(const glm::vec3& pos) : position(pos) {}

    Transform(const glm::vec3& pos, const glm::vec3& rot, const glm::vec3& scl)
        : position(pos), rotation(rot), scale(scl) {}

    // Local (parent-relative) model matrix.
    glm::mat4 localMatrix() const {
        glm::mat4 m = glm::mat4(1.0f);
        m = glm::translate(m, position);
        m = glm::rotate(m, rotation.x, glm::vec3(1.0f, 0.0f, 0.0f));
        m = glm::rotate(m, rotation.y, glm::vec3(0.0f, 1.0f, 0.0f));
        m = glm::rotate(m, rotation.z, glm::vec3(0.0f, 0.0f, 1.0f));
        m = glm::scale(m, scale);
        return m;
    }

    // World matrix: composes parents first (root-most first). Handles
    // arbitrarily deep hierarchies; cycles are undefined behavior in M1 (the
    // scene prevents them when parents are set through Scene).
    glm::mat4 worldMatrix(const std::vector<const Transform*>& parentChain) const {
        glm::mat4 m = localMatrix();
        // Apply parents from immediate parent upward so the closest ancestor
        // is applied last (T_parent * T_local composition).
        for (auto it = parentChain.rbegin(); it != parentChain.rend(); ++it) {
            m = (*it)->localMatrix() * m;
        }
        return m;
    }
};

} // namespace ge
