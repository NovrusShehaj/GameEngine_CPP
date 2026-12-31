// engine/include/assets/asset_system.h
// M4-03 Runtime Asset System (replaces legacy `ge::AssetManager`):
//  - Typed, reference-counted `AssetHandle<T>` with deterministic zero-ref eviction
//  - Asynchronous CPU file/pak I/O, SHA-256 verification, and binary deserialization
//    on `ge::JobSystem` worker threads
//  - Main-thread GPU finalization queue (`processMainThreadQueue`) so `ge::rhi`
//    is never touched from background worker threads
//  - Live hot reload from the cook cache (`pollHotReload`) with in-place shader &
//    material/texture propagation and revision tracking
//  - Layered mount resolution: Loose `CookCache` -> Mounted `.gepak` archives -> explicit
//    cooked files under `AssetRoot`
//  - Cooked binaries only (D-12, M4-07): there is no fallback that parses source
//    formats (glTF, PNG/JPEG/TGA/KTX2/HDR, WAV, GLSL); those are gecook's job.
#pragma once

#include "animation/skeleton.h"
#include "assets/asset_database.h"
#include "assets/asset_guid.h"
#include "assets/cooked_formats.h"
#include "assets/pak_archive.h"
#include "core/job_system.h"
#include "rhi/rhi_device.h"

#if !defined(GE_HEADLESS) || GE_HEADLESS == 0
#include "render/material.h"
#include "render/mesh.h"
#include "render/model_asset.h"
#include "render/shader_system.h"
#include "render/texture_compression.h"
#endif

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

namespace ge::assets
{

enum class AssetState : std::uint8_t {
    Unloaded = 0,
    Queued = 1,
    LoadingCpu = 2,
    PendingGpu = 3,
    Ready = 4,
    Failed = 5,
};

namespace detail
{

template <typename T>
struct AssetControlBlock {
    AssetGuid guid{};
    std::string logicalPath;
    std::string cacheKey;

    std::atomic<std::uint32_t> handleRefCount{0};
    std::atomic<AssetState> state{AssetState::Unloaded};
    std::atomic<std::uint64_t> revision{0};

    mutable std::mutex mutex;
    std::shared_ptr<T> resource;
    std::string errorMessage;

    // Hot-reload tracking for cook-cache-backed entries
    std::filesystem::path watchedCookedPath;
    std::filesystem::file_time_type watchedWriteTime{};
    Sha256Digest lastPayloadSha256{};
    std::string permutationKey;
    CookedMaterialData lastMaterialSpec{};

    // Handles to the assets this entry references (a material's textures). They
    // keep those entries alive, and therefore hot-reload-watched, for as long as
    // this entry lives. Replaced whenever the entry is re-hydrated.
    std::shared_ptr<const void> dependencies;
};

} // namespace detail

template <typename T>
class AssetHandle
{
public:
    AssetHandle() noexcept = default;

    explicit AssetHandle(std::shared_ptr<detail::AssetControlBlock<T>> block) noexcept
        : m_block(std::move(block))
    {
        if (m_block) {
            m_block->handleRefCount.fetch_add(1u, std::memory_order_acq_rel);
        }
    }

    AssetHandle(const AssetHandle& other) noexcept : m_block(other.m_block)
    {
        if (m_block) {
            m_block->handleRefCount.fetch_add(1u, std::memory_order_acq_rel);
        }
    }

    AssetHandle& operator=(const AssetHandle& other) noexcept
    {
        if (this != &other) {
            release();
            m_block = other.m_block;
            if (m_block) {
                m_block->handleRefCount.fetch_add(1u, std::memory_order_acq_rel);
            }
        }
        return *this;
    }

    AssetHandle(AssetHandle&& other) noexcept : m_block(std::move(other.m_block)) {}

    AssetHandle& operator=(AssetHandle&& other) noexcept
    {
        if (this != &other) {
            release();
            m_block = std::move(other.m_block);
        }
        return *this;
    }

    ~AssetHandle() noexcept
    {
        release();
    }

    void reset() noexcept
    {
        release();
    }

    bool valid() const noexcept
    {
        return m_block != nullptr;
    }

    AssetState state() const noexcept
    {
        return m_block ? m_block->state.load(std::memory_order_acquire) : AssetState::Unloaded;
    }

    bool isReady() const noexcept
    {
        return state() == AssetState::Ready;
    }

