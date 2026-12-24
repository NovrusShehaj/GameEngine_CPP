// tests/gl_context_tests.cpp
// Real-context tests (M1-08, M1-09, M1-14).
//
// These run against a live driver (Mesa llvmpipe in CI). They issue real GL
// calls, so they catch the class of defect the mock backend cannot: a context
// that cannot be created at the requested version, a draw that produces
// nothing, and an error flag that is never queried.
#include "gl_context_support.h"

#include "graphics/RenderCommand.h"
#include "graphics/Shader.h"
#include "graphics/Texture2D.h"
#include "graphics/VertexArray.h"
#include "graphics/gl_enums.h"
#include "graphics/gl_loader.h"

#include <glm/glm.hpp>

#include <cstdio>
#include <vector>

using namespace ge;

namespace
{

const char* kVertexShader = R"(#version 330 core
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec2 aUV;
out vec2 vUV;
void main() {
    vUV = aUV;
    gl_Position = vec4(aPosition, 1.0);
}
)";

// Flat colour chosen to be unambiguous when read back.
const char* kFragmentShader = R"(#version 330 core
in vec2 vUV;
out vec4 FragColor;
void main() {
    FragColor = vec4(1.0, 0.0, 0.0, 1.0);
}
)";

// A unit quad in clip space, two triangles.
struct Quad {
    static constexpr std::size_t kFloatCount = 20;
    static constexpr std::size_t kIndexCount = 6;
    static const float* vertices()
    {
        static const float data[kFloatCount] = {
            -1.0f, -1.0f, 0.0f, 0.0f, 0.0f, 1.0f,  -1.0f, 0.0f, 1.0f, 0.0f,
            1.0f,  1.0f,  0.0f, 1.0f, 1.0f, -1.0f, 1.0f,  0.0f, 0.0f, 1.0f,
        };
        return data;
    }
    static const std::uint32_t* indices()
    {
        static const std::uint32_t data[kIndexCount] = {0, 1, 2, 0, 2, 3};
        return data;
    }
};

// M1-14: offscreen render target for golden-image tests.
//
// A hidden window's default framebuffer has no reliable back buffer to read
// from on all drivers, so tests render into a framebuffer object instead. This
// is also the shape the real golden-image suite (M3) will use.
class OffscreenTarget
{
public:
    OffscreenTarget(std::uint32_t width, std::uint32_t height) : m_width(width), m_height(height)
    {
        gl::GenFramebuffers(1, &m_framebuffer);
        gl::BindFramebuffer(gl::GL_FRAMEBUFFER, m_framebuffer);

        gl::GenTextures(1, &m_colour);
        gl::BindTexture(gl::GL_TEXTURE_2D, m_colour);
        gl::TexImage2D(gl::GL_TEXTURE_2D, 0, static_cast<int>(gl::GL_RGBA8),
                       static_cast<int>(width), static_cast<int>(height), 0, gl::GL_RGBA,
                       gl::GL_UNSIGNED_BYTE, nullptr);
        gl::TexParameteri(gl::GL_TEXTURE_2D, gl::GL_TEXTURE_MIN_FILTER,
                          static_cast<int>(gl::GL_NEAREST));
        gl::TexParameteri(gl::GL_TEXTURE_2D, gl::GL_TEXTURE_MAG_FILTER,
                          static_cast<int>(gl::GL_NEAREST));
        gl::FramebufferTexture2D(gl::GL_FRAMEBUFFER, gl::GL_COLOR_ATTACHMENT0, gl::GL_TEXTURE_2D,
                                 m_colour, 0);

        gl::GenRenderbuffers(1, &m_depth);
        gl::BindRenderbuffer(gl::GL_RENDERBUFFER, m_depth);
        gl::RenderbufferStorage(gl::GL_RENDERBUFFER, gl::GL_DEPTH_COMPONENT24,
                                static_cast<int>(width), static_cast<int>(height));
        gl::FramebufferRenderbuffer(gl::GL_FRAMEBUFFER, gl::GL_DEPTH_ATTACHMENT,
                                    gl::GL_RENDERBUFFER, m_depth);

        m_complete = gl::CheckFramebufferStatus(gl::GL_FRAMEBUFFER) == gl::GL_FRAMEBUFFER_COMPLETE;
        gl::BindFramebuffer(gl::GL_FRAMEBUFFER, 0);
        gl::BindRenderbuffer(gl::GL_RENDERBUFFER, 0);
        gl::BindTexture(gl::GL_TEXTURE_2D, 0);
    }

    ~OffscreenTarget()
    {
        if (m_depth != 0) {
            gl::DeleteRenderbuffers(1, &m_depth);
        }
        if (m_colour != 0) {
            gl::DeleteTextures(1, &m_colour);
        }
        if (m_framebuffer != 0) {
            gl::DeleteFramebuffers(1, &m_framebuffer);
        }
    }

    OffscreenTarget(const OffscreenTarget&) = delete;
    OffscreenTarget& operator=(const OffscreenTarget&) = delete;
    OffscreenTarget(OffscreenTarget&&) = delete;
    OffscreenTarget& operator=(OffscreenTarget&&) = delete;

    bool complete() const
    {
        return m_complete;
    }

    void bind()
    {
        gl::BindFramebuffer(gl::GL_FRAMEBUFFER, m_framebuffer);
        gl::Viewport(0, 0, static_cast<int>(m_width), static_cast<int>(m_height));
    }

    static void unbind()
    {
        gl::BindFramebuffer(gl::GL_FRAMEBUFFER, 0);
    }

