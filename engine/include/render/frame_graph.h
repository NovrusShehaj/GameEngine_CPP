// engine/include/render/frame_graph.h
// M3-04 FrameGraph:
//  - Declarative render/compute passes with explicit texture & buffer dependencies
//  - Automatic dead-pass culling and topological execution ordering
//  - Transient resource lifetime computation ([firstPass, lastPass]) with
//    descriptor-keyed pooling/aliasing across non-overlapping passes
//  - Per-pass GPU (ITimerQuery) and CPU (steady_clock) timing telemetry +
//    RenderDoc KHR_debug pass scopes
#pragma once

#include "rhi/rhi_device.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <vector>

namespace ge::render
{

class FrameGraph;
struct FrameGraphResourceHandle {
    std::uint32_t index = 0xFFFFFFFFu;
    constexpr bool valid() const noexcept
    {
        return index != 0xFFFFFFFFu;
    }
    constexpr bool operator==(const FrameGraphResourceHandle& o) const noexcept
    {
        return index == o.index;
    }
};

struct PassTiming {
    std::string name;
    double cpuMilliseconds = 0.0;
    double gpuMilliseconds = 0.0;
    bool culled = false;
};

class FrameGraphResources
{
public:
    rhi::ITexture* getTexture(FrameGraphResourceHandle handle) const;
    std::shared_ptr<rhi::ITexture> getSharedTexture(FrameGraphResourceHandle handle) const;
    rhi::IBuffer* getBuffer(FrameGraphResourceHandle handle) const;
    std::shared_ptr<rhi::IBuffer> getSharedBuffer(FrameGraphResourceHandle handle) const;
    rhi::IFramebuffer* acquireFramebuffer(const rhi::FramebufferDesc& desc) const;

private:
    friend class FrameGraph;
    explicit FrameGraphResources(const FrameGraph& graph) : m_graph(graph) {}
    const FrameGraph& m_graph;
};

class FrameGraphBuilder
{
public:
    FrameGraphResourceHandle createTexture(const std::string& name, const rhi::TextureDesc& desc);
    FrameGraphResourceHandle createBuffer(const std::string& name, const rhi::BufferDesc& desc);

    FrameGraphResourceHandle read(FrameGraphResourceHandle handle);
    FrameGraphResourceHandle write(FrameGraphResourceHandle handle);

    // Marks pass as having external side effects (e.g. writing to default
    // backbuffer, SSBO visible next frame, UI) so dead-pass culling keeps it.
    void setSideEffect(bool hasSideEffect = true);

private:
    friend class FrameGraph;
    FrameGraphBuilder(FrameGraph& graph, std::uint32_t passIndex)
        : m_graph(graph), m_passIndex(passIndex)
    {
    }
    FrameGraph& m_graph;
    std::uint32_t m_passIndex = 0;
};

class TransientResourcePool
{
public:
    explicit TransientResourcePool(rhi::IDevice& device) : m_device(device) {}

    std::shared_ptr<rhi::ITexture> acquireTexture(const rhi::TextureDesc& desc);
    void releaseTexture(const rhi::TextureDesc& desc, std::shared_ptr<rhi::ITexture> tex);

    std::shared_ptr<rhi::IBuffer> acquireBuffer(const rhi::BufferDesc& desc);
    void releaseBuffer(const rhi::BufferDesc& desc, std::shared_ptr<rhi::IBuffer> buf);

    std::shared_ptr<rhi::ITimerQuery> acquireTimer(const std::string& passName);
    rhi::IFramebuffer* acquireFramebuffer(const rhi::FramebufferDesc& desc);

    std::size_t cachedTextureCount() const noexcept
    {
        return m_freeTextures.size() + m_inUseTextures;
    }
    std::size_t totalAllocatedTextures() const noexcept
    {
        return m_totalTexturesCreated;
    }
    void clear();

private:
    struct ParkedTexture {
        rhi::TextureDesc desc;
        std::shared_ptr<rhi::ITexture> texture;
    };
    struct ParkedBuffer {
        rhi::BufferDesc desc;
        std::shared_ptr<rhi::IBuffer> buffer;
    };

