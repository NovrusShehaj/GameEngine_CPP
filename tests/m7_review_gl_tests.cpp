// tests/m7_review_gl_tests.cpp
// Regressions found in review of the M7 branch that need a real GL 4.6
// context: GPU Hi-Z occlusion culling.
#include "gl_context_support.h"
#include "render/gpu_driven.h"
#include "render/shader_system.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <vector>

using namespace ge;

TEST_CASE("the Hi-Z compute culler marks a box behind the occluder hidden on the GPU")
{
    rhi::IDevice& dev = ge_test::device();
    render::ShaderSystem shaders(dev);
    render::HiZCuller culler(dev, shaders);

    // A Hi-Z surface whose nearest occluder is at depth 0.3 everywhere.
    constexpr std::uint32_t kSize = 8;
    const std::vector<float> depth(std::size_t{kSize} * kSize, 0.3f);
    rhi::TextureDesc depthDesc;
    depthDesc.format = rhi::TextureFormat::R32F;
    depthDesc.width = kSize;
    depthDesc.height = kSize;
    depthDesc.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::Storage;
    depthDesc.debugName = "ReviewHiZ";
    auto hiZ = dev.createTexture(depthDesc, depth.data(), depth.size() * sizeof(float));
    REQUIRE(hiZ != nullptr);

    // Identity view-projection, so NDC is world space. Box 0 is in front of
    // the occluder (depth 0.1..0.2), box 1 behind it (depth 0.6..0.7).
    const std::vector<glm::vec4> bounds = {
        {-0.5f, -0.5f, -0.8f, 0.0f},
        {0.5f, 0.5f, -0.6f, 0.0f},
        {-0.5f, -0.5f, 0.2f, 0.0f},
        {0.5f, 0.5f, 0.4f, 0.0f},
    };
    rhi::BufferDesc boundsDesc;
    boundsDesc.size = bounds.size() * sizeof(glm::vec4);
    boundsDesc.usage = rhi::BufferUsage::Storage;
    boundsDesc.debugName = "ReviewBounds";
    auto boundsBuffer = dev.createBuffer(boundsDesc, bounds.data());
    const std::vector<std::uint32_t> unset = {7u, 7u};
    rhi::BufferDesc visibilityDesc;
    visibilityDesc.size = unset.size() * sizeof(std::uint32_t);
    visibilityDesc.usage = rhi::BufferUsage::Storage;
    visibilityDesc.debugName = "ReviewVisibility";
    auto visibility = dev.createBuffer(visibilityDesc, unset.data());
    REQUIRE(boundsBuffer != nullptr);
    REQUIRE(visibility != nullptr);

    culler.dispatch(dev.immediateCommandList(), hiZ.get(), boundsBuffer.get(), visibility.get(), 2,
                    glm::mat4(1.0f));
    dev.finish();
    std::vector<std::uint32_t> flags(2, 99u);
    visibility->download(0, flags.size() * sizeof(std::uint32_t), flags.data());
    CHECK(flags[0] == 1u); // in front: visible
    CHECK(flags[1] == 0u); // behind: occluded
}
