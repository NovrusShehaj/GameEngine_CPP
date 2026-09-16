// engine/src/graphics/Shader.cpp (PR-07/18)
#include "graphics/Shader.h"
#include "graphics/gl_enums.h"
#include "graphics/gl_loader.h"
#include "core/log.h"

#include <glm/gtc/type_ptr.hpp>

#include <stdexcept>

namespace ge {

namespace {
std::uint32_t compileOne(std::uint32_t type, const std::string& source,
                         const std::string& label) {
    const std::uint32_t shader = gl::CreateShader(type);
    if (shader == 0) {
        throw std::runtime_error("Shader: " + label + " shader creation failed");
    }
    gl::ShaderSource(shader, source.c_str());
    gl::CompileShader(shader);

    int ok = 0;
    gl::GetShaderiv(shader, gl::GL_COMPILE_STATUS, &ok);
    if (ok == 0) {
        char log[1024];
        int length = 0;
        gl::GetShaderInfoLog(shader, static_cast<int>(sizeof(log)), &length, log);
        gl::DeleteShader(shader);
        throw std::runtime_error("Shader: " + label +
                                 " compilation failed: " +
                                 std::string(log, length > 0 ? static_cast<std::size_t>(length) : 0));
    }
    return shader;
}
} // namespace

Shader::Shader(const std::string& vertexSource, const std::string& fragmentSource) {
    const std::uint32_t vertex = compileOne(gl::GL_VERTEX_SHADER, vertexSource, "vertex");
    std::uint32_t fragment = 0;
    try {
        fragment = compileOne(gl::GL_FRAGMENT_SHADER, fragmentSource, "fragment");
    } catch (...) {
        gl::DeleteShader(vertex);
        throw; // strong construction cleanup (PR-06)
    }

    m_program = gl::CreateProgram();
    if (m_program == 0) {
        gl::DeleteShader(vertex);
        gl::DeleteShader(fragment);
        throw std::runtime_error("Shader: program creation failed");
    }
    gl::AttachShader(m_program, vertex);
    gl::AttachShader(m_program, fragment);
    gl::LinkProgram(m_program);

    // Shaders can be deleted once attached; keep cleanup deterministic either
    // way so failure paths release exactly what was created.
    gl::DeleteShader(vertex);
    gl::DeleteShader(fragment);

    int ok = 0;
    gl::GetProgramiv(m_program, gl::GL_LINK_STATUS, &ok);
    if (ok == 0) {
        char log[1024];
        int length = 0;
        gl::GetProgramInfoLog(m_program, static_cast<int>(sizeof(log)), &length, log);
        const std::string message(log, length > 0 ? static_cast<std::size_t>(length) : 0);
        gl::DeleteProgram(m_program);
        m_program = 0;
        throw std::runtime_error("Shader: link failed: " + message);
    }
}

Shader::~Shader() { destroy(); }

Shader::Shader(Shader&& other) noexcept : m_program(other.m_program) {
    other.m_program = 0;
}

Shader& Shader::operator=(Shader&& other) noexcept {
    if (this != &other) {
        destroy();
        m_program = other.m_program;
        other.m_program = 0;
    }
    return *this;
}

void Shader::bind() const {
    if (m_program != 0) {
        gl::UseProgram(m_program);
    }
}

void Shader::unbind() { gl::UseProgram(0); }

void Shader::setMat4(const std::string& name, const glm::mat4& matrix) const {
    gl::UniformMatrix4fv(gl::GetUniformLocation(m_program, name.c_str()), 1, false,
                         glm::value_ptr(matrix));
}

void Shader::setInt(const std::string& name, int value) const {
    gl::Uniform1i(gl::GetUniformLocation(m_program, name.c_str()), value);
}

void Shader::setFloat(const std::string& name, float value) const {
    gl::Uniform1f(gl::GetUniformLocation(m_program, name.c_str()), value);
}

void Shader::setVec3(const std::string& name, const glm::vec3& value) const {
    gl::Uniform3f(gl::GetUniformLocation(m_program, name.c_str()), value.x, value.y,
                  value.z);
}

void Shader::setVec4(const std::string& name, const glm::vec4& value) const {
    gl::Uniform4f(gl::GetUniformLocation(m_program, name.c_str()), value.x, value.y,
                  value.z, value.w);
}

void Shader::destroy() noexcept {
    if (m_program != 0) {
        gl::DeleteProgram(m_program);
        m_program = 0;
    }
}

} // namespace ge