    rhi::IDevice& m_device;
    std::vector<ParkedTexture> m_freeTextures;
    std::vector<ParkedBuffer> m_freeBuffers;
    std::unordered_map<std::string, std::shared_ptr<rhi::ITimerQuery>> m_timers;
    std::unordered_map<std::string, std::shared_ptr<rhi::IFramebuffer>> m_framebuffers;
    std::size_t m_inUseTextures = 0;
    std::size_t m_totalTexturesCreated = 0;
};

class FrameGraph
{
public:
    using ExecuteFn = std::function<void(const FrameGraphResources&, rhi::ICommandList&)>;

    explicit FrameGraph(TransientResourcePool& pool);
    FrameGraph(rhi::IDevice& /*device*/, TransientResourcePool& pool) : FrameGraph(pool) {}

    // Resets passes and resource declarations for a new frame while retaining
    // pooled physical GPU allocations and persistent timer queries inside `pool`.
    void reset();

    // Imports an externally owned texture (persistent history buffer, atlas, etc.).
    FrameGraphResourceHandle importTexture(const std::string& name,
                                           std::shared_ptr<rhi::ITexture> texture);
    FrameGraphResourceHandle importBuffer(const std::string& name,
                                          std::shared_ptr<rhi::IBuffer> buffer);

    template <typename SetupFn, typename ExecFn>
    auto addPass(const std::string& name, SetupFn&& setup, ExecFn&& execute)
    {
        const auto passIndex = static_cast<std::uint32_t>(m_passes.size());
        PassNode node;
        node.name = name;
        m_passes.push_back(std::move(node));

        FrameGraphBuilder builder(*this, passIndex);
        using SetupResult = std::invoke_result_t<SetupFn, FrameGraphBuilder&>;
        if constexpr (std::is_void_v<SetupResult>) {
            setup(builder);
            m_passes[passIndex].execute = std::forward<ExecFn>(execute);
        } else {
            SetupResult out = setup(builder);
            m_passes[passIndex].execute = [out, fn = std::forward<ExecFn>(execute)](
                                              const FrameGraphResources& res,
                                              rhi::ICommandList& cmd) { fn(out, res, cmd); };
            return out;
        }
    }

    // Designates a resource whose producer chain must remain alive.
    void markOutput(FrameGraphResourceHandle handle);

    // Computes liveness, culls unused passes, and validates lifetimes.
    void compile();

    // Allocates/aliases transient resources at each pass's first-use boundary,
    // runs non-culled passes with RenderDoc scopes and GPU timers, and recycles
    // transient resources immediately after their last-use pass completes.
    void execute(rhi::ICommandList& cmd);

    const std::vector<PassTiming>& passTimings() const noexcept
    {
        return m_timings;
    }

    std::size_t compiledPassCount() const noexcept;
    std::size_t peakTransientTextures() const noexcept
    {
        return m_peakActiveTransientTextures;
    }

private:
    friend class FrameGraphBuilder;
    friend class FrameGraphResources;

    enum class ResourceKind : std::uint8_t { Texture, Buffer };

    struct ResourceNode {
        std::string name;
        ResourceKind kind = ResourceKind::Texture;
        bool imported = false;
        bool exportedOutput = false;
        rhi::TextureDesc textureDesc{};
        rhi::BufferDesc bufferDesc{};
        std::shared_ptr<rhi::ITexture> physicalTexture;
        std::shared_ptr<rhi::IBuffer> physicalBuffer;
        std::uint32_t producerPass = 0xFFFFFFFFu;
        std::uint32_t refCount = 0;
        std::uint32_t firstPass = 0xFFFFFFFFu;
        std::uint32_t lastPass = 0;
    };

    struct PassNode {
        std::string name;
        std::vector<FrameGraphResourceHandle> creates;
        std::vector<FrameGraphResourceHandle> reads;
        std::vector<FrameGraphResourceHandle> writes;
        bool sideEffect = false;
        std::uint32_t refCount = 0;
        bool alive = false;
        ExecuteFn execute;
    };

    TransientResourcePool& m_pool;
    std::vector<ResourceNode> m_resources;
    std::vector<PassNode> m_passes;
    std::vector<PassTiming> m_timings;
    bool m_compiled = false;
    std::size_t m_peakActiveTransientTextures = 0;
    std::uint64_t m_executionCount = 0;
    std::uint32_t m_gpuTimerSampleInterval = 8;
};

} // namespace ge::render