    std::vector<std::uint8_t> readPixels() const
    {
        std::vector<std::uint8_t> pixels(static_cast<std::size_t>(m_width) * m_height * 4);
        gl::BindFramebuffer(gl::GL_FRAMEBUFFER, m_framebuffer);
        gl::PixelStoreiPackAlignment(1);
        gl::ReadPixels(0, 0, static_cast<int>(m_width), static_cast<int>(m_height), gl::GL_RGBA,
                       gl::GL_UNSIGNED_BYTE, pixels.data());
        gl::Finish();
        gl::BindFramebuffer(gl::GL_FRAMEBUFFER, 0);
        return pixels;
    }

    std::size_t centreOffset() const
    {
        return (static_cast<std::size_t>(m_height) / 2 * m_width + m_width / 2) * 4;
    }

private:
    std::uint32_t m_width = 0;
    std::uint32_t m_height = 0;
    std::uint32_t m_framebuffer = 0;
    std::uint32_t m_colour = 0;
    std::uint32_t m_depth = 0;
    bool m_complete = false;
};

} // namespace

// M1-08: a 3.3 core context must be creatable. If the engine still asked for
// 4.3, this environment (llvmpipe caps below that on some configurations)
// would fail here instead of in a user's hands.
TEST_CASE("a real 3.3 core context is available (M1-08)")
{
    CHECK(ge_test::hasContext());
    CHECK(gl::isLoaded());

    const auto* version = reinterpret_cast<const char*>(gl::GetString(gl::GL_VERSION));
    CHECK(version != nullptr);
    if (version != nullptr) {
        std::printf("  GL_VERSION: %s\n", version);
    }

    // The loader's entry points must all resolve against a real driver.
    int major = 0;
    gl::GetIntegerv(0x821B, &major); // GL_MAJOR_VERSION
    CHECK(major >= 3);
}

TEST_CASE("a clear produces the requested colour (M1-14)")
{
    OffscreenTarget target(ge_test::targetWidth(), ge_test::targetHeight());
    CHECK(target.complete());
    if (!target.complete()) {
        return;
    }

    target.bind();
    RenderCommand::setClearColor(glm::vec4(0.0f, 1.0f, 0.0f, 1.0f));
    RenderCommand::clear();
    const auto pixels = target.readPixels();
    OffscreenTarget::unbind();

    CHECK(pixels.size() >= 4);
    if (pixels.size() < 4) {
        return;
    }
    const std::size_t centre = target.centreOffset();
    // The clear colour must actually reach the attachment.
    CHECK(pixels[centre + 1] > 200); // green channel
    CHECK(pixels[centre + 0] < 60);  // red channel
}

TEST_CASE("a shader compiles and links on a real driver (M1-14)")
{
    Shader shader(kVertexShader, kFragmentShader);
    CHECK(shader.valid());
    shader.bind();
    shader.setFloat("uUnused", 1.0f); // absent uniform must be harmless
    Shader::unbind();
}

TEST_CASE("a textured quad draws into the framebuffer (M1-14)")
{
    OffscreenTarget target(ge_test::targetWidth(), ge_test::targetHeight());
    CHECK(target.complete());
    if (!target.complete()) {
        return;
    }

    Shader shader(kVertexShader, kFragmentShader);
    CHECK(shader.valid());

    VertexArray quad(Quad::vertices(), Quad::kFloatCount, {{3, false}, {2, false}}, Quad::indices(),
                     Quad::kIndexCount);
    CHECK(quad.valid());
    CHECK(quad.vertexCount() == 4);
    CHECK(quad.indexCount() == 6);

    target.bind();
    RenderCommand::setClearColor(glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));
    RenderCommand::clear();
    RenderCommand::setDepthTest(false);

    shader.bind();
    RenderCommand::drawIndexed(quad);
    const auto pixels = target.readPixels();

    RenderCommand::setDepthTest(true);
    OffscreenTarget::unbind();

    CHECK(pixels.size() >= 4);
    if (pixels.size() < 4) {
        return;
    }
    const std::size_t centre = target.centreOffset();
    // The quad covers the whole viewport and its fragment shader writes red.
    CHECK(pixels[centre + 0] > 200);
    CHECK(pixels[centre + 1] < 60);
}

// Golden-image shape for M1-14: the same scene rendered twice must produce
// identical pixels, which is the invariant the rotating-quad gate depends on.
TEST_CASE("two identical frames produce identical pixels (M1-14)")
{
    const auto width = ge_test::targetWidth();
    const auto height = ge_test::targetHeight();

    auto renderOnce = [&]() {
        OffscreenTarget target(width, height);
        target.bind();
        RenderCommand::setClearColor(glm::vec4(0.2f, 0.4f, 0.6f, 1.0f));
        RenderCommand::clear();
        return target.readPixels();
    };

    const auto first = renderOnce();
    const auto second = renderOnce();
    CHECK(first == second);
}

TEST_CASE("a texture uploads and binds on a real driver (M1-14)")
{
    const std::uint8_t pixels[4 * 4] = {
        255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255,
    };
    Texture2D texture(2, 2, pixels);
    CHECK(texture.valid());
    CHECK(texture.width() == 2);
    CHECK(texture.height() == 2);
    texture.bind(0);
    Texture2D::unbind();
}

// M1-09: an invalid enum must be reported through the loader's error path. If
// this passes with zero errors, runtime GL failures are silent again.
TEST_CASE("an invalid GL call is reported as an error (M1-09)")
{
    gl::resetErrorCount();
    gl::setErrorChecking(true);

    // GL_INVALID_ENUM on purpose: clearing with a bogus buffer bit.
    gl::Clear(0x00000001u);

    CHECK(gl::errorCount() >= 1);
    gl::setErrorChecking(false);
}
