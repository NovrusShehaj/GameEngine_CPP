// tests/ownership_tests.cpp (PR-06, M3-01)
#include "core/Scene.h"
#include "core/job_system.h"
#include "core/window.h"
#include "ecs/ECSManager.h"
#include "rhi/rhi_device.h"
#include "testing_framework.h"

#include <type_traits>

using namespace ge;

// PR-06 / M3-01: owning engine & RHI types must not be copyable.
static_assert(!std::is_copy_constructible_v<Window>, "Window must not be copyable");
static_assert(!std::is_copy_assignable_v<Window>, "Window must not be copy assignable");
static_assert(!std::is_copy_constructible_v<ECSManager>, "ECSManager must not be copyable");
static_assert(!std::is_move_constructible_v<ECSManager>, "ECSManager must not be movable");
static_assert(!std::is_copy_constructible_v<Scene>, "Scene must not be copyable");
static_assert(!std::is_copy_constructible_v<JobSystem>, "JobSystem must not be copyable");
static_assert(!std::is_copy_constructible_v<rhi::IBuffer>, "IBuffer must not be copyable");
static_assert(!std::is_copy_constructible_v<rhi::ITexture>, "ITexture must not be copyable");
static_assert(!std::is_copy_constructible_v<rhi::IShaderProgram>,
              "IShaderProgram must not be copyable");
static_assert(!std::is_copy_constructible_v<rhi::IPipeline>, "IPipeline must not be copyable");
static_assert(!std::is_copy_constructible_v<rhi::IFramebuffer>,
              "IFramebuffer must not be copyable");

// RHI UniqueHandle wrappers are move-only and nothrow-movable.
static_assert(!std::is_copy_constructible_v<rhi::BufferHandle>,
              "BufferHandle must not be copyable");
static_assert(!std::is_copy_constructible_v<rhi::TextureHandle>,
              "TextureHandle must not be copyable");
static_assert(!std::is_copy_constructible_v<rhi::ShaderHandle>,
              "ShaderHandle must not be copyable");
static_assert(std::is_nothrow_move_constructible_v<rhi::BufferHandle>,
              "BufferHandle move must be noexcept");
static_assert(std::is_nothrow_move_constructible_v<rhi::TextureHandle>,
              "TextureHandle move must be noexcept");
static_assert(std::is_nothrow_move_constructible_v<rhi::ShaderHandle>,
              "ShaderHandle move must be noexcept");

// PR-05: Entity is a trivially copyable value type.
static_assert(std::is_trivially_copyable_v<Entity>, "Entity must be trivially copyable");

TEST_CASE("moved-from RHI BufferHandle has zero handle and destroys exactly once")
{
    rhi::MockDeviceState state{};
    auto device = rhi::createMockDevice(&state);
    {
        float data[4] = {0.f, 1.f, 2.f, 3.f};
        rhi::BufferDesc desc{sizeof(data), rhi::BufferUsage::Vertex, rhi::MemoryAccess::GpuOnly,
                             "TestVB"};
        rhi::BufferHandle buffer(device->createBuffer(desc, data));
        CHECK(buffer.valid());
        const auto handle = buffer.handle();

        rhi::BufferHandle moved = std::move(buffer);
        CHECK(!buffer.valid()); // NOLINT(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
        CHECK(buffer.handle() ==
              0); // NOLINT(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
        CHECK(moved.handle() == handle);
        CHECK(state.liveBuffers == 1);
    }
    CHECK(state.liveBuffers == 0);
}

TEST_CASE("self-move assignment is safe for RHI handles")
{
    rhi::MockDeviceState state{};
    auto device = rhi::createMockDevice(&state);
    float data[4] = {0.f, 0.f, 0.f, 0.f};
    rhi::BufferDesc desc{sizeof(data), rhi::BufferUsage::Vertex, rhi::MemoryAccess::GpuOnly,
                         "SelfMoveVB"};
    rhi::BufferHandle buffer(device->createBuffer(desc, data));
    const auto handle = buffer.handle();
    rhi::BufferHandle& ref = buffer;
    buffer = std::move(ref);
    CHECK(buffer.handle() == handle);
    CHECK(state.liveBuffers == 1);
}

TEST_CASE("shader handle move transfers ownership and releases the program")
{
    rhi::MockDeviceState state{};
    auto device = rhi::createMockDevice(&state);
    {
        rhi::ShaderProgramDesc sd;
        sd.vertexSource = "#version 460 core\nvoid main() {}";
        sd.fragmentSource = "#version 460 core\nvoid main() {}";
        sd.debugName = "MoveShader";
        rhi::ShaderHandle shader(device->createShaderProgram(sd));
        CHECK(shader.valid());
        const auto handle = shader.handle();
        rhi::ShaderHandle moved = std::move(shader);
        CHECK(!shader.valid()); // NOLINT(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
        CHECK(moved.handle() == handle);
        CHECK(state.liveShaders == 1);
    }
    CHECK(state.liveShaders == 0);
}
