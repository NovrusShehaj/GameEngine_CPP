// tests/render_smoke_tests.cpp (PR-07)
#include "graphics/RenderCommand.h"
#include "graphics/Shader.h"
#include "graphics/Texture2D.h"
#include "graphics/VertexArray.h"
#include "graphics/gl_loader.h"
#include "graphics/renderer.h"
#include "mock_gl.h"
#include "testing_framework.h"

#include <stdexcept>

using namespace ge;

TEST_CASE("gl loader resolves through a proc resolver")
{
    mockgl::install();
    CHECK(gl::isLoaded());
    // A null resolver fails deterministically (PR-03/07: no silent continue).
    bool ok = gl::loadGL(nullptr);
    CHECK(!ok);
}

TEST_CASE("shader compiles, links and uniforms round-trip")
{
    mockgl::install();
    Shader shader("vertex source", "fragment source");
    CHECK(shader.valid());
    shader.bind();
    shader.setFloat("uValue", 1.0f);
    shader.setMat4("uMatrix", glm::mat4(1.0f));
    Shader::unbind();
    CHECK(mockgl::log().count("glUniformMatrix4fv") == 1);
}

TEST_CASE("shader creation failure is a deterministic exception")
{
    mockgl::install();
    mockgl::failNextShaderCompile() = true;
    bool threw = false;
    try {
        Shader shader("bad", "source");
        (void)shader;
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
    CHECK(mockgl::liveShaders().empty()); // failed construction cleaned up
}

TEST_CASE("shader link failure is a deterministic exception")
{
    mockgl::install();
    mockgl::failNextLink() = true;
    bool threw = false;
    try {
        Shader shader("vertex", "fragment");
        (void)shader;
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
}

TEST_CASE("texture upload validates bounds")
{
    mockgl::install();
    // Too large (PR-20 bound).
    bool threw = false;
    try {
        Texture2D huge(Texture2D::kMaxDimension + 1, 1, nullptr);
        (void)huge;
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);

    // Valid 2x2 RGBA upload.
    const std::uint8_t pixels[2 * 2 * 4] = {};
    Texture2D texture(2, 2, pixels);
    CHECK(texture.valid());
    CHECK(texture.width() == 2);
    CHECK(texture.height() == 2);
    CHECK(mockgl::log().count("glTexImage2D") == 1);
}

TEST_CASE("vertex array validates layout and derives stride")
{
    mockgl::install();
    const float vertices[8] = {0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f};
    const std::uint32_t indices[6] = {0, 1, 2, 0, 2, 3};

    // Mismatched layout (floatCount not divisible by stride) throws.
    bool threw = false;
    try {
        VertexArray bad(vertices, 7, {{2, false}}, indices, 6);
        (void)bad;
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);

    VertexArray array(vertices, 8, {{3, false}, {1, false}}, indices, 6);
    CHECK(array.valid());
    CHECK(array.vertexCount() == 2); // 8 floats / 4 components per vertex
    CHECK(array.indexCount() == 6);
}

TEST_CASE("render command draws indexed with recorded calls")
{
    mockgl::install();
    const float vertices[8] = {0.f, 0.f, 1.f, 0.f, 0.f, 1.f, 1.f, 1.f};
    const std::uint32_t indices[6] = {0, 1, 2, 0, 2, 3};
    VertexArray array(vertices, 8, {{2, false}}, indices, 6);

    RenderCommand::setClearColor(glm::vec4(0.f, 0.f, 0.f, 1.f));
    RenderCommand::clear();
    RenderCommand::setViewport(0, 0, 1280, 720);
    RenderCommand::drawIndexed(array);

    CHECK(mockgl::log().count("glClearColor") == 1);
    CHECK(mockgl::log().count("glClear") == 1);
    CHECK(mockgl::log().count("glDrawElements count=6") == 1);
}

TEST_CASE("renderer facade rejects invalid draw inputs")
{
    mockgl::install();
    CHECK(Renderer::init()); // mock loader is loaded, so init succeeds

    const float vertices[8] = {0.f, 0.f, 1.f, 0.f, 0.f, 1.f, 1.f, 1.f};
    const std::uint32_t indices[6] = {0, 1, 2, 0, 2, 3};
    VertexArray array(vertices, 8, {{2, false}}, indices, 6);
    Shader shader("v", "f");

    // Valid submit records a draw.
    Renderer::submit(shader, array, glm::mat4(1.0f), glm::mat4(1.0f));
    CHECK(mockgl::log().count("glDrawElements count=6") == 1);

    // Invalid (moved-from) shader is rejected without a draw.
    Shader movedFrom = std::move(shader);
    const auto before = mockgl::log().entries.size();
    // Submitting the moved-from shader is the point of the test.
    // NOLINTNEXTLINE(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
    Renderer::submit(shader, array, glm::mat4(1.0f), glm::mat4(1.0f));
    CHECK(mockgl::log().entries.size() == before); // no new GL calls
    (void)movedFrom;
}