    bool isFailed() const noexcept
    {
        return state() == AssetState::Failed;
    }

    bool isPending() const noexcept
    {
        const AssetState s = state();
        return s == AssetState::Queued || s == AssetState::LoadingCpu ||
               s == AssetState::PendingGpu;
    }

    std::uint32_t refCount() const noexcept
    {
        return m_block ? m_block->handleRefCount.load(std::memory_order_acquire) : 0u;
    }

    std::uint64_t revision() const noexcept
    {
        return m_block ? m_block->revision.load(std::memory_order_acquire) : 0u;
    }

    AssetGuid guid() const noexcept
    {
        return m_block ? m_block->guid : AssetGuid::nil();
    }

    // A copy taken under the entry's lock: a GUID load fills the path in on a
    // worker thread, so returning a reference raced with that write.
    std::string logicalPath() const
    {
        if (!m_block) {
            return {};
        }
        std::lock_guard<std::mutex> lock(m_block->mutex);
        return m_block->logicalPath;
    }

    std::string error() const
    {
        if (!m_block) {
            return {};
        }
        std::lock_guard<std::mutex> lock(m_block->mutex);
        return m_block->errorMessage;
    }

    std::shared_ptr<T> get() const noexcept
    {
        if (!m_block) {
            return nullptr;
        }
        std::lock_guard<std::mutex> lock(m_block->mutex);
        return m_block->resource;
    }

    explicit operator bool() const noexcept
    {
        return isReady() && get() != nullptr;
    }

    bool operator==(const AssetHandle& other) const noexcept
    {
        return m_block == other.m_block;
    }
    bool operator!=(const AssetHandle& other) const noexcept
    {
        return m_block != other.m_block;
    }

private:
    void release() noexcept
    {
        if (m_block) {
            m_block->handleRefCount.fetch_sub(1u, std::memory_order_acq_rel);
            m_block.reset();
        }
    }

    std::shared_ptr<detail::AssetControlBlock<T>> m_block;
};

using AudioHandle = AssetHandle<CookedAudioData>;
// CPU-only cooked assets (headless and full builds, M4-04/M4-06).
using PrefabHandle = AssetHandle<CookedPrefabData>;
using LevelHandle = AssetHandle<CookedLevelData>;
using ModelDataHandle = AssetHandle<CookedSceneData>;

// R5-01: cooked animation. `SkeletonHandle`/`ClipHandle` yield the runtime
// objects the player poses with; the `*DataHandle` aliases yield the payloads
// (the cooker and tests need the raw data). A clip resolves the skeleton it
// names through the same `AssetSystem`, so a clip load is one request and both
// stay hot-reload watched together.
using SkeletonDataHandle = AssetHandle<CookedSkeletonData>;
using ClipDataHandle = AssetHandle<CookedClipData>;
using SkeletonHandle = AssetHandle<const animation::Skeleton>;
using ClipHandle = AssetHandle<const animation::Clip>;

#if !defined(GE_HEADLESS) || GE_HEADLESS == 0
using MeshHandle = AssetHandle<render::Mesh>;
using TextureHandle = AssetHandle<rhi::ITexture>;
using MaterialHandle = AssetHandle<render::Material>;
using ShaderHandle = AssetHandle<render::ShaderVariant>;
using SceneAssetHandle = AssetHandle<render::GltfSceneAsset>;
#endif

class AssetSystem
{
public:
    static constexpr std::size_t kMaxResidentAssets = 4096;
    static constexpr std::size_t kMaxShaderSourceBytes = std::size_t{1024} * 1024u;
    static constexpr std::size_t kMaxTextureFileBytes =
        static_cast<std::size_t>(4096) * 4096u * 4u + 64u;
    static constexpr std::size_t kMaxCookedAssetBytes = std::size_t{512} * 1024u * 1024u;

#if !defined(GE_HEADLESS) || GE_HEADLESS == 0
    explicit AssetSystem(rhi::IDevice& device, JobSystem* jobSystem = nullptr);
#else
    explicit AssetSystem(JobSystem* jobSystem = nullptr);
#endif
    ~AssetSystem();

    AssetSystem(const AssetSystem&) = delete;
    AssetSystem& operator=(const AssetSystem&) = delete;
    AssetSystem(AssetSystem&&) = delete;
    AssetSystem& operator=(AssetSystem&&) = delete;

