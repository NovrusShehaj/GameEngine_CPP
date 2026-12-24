// engine/include/rhi/rhi_device.h
// RHI Device factory and resource-creation interface (M3-01, D-02, D-03, D-04).
#pragma once

#include "rhi/rhi_command_list.h"
#include "rhi/rhi_resources.h"
#include "rhi/rhi_types.h"

#include <cstdint>
#include <memory>
#include <vector>

namespace ge::rhi
{

using ProcAddressFn = void* (*)(const char* name);

struct DeviceConfig {
    bool enableDebugCallback = true;
    bool enableErrorChecking = false;
};

class IDevice
{
public:
    virtual ~IDevice() = default;
    IDevice(const IDevice&) = delete;
    IDevice& operator=(const IDevice&) = delete;
    IDevice(IDevice&&) = delete;
    IDevice& operator=(IDevice&&) = delete;

    virtual BackendType backend() const noexcept = 0;
    virtual const DeviceCapabilities& capabilities() const noexcept = 0;

    // Resource creation
    virtual std::shared_ptr<IBuffer> createBuffer(const BufferDesc& desc,
                                                  const void* initialData = nullptr) = 0;
    virtual std::shared_ptr<ITexture> createTexture(const TextureDesc& desc,
                                                    const void* initialData = nullptr,
                                                    std::size_t initialByteSize = 0) = 0;
    virtual std::shared_ptr<ISampler> createSampler(const SamplerDesc& desc) = 0;
    virtual std::shared_ptr<IShaderProgram> createShaderProgram(const ShaderProgramDesc& desc) = 0;
    virtual std::shared_ptr<IPipeline> createGraphicsPipeline(const GraphicsPipelineDesc& desc) = 0;
    virtual std::shared_ptr<IPipeline> createComputePipeline(const ComputePipelineDesc& desc) = 0;
    virtual std::shared_ptr<IFramebuffer> createFramebuffer(const FramebufferDesc& desc) = 0;
    virtual std::shared_ptr<ITimerQuery> createTimerQuery(const std::string& debugName = {}) = 0;

    // Immediate command list for the owning render thread
    virtual ICommandList& immediateCommandList() = 0;

    // Reads RGBA8 pixels from the default backbuffer (width x height).
    virtual std::vector<std::uint8_t> readDefaultFramebufferRGBA8(std::uint32_t width,
                                                                  std::uint32_t height) const = 0;

    virtual void finish() = 0;

    // State cache metrics & reset
    virtual StateCacheStats stateCacheStats() const noexcept = 0;
    virtual void resetStateCacheStats() noexcept = 0;
    virtual void invalidateStateCache() noexcept = 0;

    // Debug / GL error tracking (M1-09, M3-01, M3-10 soak gate)
    virtual void setErrorChecking(bool enabled) noexcept = 0;
    virtual bool errorCheckingEnabled() const noexcept = 0;
    virtual std::uint64_t debugErrorCount() const noexcept = 0;
    virtual void resetDebugErrorCount() noexcept = 0;

    // Deliberately triggers a backend API error to verify error reporting in tests
    // without exposing raw backend symbols outside rhi/gl46.
    virtual void injectInvalidApiCallForTesting() = 0;

protected:
    IDevice() = default;
};

// Creates the OpenGL 4.6 Core RHI device using generated glad (`rhi/gl46`).
// Throws std::runtime_error if proc resolution fails or context < 4.6 Core.
std::unique_ptr<IDevice> createGl46Device(ProcAddressFn getProc, const DeviceConfig& config = {});

// Deterministic CPU-only mock RHI device for headless/CPU unit tests.
struct MockDeviceState {
    std::size_t liveBuffers = 0;
    std::size_t liveTextures = 0;
    std::size_t liveSamplers = 0;
    std::size_t liveShaders = 0;
    std::size_t livePipelines = 0;
    std::size_t liveFramebuffers = 0;
    std::uint64_t drawCalls = 0;
    std::uint64_t drawnInstances = 0;
    std::uint64_t computeDispatches = 0;
    bool failNextShaderCompile = false;
    bool failNextShaderLink = false;
    std::vector<std::string> recordedCommands;
    // Values passed to setUniformFloat / setUniformMat4 (valid locations only),
    // in call order.
    std::vector<float> uniformFloats;
    std::vector<glm::mat4> uniformMat4s;
};

std::unique_ptr<IDevice> createMockDevice(MockDeviceState* sharedState = nullptr);

} // namespace ge::rhi
