// engine/include/graphics/Shader.h
// Shader (PR-07): move-only program wrapper. Compilation, linking and uniform
// upload round-trip through the engine GL loader. Failures are deterministic:
// construction from bad sources throws std::runtime_error carrying the GL
// info log (PR-18 diagnostics).
#pragma once

#include <glm/glm.hpp>

#include <cstdint>
#include <string>

namespace ge
{

class Shader
{
public:
    Shader() = default;
    // Compiles and links from in-memory sources; throws with the info log on
    // failure.
    Shader(const std::string& vertexSource, const std::string& fragmentSource);
    ~Shader();

    Shader(const Shader&) = delete;
    Shader& operator=(const Shader&) = delete;
    Shader(Shader&& other) noexcept;
    Shader& operator=(Shader&& other) noexcept;

    bool valid() const
    {
        return m_program != 0;
    }
    std::uint32_t handle() const
    {
        return m_program;
    }

    void bind() const;
    static void unbind();

    // Uniform helpers; no-op with a diagnostic when the uniform does not
    // exist (GL returns -1, which the loader handles).
    void setMat4(const std::string& name, const glm::mat4& matrix) const;
    void setInt(const std::string& name, int value) const;
    void setFloat(const std::string& name, float value) const;
    void setVec3(const std::string& name, const glm::vec3& value) const;
    void setVec4(const std::string& name, const glm::vec4& value) const;

private:
    void destroy() noexcept;

    std::uint32_t m_program = 0;
};

} // namespace ge