    // -----------------------------------------------------------------------
    // Mount Points: Loose CookCache + `.gepak` Archives
    // -----------------------------------------------------------------------
    bool setCookCacheRoot(const std::filesystem::path& cookCacheRoot,
                          std::string* outError = nullptr);

    bool mountPak(const std::filesystem::path& pakPath, std::string* outError = nullptr);
    bool mountPakMemory(std::span<const std::uint8_t> pakBytes, std::string* outError = nullptr);
    void unmountAllPaks();
    std::size_t mountedPakCount() const noexcept;

    // -----------------------------------------------------------------------
    // Main-Thread GPU Finalization & Synchronization
    // -----------------------------------------------------------------------
    // Executes pending main-thread GPU uploads produced by background worker
    // threads (`maxFinalizations == 0` drains all currently ready items).
    std::size_t processMainThreadQueue(std::size_t maxFinalizations = 0);
    std::size_t pendingGpuFinalizationCount() const noexcept;

    // Waits for all in-flight background CPU decode jobs and drains the main-thread
    // GPU finalization queue.
    void waitForAllAsyncLoads();

    // Evicts all terminal (`Ready` / `Failed`) asset slots whose `AssetHandle`
    // reference count has dropped to zero. Returns number of slots evicted.
    std::size_t collectGarbage();

    // Polls the mounted `CookCache` (and loose shader sources) for updated cooked
    // artifacts, hot-reloading changed textures, shaders, materials, meshes, audio,
    // and scenes in place and incrementing handle revisions.
    std::size_t pollHotReload();

    // -----------------------------------------------------------------------
    // Audio Assets (available in both headless and full builds)
    // -----------------------------------------------------------------------
    AudioHandle requestAudioAsync(const AssetGuid& guid);
    AudioHandle requestAudioAsync(const std::string& path);
    AudioHandle loadAudio(const AssetGuid& guid);
    AudioHandle loadAudio(const std::string& path);

    // -----------------------------------------------------------------------
    // Prefabs, levels and model authoring data (headless and full, M4-04/M4-06)
    // -----------------------------------------------------------------------
    PrefabHandle requestPrefabAsync(const AssetGuid& guid);
    PrefabHandle requestPrefabAsync(const std::string& path);
    PrefabHandle loadPrefab(const AssetGuid& guid);
    PrefabHandle loadPrefab(const std::string& path);

    LevelHandle requestLevelAsync(const AssetGuid& guid);
    LevelHandle requestLevelAsync(const std::string& path);
    LevelHandle loadLevel(const AssetGuid& guid);
    LevelHandle loadLevel(const std::string& path);

    // The cooked model (glTF/GLB) as CPU data: node hierarchy, components from
    // custom properties, baked collision/nav data. Servers use this instead of
    // the GPU scene asset.
    ModelDataHandle requestModelDataAsync(const AssetGuid& guid);
    ModelDataHandle requestModelDataAsync(const std::string& path);
    ModelDataHandle loadModelData(const AssetGuid& guid);
    ModelDataHandle loadModelData(const std::string& path);

    // -----------------------------------------------------------------------
    // Cooked animation (R5-01, M5-04)
    // -----------------------------------------------------------------------
    // Skeletons: the raw payload and the runtime object built from it.
    SkeletonDataHandle requestSkeletonDataAsync(const AssetGuid& guid);
    SkeletonDataHandle requestSkeletonDataAsync(const std::string& path);
    SkeletonDataHandle loadSkeletonData(const AssetGuid& guid);
    SkeletonDataHandle loadSkeletonData(const std::string& path);

    SkeletonHandle requestSkeletonAsync(const AssetGuid& guid);
    SkeletonHandle requestSkeletonAsync(const std::string& path);
    SkeletonHandle loadSkeleton(const AssetGuid& guid);
    SkeletonHandle loadSkeleton(const std::string& path);

    // Clips: `requestClipAsync` loads the cooked clip, resolves its skeleton
    // through this system, verifies the identity hash and builds the runtime
    // clip. A clip whose skeleton is missing or has changed since the cook fails
    // with an error rather than producing a silently wrong pose.
    ClipDataHandle requestClipDataAsync(const AssetGuid& guid);
    ClipDataHandle requestClipDataAsync(const std::string& path);
    ClipDataHandle loadClipData(const AssetGuid& guid);
    ClipDataHandle loadClipData(const std::string& path);

