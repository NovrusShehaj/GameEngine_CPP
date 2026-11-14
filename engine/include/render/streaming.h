// engine/include/render/streaming.h
// M7-05 streaming budgets: texture mip residency and mesh LOD residency under
// a hard VRAM budget.
//
// Both streamers are budget planners, not GPU uploaders. They decide what to
// load, what to evict, and in which order; the asset system performs the
// asynchronous read and the caller commits the resulting byte count. That split
// keeps the policy deterministic and testable without a GPU, and it lets the
// same policy drive the OpenGL client and a future backend.
#pragma once

#include "assets/asset_guid.h"
#include "rhi/rhi_types.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <vector>

namespace ge::render
{

struct StreamingConfig {
    // VRAM available to streamed textures and mesh LODs, combined.
    std::size_t vramBudgetBytes = 4ull * 1024ull * 1024ull * 1024ull;
    // Hard cap on uploads issued per frame.
    std::uint32_t maxUploadsPerFrame = 8;
    // Do not evict a resource used more recently than this (seconds).
    double graceSeconds = 0.5;
};

struct TextureStreamDesc {
    assets::AssetGuid guid{};
    std::uint32_t width = 1;
    std::uint32_t height = 1;
    std::uint32_t mipCount = 1;
    rhi::TextureFormat format = rhi::TextureFormat::BC7_SRGB;
    // Bytes of mip 0 including all layers (a cubemap passes its full size).
    std::size_t baseBytes = 0;
};

struct TextureUploadRequest {
    assets::AssetGuid guid{};
    std::uint32_t mip = 0;
    std::size_t bytes = 0;
};

struct TextureStreamingStats {
    std::uint64_t bytesResident = 0;
    std::uint64_t budgetBytes = 0;
    std::uint64_t uploads = 0;
    std::uint64_t evictions = 0;
    std::uint64_t budgetRejections = 0;
    std::uint32_t residentTextures = 0;
    std::uint32_t pendingRequests = 0;
};

class TextureStreamer
{
public:
    explicit TextureStreamer(StreamingConfig config = {});

    const StreamingConfig& config() const noexcept
    {
        return m_config;
    }
    void setBudget(std::size_t bytes);

    bool registerTexture(const TextureStreamDesc& desc);
    void unregisterTexture(const assets::AssetGuid& guid);

    // Requests a mip level (0 = full resolution). Higher priority wins when
    // the frame's upload budget is small.
    void request(const assets::AssetGuid& guid, std::uint32_t desiredMip, int priority,
                 double nowSeconds);
    // Returns and clears this frame's uploads, at most maxUploadsPerFrame.
    std::vector<TextureUploadRequest> tick(double nowSeconds);
    // Confirms that an upload completed. `bytes` may differ from the estimate.
    void commit(const assets::AssetGuid& guid, std::uint32_t mip, std::size_t bytes);
    // Marks a texture as not needed; it becomes immediately evictable.
    void touch(const assets::AssetGuid& guid, double nowSeconds);

    std::size_t estimatedBytes(const assets::AssetGuid& guid, std::uint32_t mip) const;
    TextureStreamingStats stats() const;
    // Test/debug view.
    int residentMip(const assets::AssetGuid& guid) const;

private:
    struct Record {
        TextureStreamDesc desc;
        int residentMip = -1;
        int pendingMip = -1;
        std::size_t residentBytes = 0;
        std::size_t reservedBytes = 0;
        double lastUsed = 0.0;
        int priority = 0;
        bool pinned = false;
    };
    std::size_t totalReserved() const;
    static std::size_t mipBytes(const TextureStreamDesc& desc, std::uint32_t mip);
    void evictFor(std::size_t needed, double nowSeconds, const assets::AssetGuid& requester);

    StreamingConfig m_config;
    std::map<assets::AssetGuid, Record> m_records;
    std::vector<TextureUploadRequest> m_pendingUploads;
    std::uint64_t m_uploads = 0;
    std::uint64_t m_evictions = 0;
    std::uint64_t m_budgetRejections = 0;
};

struct MeshLodStreamDesc {
    // Stable mesh asset identity. The engine's cooked mesh GUID fits here.
    assets::AssetGuid guid{};
    // Bytes for each LOD, indexed by LOD.
    std::vector<std::uint32_t> lodBytes;
};

struct MeshLodUploadRequest {
    assets::AssetGuid guid{};
    std::uint32_t lod = 0;
    std::size_t bytes = 0;
};

struct MeshLodStreamingStats {
    std::uint64_t bytesResident = 0;
    std::uint64_t uploads = 0;
    std::uint64_t evictions = 0;
    std::uint32_t residentMeshes = 0;
};

class MeshLodStreamer
{
public:
    explicit MeshLodStreamer(StreamingConfig config = {});

    void setBudget(std::size_t bytes);
    bool registerMesh(const MeshLodStreamDesc& desc);
    void unregisterMesh(const assets::AssetGuid& guid);

    // `desiredLod` is the LOD the renderer wants. Residency cascades: cannot
    // evict LOD0 while a higher LOD is loaded.
    void request(const assets::AssetGuid& guid, std::uint32_t desiredLod, int priority,
                 double nowSeconds);
    std::vector<MeshLodUploadRequest> tick(double nowSeconds);
    void commit(const assets::AssetGuid& guid, std::uint32_t lod, std::size_t bytes);
    void touch(const assets::AssetGuid& guid, double nowSeconds);

    int residentLod(const assets::AssetGuid& guid) const;
    MeshLodStreamingStats stats() const;

private:
    struct Record {
        MeshLodStreamDesc desc;
        std::vector<bool> resident;
        std::size_t residentBytes = 0;
        std::vector<std::uint32_t> pending;
        double lastUsed = 0.0;
        int priority = 0;
        bool pinned = false;
    };
    std::size_t bytesResident() const;
    void evictFor(std::size_t needed, double nowSeconds, const assets::AssetGuid& requester);

    StreamingConfig m_config;
    std::map<assets::AssetGuid, Record> m_records;
    std::vector<MeshLodUploadRequest> m_pending;
    std::uint64_t m_uploads = 0;
    std::uint64_t m_evictions = 0;
};

} // namespace ge::render
