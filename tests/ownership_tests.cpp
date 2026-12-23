// tests/ownership_tests.cpp (PR-06)
#include "core/Scene.h"
#include "core/window.h"
#include "ecs/ECSManager.h"
#include "graphics/IndexBuffer.h"
#include "graphics/Shader.h"
#include "graphics/Texture2D.h"
#include "graphics/VertexArray.h"
#include "graphics/VertexBuffer.h"
#include "mock_gl.h"
#include "testing_framework.h"

#include <type_traits>

using namespace ge;

// PR-06: owning types must not be copyable.
static_assert(!std::is_copy_constructible_v<Window>, "Window must not be copyable");
static_assert(!std::is_copy_assignable_v<Window>, "Window must not be copy assignable");
static_assert(!std::is_copy_constructible_v<Shader>, "Shader must not be copyable");
static_assert(!std::is_copy_constructible_v<Texture2D>, "Texture2D must not be copyable");
static_assert(!std::is_copy_constructible_v<VertexBuffer>, "VertexBuffer must not be copyable");
static_assert(!std::is_copy_constructible_v<IndexBuffer>, "IndexBuffer must not be copyable");
static_assert(!std::is_copy_constructible_v<VertexArray>, "VertexArray must not be copyable");
static_assert(!std::is_copy_constructible_v<ECSManager>, "ECSManager must not be copyable");
static_assert(!std::is_copy_constructible_v<Scene>, "Scene must not be copyable");

// PR-06: GL wrappers are movable.
static_assert(std::is_move_constructible_v<Shader>, "Shader must be movable");
static_assert(std::is_move_constructible_v<Texture2D>, "Texture2D must be movable");
static_assert(std::is_move_constructible_v<VertexBuffer>, "VertexBuffer must be movable");
static_assert(std::is_nothrow_move_constructible_v<VertexBuffer>,
              "VertexBuffer move must be noexcept");
static_assert(std::is_nothrow_move_constructible_v<IndexBuffer>,
              "IndexBuffer move must be noexcept");
static_assert(std::is_nothrow_move_constructible_v<VertexArray>,
              "VertexArray move must be noexcept");

// PR-05: Entity is a value type.
static_assert(std::is_trivially_copyable_v<Entity>, "Entity must be trivially copyable");

TEST_CASE("moved-from VertexBuffer has zero handle and destroys exactly once")
{
    mockgl::install();
    {
        float data[4] = {0.f, 1.f, 2.f, 3.f};
        VertexBuffer buffer(data, sizeof(data));
        CHECK(buffer.valid());
        const auto handle = buffer.handle();

        VertexBuffer moved = std::move(buffer);
        // The test is about the moved-from state.
        // NOLINTNEXTLINE(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
        CHECK(!buffer.valid()); // moved-from: zero handle
        CHECK(buffer.handle() == 0);
        CHECK(moved.handle() == handle);
        CHECK(mockgl::liveBuffers().size() == 1); // nothing destroyed yet
    } // moved destroyed here: exactly one delete
    CHECK(mockgl::liveBuffers().empty()); // exactly-once destruction (PR-06)
}

TEST_CASE("self-move assignment is safe for GL wrappers")
{
    mockgl::install();
    float data[4] = {0.f, 0.f, 0.f, 0.f};
    VertexBuffer buffer(data, sizeof(data));
    const auto handle = buffer.handle();
    VertexBuffer& bufferRef = buffer;
    buffer = std::move(bufferRef); // self-move: must not destroy the handle
    CHECK(buffer.handle() == handle);
    CHECK(mockgl::liveBuffers().size() == 1);
}

TEST_CASE("shader move transfers ownership and releases the program")
{
    mockgl::install();
    {
        Shader shader("#version 330 core", "#version 330 core");
        CHECK(shader.valid());
        const auto handle = shader.handle();
        Shader moved = std::move(shader);
        // The test is about the moved-from state.
        // NOLINTNEXTLINE(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
        CHECK(!shader.valid());
        CHECK(moved.handle() == handle);
    }
    CHECK(mockgl::livePrograms().empty());
    CHECK(mockgl::liveShaders().empty());
}