    ClipHandle requestClipAsync(const AssetGuid& guid);
    ClipHandle requestClipAsync(const std::string& path);
    ClipHandle loadClip(const AssetGuid& guid);
    ClipHandle loadClip(const std::string& path);

#if !defined(GE_HEADLESS) || GE_HEADLESS == 0
    // -----------------------------------------------------------------------
    // Async Request API (CPU decode on JobSystem -> GPU upload on main thread)
    // -----------------------------------------------------------------------
    MeshHandle requestMeshAsync(const AssetGuid& guid);
    MeshHandle requestMeshAsync(const std::string& path);

    TextureHandle requestTextureAsync(const AssetGuid& guid);
    TextureHandle requestTextureAsync(
        const std::string& path,
        render::TextureColorSpace colorSpace = render::TextureColorSpace::SrgbColor);

    MaterialHandle requestMaterialAsync(const AssetGuid& guid);
    MaterialHandle requestMaterialAsync(const std::string& path);

    ShaderHandle requestShaderAsync(const AssetGuid& guid,
                                    const render::ShaderPermutationSet& permutations = {});
    ShaderHandle requestShaderAsync(const std::string& vertOrCookedPath,
                                    const std::string& fragPath = {},
                                    const render::ShaderPermutationSet& permutations = {});

    SceneAssetHandle requestSceneAsync(const AssetGuid& guid);
    SceneAssetHandle requestSceneAsync(const std::string& path);

    // -----------------------------------------------------------------------
    // Synchronous Main-Thread Load API (returns Ready or Failed AssetHandle)
    // -----------------------------------------------------------------------
    MeshHandle loadMesh(const AssetGuid& guid);
    MeshHandle loadMesh(const std::string& path);

    TextureHandle loadTexture(const AssetGuid& guid);
    TextureHandle
    loadTexture(const std::string& path,
                render::TextureColorSpace colorSpace = render::TextureColorSpace::SrgbColor);

    MaterialHandle loadMaterial(const AssetGuid& guid);
    MaterialHandle loadMaterial(const std::string& path);

    ShaderHandle loadShader(const AssetGuid& guid,
                            const render::ShaderPermutationSet& permutations = {});
    ShaderHandle loadShader(const std::string& vertOrCookedPath, const std::string& fragPath = {},
                            const render::ShaderPermutationSet& permutations = {});

    SceneAssetHandle loadScene(const AssetGuid& guid);
    SceneAssetHandle loadScene(const std::string& path);

    render::ShaderSystem& shaderSystem() noexcept
    {
        return m_shaderSystem;
    }
#endif

    // -----------------------------------------------------------------------
    // Diagnostics & Telemetry Counters
    // -----------------------------------------------------------------------
    std::size_t residentAudioCount() const noexcept;
    std::size_t residentPrefabCount() const noexcept;
    std::size_t residentLevelCount() const noexcept;
    std::size_t residentSkeletonCount() const noexcept;
    std::size_t residentClipCount() const noexcept;
#if !defined(GE_HEADLESS) || GE_HEADLESS == 0
    std::size_t residentMeshCount() const noexcept;
    std::size_t residentTextureCount() const noexcept;
    std::size_t residentMaterialCount() const noexcept;
    std::size_t residentShaderCount() const noexcept;
    std::size_t residentSceneCount() const noexcept;
#endif

    // Observability counters verifying worker-thread CPU decode vs main-thread GPU finalize
    std::uint64_t workerCpuDecodeCount() const noexcept
    {
        return m_workerCpuDecodes.load(std::memory_order_acquire);
    }
    std::uint64_t mainThreadGpuFinalizeCount() const noexcept
    {
        return m_mainThreadGpuFinalizes.load(std::memory_order_acquire);
    }

private:
    bool readCookedBytesByGuid(const AssetGuid& guid, AssetType expectedType,
                               std::vector<std::uint8_t>& outBytes,
                               std::filesystem::path* outWatchedFile, std::string* outLogicalPath,
                               std::string* outError, bool* outAlreadyHashVerified = nullptr) const;

    bool readCookedBytesByPath(const std::string& path, AssetType expectedType,
                               std::vector<std::uint8_t>& outBytes, AssetGuid* outGuid,
                               std::filesystem::path* outWatchedFile, std::string* outError,
                               bool* outAlreadyHashVerified = nullptr) const;

    template <typename T>
    using CpuTable = std::unordered_map<std::string, std::shared_ptr<detail::AssetControlBlock<T>>>;

    // Generic CPU-only cooked asset loading (audio, prefabs, levels, model data).
    template <typename T>
    AssetHandle<T> requestCpuAssetByGuid(CpuTable<T>& table, const AssetGuid& guid, AssetType type);
    template <typename T>
    AssetHandle<T> requestCpuAssetByPath(CpuTable<T>& table, const std::string& path,
                                         AssetType type);
    // Re-reads one table's watched cooked files and rebuilds the entries whose
    // payload digest changed. `decode` maps a cooked file's bytes to the runtime
    // resource (or null with an error); a table whose element type is itself the
    // cooked payload passes `deserialize`-based decoding.
    template <typename T, typename DecodeFn>
    std::size_t hotReloadCpuTable(CpuTable<T>& table, DecodeFn decode);
    bool makeCpuRoomLocked(std::size_t currentSize);
    // Resolves `normalizedPath` through the mounted cook cache and pak archives
    // to the GUID recorded for `type`. Returns false when no mount has it.
    bool resolveMountedGuid(const std::string& normalizedPath, AssetType type,
                            AssetGuid& outGuid) const;

    void scheduleWorkerJob(std::function<void()> cpuJob);
    void enqueueGpuFinalizer(std::function<void()> mainThreadGpuJob);
    // For a finalizer that is waiting on other assets (a material on its
    // textures): it runs again later in this drain if another job makes
    // progress, otherwise in the next drain, so it never spins the main thread.
    void deferGpuFinalizer(std::function<void()> mainThreadGpuJob);
    std::size_t collectGarbageLocked();

#if !defined(GE_HEADLESS) || GE_HEADLESS == 0
    // Makes room in one table: collects garbage when that table is full and
    // reports whether it has room now. Each GPU table has its own limit, so a
    // full mesh table no longer blocks texture, material or shader loads.
    template <typename Table>
    bool makeRoomLocked(Table& table);
    void propagateReloadedTextureToMaterials(const AssetGuid& texGuid,
                                             const std::shared_ptr<rhi::ITexture>& newTexture);

    rhi::IDevice& m_device;
    render::ShaderSystem m_shaderSystem;
#endif

    std::unique_ptr<JobSystem> m_ownedJobSystem;
    JobSystem* m_jobSystem = nullptr;
    std::thread::id m_mainThreadId;

    mutable std::mutex m_mountMutex;
    CookCache m_cookCache;
    std::filesystem::file_time_type m_manifestLastWriteTime{};
    std::vector<std::unique_ptr<PakArchive>> m_paks;

    mutable std::mutex m_tableMutex;
    CpuTable<CookedAudioData> m_audios;
    CpuTable<CookedPrefabData> m_prefabs;
    CpuTable<CookedLevelData> m_levels;
    CpuTable<CookedSceneData> m_modelData;
    CpuTable<CookedSkeletonData> m_skeletonData;
    CpuTable<CookedClipData> m_clipData;
    CpuTable<const animation::Skeleton> m_skeletons;
    CpuTable<const animation::Clip> m_clips;
#if !defined(GE_HEADLESS) || GE_HEADLESS == 0
    std::unordered_map<std::string, std::shared_ptr<detail::AssetControlBlock<render::Mesh>>>
        m_meshes;
    std::unordered_map<std::string, std::shared_ptr<detail::AssetControlBlock<rhi::ITexture>>>
        m_textures;
    std::unordered_map<std::string, std::shared_ptr<detail::AssetControlBlock<render::Material>>>
        m_materials;
    std::unordered_map<std::string,
                       std::shared_ptr<detail::AssetControlBlock<render::ShaderVariant>>>
        m_shaders;
    std::unordered_map<std::string,
                       std::shared_ptr<detail::AssetControlBlock<render::GltfSceneAsset>>>
        m_scenes;
#endif

    mutable std::mutex m_gpuQueueMutex;
    std::deque<std::function<void()>> m_gpuFinalizeQueue;
    std::deque<std::function<void()>> m_deferredFinalizers;

    std::mutex m_asyncWaitMutex;
    std::condition_variable m_asyncDoneCv;
    std::atomic<std::size_t> m_inFlightWorkerJobs{0};

    std::atomic<std::uint64_t> m_workerCpuDecodes{0};
    std::atomic<std::uint64_t> m_mainThreadGpuFinalizes{0};
};

} // namespace ge::assets
