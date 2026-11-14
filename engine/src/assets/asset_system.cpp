// engine/src/assets/asset_system.cpp
#include "assets/asset_system.h"

#include "core/asset_path.h"
#include "core/log.h"
#include "resources/tga_decoder.h"

#if !defined(GE_HEADLESS) || GE_HEADLESS == 0
#include <basisu_transcoder.h>
#include <stb_image.h>
#endif

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <fstream>
#include <mutex>
#include <unordered_set>
#include <utility>

namespace ge::assets
{

namespace
{

bool readFileBounded(const std::filesystem::path& path, std::size_t maxBytes,
                     std::vector<std::uint8_t>& out)
{
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) {
        GE_LOG_ERROR("AssetSystem: cannot open file: " << path.string());
        return false;
    }
    const std::streamoff size = file.tellg();
    if (size < 0) {
        GE_LOG_ERROR("AssetSystem: cannot determine size of: " << path.string());
        return false;
    }
    if (static_cast<std::uintmax_t>(size) > maxBytes) {
        GE_LOG_ERROR("AssetSystem: file exceeds size limit (" << maxBytes
                                                              << " bytes): " << path.string());
        return false;
    }
    out.resize(static_cast<std::size_t>(size));
    file.seekg(0, std::ios::beg);
    if (!out.empty()) {
        file.read(reinterpret_cast<char*>(out.data()), size);
        if (file.gcount() != size) {
            GE_LOG_ERROR("AssetSystem: short read: " << path.string());
            return false;
        }
    }
    return true;
}

std::string lowercaseExt(const std::filesystem::path& p)
{
    std::string ext = p.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext;
}

template <typename MapType>
std::size_t purgeZeroRefEntries(MapType& table)
{
    std::size_t purged = 0;
    for (auto it = table.begin(); it != table.end();) {
        const auto& cb = it->second;
        const AssetState st = cb->state.load(std::memory_order_acquire);
        const bool terminal =
            (st == AssetState::Ready || st == AssetState::Failed || st == AssetState::Unloaded);
        if (terminal && cb->handleRefCount.load(std::memory_order_acquire) == 0u) {
            {
                std::lock_guard<std::mutex> rlock(cb->mutex);
                cb->resource.reset();
            }
            it = table.erase(it);
            ++purged;
        } else {
            ++it;
        }
    }
    return purged;
}

template <typename T>
void failControlBlock(const std::shared_ptr<detail::AssetControlBlock<T>>& cb, std::string msg)
{
    GE_LOG_ERROR("AssetSystem: " << msg);
    {
        std::lock_guard<std::mutex> lock(cb->mutex);
        cb->errorMessage = std::move(msg);
    }
    cb->state.store(AssetState::Failed, std::memory_order_release);
}

template <typename T>
void completeControlBlock(const std::shared_ptr<detail::AssetControlBlock<T>>& cb,
                          std::shared_ptr<T> res, const Sha256Digest& payloadHash = {},
                          const std::filesystem::path& watchedPath = {})
{
    {
        std::lock_guard<std::mutex> lock(cb->mutex);
        cb->resource = std::move(res);
        cb->errorMessage.clear();
        if (!payloadHash.isZero()) {
            cb->lastPayloadSha256 = payloadHash;
        }
        if (!watchedPath.empty()) {
            cb->watchedCookedPath = watchedPath;
            std::error_code ec;
            cb->watchedWriteTime = std::filesystem::last_write_time(watchedPath, ec);
        }
    }
    cb->revision.fetch_add(1u, std::memory_order_acq_rel);
    cb->state.store(AssetState::Ready, std::memory_order_release);
}

#if !defined(GE_HEADLESS) || GE_HEADLESS == 0
void ensureBasisInit()
{
    static std::once_flag s_once;
    std::call_once(s_once, []() { basist::basisu_transcoder_init(); });
}

// Pure-CPU KTX2 decode on worker thread producing a `CookedTextureData` mip chain
// so main-thread GPU upload never runs Basis decompression on the render thread.
bool decodeKtx2CpuOnly(const std::uint8_t* data, std::size_t byteSize,
                       render::TextureColorSpace colorSpace, bool supportsBC7, bool supportsBC5,
                       const std::string& debugName, CookedTextureData& outCooked,
                       std::string* outError)
{
    ensureBasisInit();
    basist::ktx2_transcoder transcoder;
    if (!transcoder.init(data, static_cast<std::uint32_t>(byteSize)) ||
        !transcoder.start_transcoding()) {
        if (outError != nullptr) {
            *outError = "Invalid or unsupported KTX2 stream";
        }
        return false;
    }

    const std::uint32_t w = std::max(1u, transcoder.get_width());
    const std::uint32_t h = std::max(1u, transcoder.get_height());
    const std::uint32_t levels = std::max(1u, transcoder.get_levels());

    basist::transcoder_texture_format basisFmt = basist::transcoder_texture_format::cTFRGBA32;
    rhi::TextureFormat rhiFmt = (colorSpace == render::TextureColorSpace::SrgbColor)
                                    ? rhi::TextureFormat::SRGB8_ALPHA8
                                    : rhi::TextureFormat::RGBA8_UNORM;
    bool compressed = false;

    if (colorSpace == render::TextureColorSpace::LinearNormalMap && supportsBC5) {
        basisFmt = basist::transcoder_texture_format::cTFBC5_RG;
        rhiFmt = rhi::TextureFormat::BC5_UNORM;
        compressed = true;
    } else if (colorSpace != render::TextureColorSpace::LinearNormalMap && supportsBC7) {
        basisFmt = basist::transcoder_texture_format::cTFBC7_RGBA;
        rhiFmt = (colorSpace == render::TextureColorSpace::SrgbColor)
                     ? rhi::TextureFormat::BC7_SRGB
                     : rhi::TextureFormat::BC7_UNORM;
        compressed = true;
    }

    outCooked.name = debugName;
    outCooked.format = rhiFmt;
    outCooked.baseWidth = w;
    outCooked.baseHeight = h;
    outCooked.mips.clear();
    outCooked.mips.reserve(levels);

    for (std::uint32_t level = 0; level < levels; ++level) {
        basist::ktx2_image_level_info info{};
        if (!transcoder.get_image_level_info(info, level, 0u, 0u)) {
            return false;
        }
        CookedTextureMip mip{};
        mip.width = info.m_orig_width;
        mip.height = info.m_orig_height;
        const std::size_t count =
            compressed ? static_cast<std::size_t>(info.m_total_blocks)
                       : (static_cast<std::size_t>(info.m_orig_width) * info.m_orig_height);
        const std::size_t elemBytes = compressed ? 16u : 4u;
        mip.bytes.resize(count * elemBytes);
        if (!transcoder.transcode_image_level(level, 0u, 0u, mip.bytes.data(),
                                              static_cast<std::uint32_t>(count), basisFmt)) {
        }
        outCooked.mips.push_back(std::move(mip));
    }
    return true;
}
#endif

} // namespace

// ===========================================================================
// Lifecycle & Mount Management
// ===========================================================================

#if !defined(GE_HEADLESS) || GE_HEADLESS == 0
AssetSystem::AssetSystem(rhi::IDevice& device, JobSystem* jobSystem)
    : m_device(device), m_shaderSystem(device), m_mainThreadId(std::this_thread::get_id())
{
    if (jobSystem != nullptr) {
        m_jobSystem = jobSystem;
    } else {
        m_ownedJobSystem = std::make_unique<JobSystem>(0);
        m_jobSystem = m_ownedJobSystem.get();
    }
}
#else
AssetSystem::AssetSystem(JobSystem* jobSystem) : m_mainThreadId(std::this_thread::get_id())
{
    if (jobSystem != nullptr) {
        m_jobSystem = jobSystem;
    } else {
        m_ownedJobSystem = std::make_unique<JobSystem>(0);
        m_jobSystem = m_ownedJobSystem.get();
    }
}
#endif

AssetSystem::~AssetSystem()
{
    {
        std::unique_lock<std::mutex> lock(m_asyncWaitMutex);
        m_asyncDoneCv.wait(
            lock, [this] { return m_inFlightWorkerJobs.load(std::memory_order_acquire) == 0u; });
    }
    {
        std::lock_guard<std::mutex> qlock(m_gpuQueueMutex);
        m_gpuFinalizeQueue.clear();
    }
}

bool AssetSystem::setCookCacheRoot(const std::filesystem::path& cookCacheRoot,
                                   std::string* outError)
{
    std::lock_guard<std::mutex> lock(m_mountMutex);
    m_cookCache.setCacheRoot(cookCacheRoot);
    if (!m_cookCache.loadManifest(outError)) {
        return false;
    }
    std::error_code ec;
    const auto mp = m_cookCache.manifestPath();
    if (std::filesystem::exists(mp, ec)) {
        m_manifestLastWriteTime = std::filesystem::last_write_time(mp, ec);
    }
    return true;
}

bool AssetSystem::mountPak(const std::filesystem::path& pakPath, std::string* outError)
{
    auto pak = std::make_unique<PakArchive>();
    if (!pak->openFromFile(pakPath, outError)) {
        return false;
    }
    std::lock_guard<std::mutex> lock(m_mountMutex);
    m_paks.push_back(std::move(pak));
    return true;
}

bool AssetSystem::mountPakMemory(std::span<const std::uint8_t> pakBytes, std::string* outError)
{
    auto pak = std::make_unique<PakArchive>();
    if (!pak->openFromMemory(pakBytes, outError)) {
        return false;
    }
    std::lock_guard<std::mutex> lock(m_mountMutex);
    m_paks.push_back(std::move(pak));
    return true;
}

void AssetSystem::unmountAllPaks()
{
    waitForAllAsyncLoads();
    std::lock_guard<std::mutex> lock(m_mountMutex);
    m_paks.clear();
}

std::size_t AssetSystem::mountedPakCount() const noexcept
{
    std::lock_guard<std::mutex> lock(m_mountMutex);
    return m_paks.size();
}

// ===========================================================================
// Layered Byte Resolution (1. Loose CookCache -> 2. PakArchives -> 3. AssetRoot)
// ===========================================================================

bool AssetSystem::readCookedBytesByGuid(const AssetGuid& guid, AssetType expectedType,
                                        std::vector<std::uint8_t>& outBytes,
                                        std::filesystem::path* outWatchedFile,
                                        std::string* outLogicalPath, std::string* outError,
                                        bool* outAlreadyHashVerified) const
{
    if (outAlreadyHashVerified != nullptr) {
        *outAlreadyHashVerified = false;
    }
    if (!guid.valid()) {
        if (outError != nullptr) {
            *outError = "Invalid nil AssetGuid";
        }
        return false;
    }

    std::filesystem::path looseFile;
    {
        std::lock_guard<std::mutex> lock(m_mountMutex);
        if (!m_cookCache.cacheRoot().empty()) {
            if (const CookCacheEntry* entry = m_cookCache.findEntry(guid)) {
                if (entry->assetType == expectedType) {
                    const std::filesystem::path p =
                        m_cookCache.cacheRoot() / entry->cookedRelativePath;
                    std::error_code ec;
                    if (std::filesystem::exists(p, ec)) {
                        looseFile = p;
                        if (outLogicalPath != nullptr) {
                            *outLogicalPath = entry->logicalPath;
                        }
                    }
                }
            }
            if (looseFile.empty()) {
                const std::filesystem::path fallback =
                    m_cookCache.cookedFilePath(guid, expectedType);
                std::error_code ec;
                if (std::filesystem::exists(fallback, ec)) {
                    looseFile = fallback;
                }
            }
        }
    }

    if (!looseFile.empty()) {
        if (!readFileBounded(looseFile, kMaxCookedAssetBytes, outBytes)) {
            if (outError != nullptr) {
                *outError = "Failed reading loose cooked asset: " + looseFile.string();
            }
            return false;
        }
        if (outWatchedFile != nullptr) {
            *outWatchedFile = std::move(looseFile);
        }
        return true;
    }

    std::lock_guard<std::mutex> lock(m_mountMutex);
    for (auto it = m_paks.rbegin(); it != m_paks.rend(); ++it) {
        if (const PakEntryInfo* info = (*it)->findEntry(guid)) {
            if (info->assetType != expectedType) {
                continue;
            }
            if (outLogicalPath != nullptr) {
                *outLogicalPath = info->logicalPath;
            }
            const bool ok = (*it)->readEntryBytes(guid, outBytes, outError);
            if (ok && outAlreadyHashVerified != nullptr) {
                *outAlreadyHashVerified = true;
            }
            return ok;
        }
    }

    if (outError != nullptr) {
        *outError = "Cooked asset GUID not found in cook cache or mounted paks: " + guid.toString();
    }
    return false;
}

bool AssetSystem::readCookedBytesByPath(const std::string& path, AssetType expectedType,
                                        std::vector<std::uint8_t>& outBytes, AssetGuid* outGuid,
                                        std::filesystem::path* outWatchedFile,
                                        std::string* outError, bool* outAlreadyHashVerified) const
{
    if (outAlreadyHashVerified != nullptr) {
        *outAlreadyHashVerified = false;
    }
    const std::string normPath = AssetDatabase::normalizeLogicalPath(path);

    std::filesystem::path looseFile;
    AssetGuid foundGuid{};
    {
        std::lock_guard<std::mutex> lock(m_mountMutex);
        if (!m_cookCache.cacheRoot().empty()) {
            if (const CookCacheEntry* entry = m_cookCache.findByLogicalPath(normPath)) {
                if (entry->assetType == expectedType) {
                    const std::filesystem::path p =
                        m_cookCache.cacheRoot() / entry->cookedRelativePath;
                    std::error_code ec;
                    if (std::filesystem::exists(p, ec)) {
                        looseFile = p;
                        foundGuid = entry->guid;
                    }
                }
            }
        }
    }

    if (!looseFile.empty()) {
        if (!readFileBounded(looseFile, kMaxCookedAssetBytes, outBytes)) {
            if (outError != nullptr) {
                *outError = "Failed reading loose cooked asset: " + looseFile.string();
            }
            return false;
        }
        if (outGuid != nullptr) {
            *outGuid = foundGuid;
        }
        if (outWatchedFile != nullptr) {
            *outWatchedFile = std::move(looseFile);
        }
        return true;
    }

    {
        std::lock_guard<std::mutex> lock(m_mountMutex);
        for (auto it = m_paks.rbegin(); it != m_paks.rend(); ++it) {
            if (const PakEntryInfo* info = (*it)->findByLogicalPath(normPath)) {
                if (info->assetType != expectedType) {
                    continue;
                }
                if (outGuid != nullptr) {
                    *outGuid = info->guid;
                }
                const bool ok = (*it)->readEntryBytes(info->guid, outBytes, outError);
                if (ok && outAlreadyHashVerified != nullptr) {
                    *outAlreadyHashVerified = true;
                }
                return ok;
            }
        }
    }

    std::filesystem::path resolved;
    if (AssetRoot::resolve(path, resolved)) {
        if (lowercaseExt(resolved) == cookedExtensionForType(expectedType)) {
            if (!readFileBounded(resolved, kMaxCookedAssetBytes, outBytes)) {
                if (outError != nullptr) {
                    *outError = "Failed reading cooked AssetRoot file: " + path;
                }
                return false;
            }
            if (outWatchedFile != nullptr) {
                *outWatchedFile = std::move(resolved);
            }
            return true;
        }
    }

    if (outError != nullptr) {
        *outError = "Cooked asset path not found: " + path;
    }
    return false;
}

// ===========================================================================
// Async Scheduling & Main-Thread GPU Finalization Queue
// ===========================================================================

void AssetSystem::scheduleWorkerJob(std::function<void()> cpuJob)
{
    m_inFlightWorkerJobs.fetch_add(1u, std::memory_order_acq_rel);
    m_jobSystem->enqueue([this, job = std::move(cpuJob)]() mutable {
        if (std::this_thread::get_id() != m_mainThreadId) {
            m_workerCpuDecodes.fetch_add(1u, std::memory_order_relaxed);
        }
        job();
        if (m_inFlightWorkerJobs.fetch_sub(1u, std::memory_order_acq_rel) == 1u) {
            std::lock_guard<std::mutex> lock(m_asyncWaitMutex);
            m_asyncDoneCv.notify_all();
        }
    });
}

void AssetSystem::enqueueGpuFinalizer(std::function<void()> mainThreadGpuJob)
{
    std::lock_guard<std::mutex> lock(m_gpuQueueMutex);
    m_gpuFinalizeQueue.push_back(std::move(mainThreadGpuJob));
}

std::size_t AssetSystem::processMainThreadQueue(std::size_t maxFinalizations)
{
    std::size_t processed = 0;
    for (;;) {
        if (maxFinalizations > 0 && processed >= maxFinalizations) {
            break;
        }
        std::function<void()> job;
        {
            std::lock_guard<std::mutex> lock(m_gpuQueueMutex);
            if (m_gpuFinalizeQueue.empty()) {
                break;
            }
            job = std::move(m_gpuFinalizeQueue.front());
            m_gpuFinalizeQueue.pop_front();
        }
        if (job) {
            if (std::this_thread::get_id() == m_mainThreadId) {
                m_mainThreadGpuFinalizes.fetch_add(1u, std::memory_order_relaxed);
            }
            job();
            ++processed;
        }
    }
    return processed;
}

std::size_t AssetSystem::pendingGpuFinalizationCount() const noexcept
{
    std::lock_guard<std::mutex> lock(m_gpuQueueMutex);
    return m_gpuFinalizeQueue.size();
}

void AssetSystem::waitForAllAsyncLoads()
{
    for (;;) {
        {
            std::unique_lock<std::mutex> lock(m_asyncWaitMutex);
            m_asyncDoneCv.wait(lock, [this] {
                return m_inFlightWorkerJobs.load(std::memory_order_acquire) == 0u;
            });
        }
        const std::size_t drained = processMainThreadQueue(0);
        if (drained == 0 && m_inFlightWorkerJobs.load(std::memory_order_acquire) == 0u &&
            pendingGpuFinalizationCount() == 0u) {
            break;
        }
    }
}

std::size_t AssetSystem::collectGarbageLocked()
{
    std::size_t evicted = purgeZeroRefEntries(m_audios);
#if !defined(GE_HEADLESS) || GE_HEADLESS == 0
    evicted += purgeZeroRefEntries(m_meshes);
    evicted += purgeZeroRefEntries(m_textures);
    evicted += purgeZeroRefEntries(m_materials);
    evicted += purgeZeroRefEntries(m_shaders);
    evicted += purgeZeroRefEntries(m_scenes);
#endif
    return evicted;
}

std::size_t AssetSystem::collectGarbage()
{
    std::lock_guard<std::mutex> lock(m_tableMutex);
    return collectGarbageLocked();
}

#if !defined(GE_HEADLESS) || GE_HEADLESS == 0
bool AssetSystem::makeRoomLocked(std::size_t capacity)
{
    if (m_audios.size() >= capacity || m_meshes.size() >= capacity ||
        m_textures.size() >= capacity || m_materials.size() >= capacity ||
        m_shaders.size() >= capacity || m_scenes.size() >= capacity) {
        collectGarbageLocked();
    }
    return m_audios.size() < capacity && m_meshes.size() < capacity &&
           m_textures.size() < capacity && m_materials.size() < capacity &&
           m_shaders.size() < capacity && m_scenes.size() < capacity;
}
#endif

// ===========================================================================
// Audio Loaders (Headless + Full)
// ===========================================================================

AudioHandle AssetSystem::requestAudioAsync(const AssetGuid& guid)
{
    const std::string key = "guid:" + guid.toString();
    std::shared_ptr<detail::AssetControlBlock<CookedAudioData>> cb;
    {
        std::lock_guard<std::mutex> lock(m_tableMutex);
        if (const auto it = m_audios.find(key); it != m_audios.end()) {
            return AudioHandle(it->second);
        }
        if (m_audios.size() >= kMaxResidentAssets) {
            collectGarbageLocked();
            if (m_audios.size() >= kMaxResidentAssets) {
                GE_LOG_ERROR("AssetSystem: audio cache limit reached");
                return AudioHandle{};
            }
        }
        cb = std::make_shared<detail::AssetControlBlock<CookedAudioData>>();
        cb->guid = guid;
        cb->cacheKey = key;
        cb->state.store(AssetState::Queued, std::memory_order_release);
        m_audios[key] = cb;
    }

    AudioHandle handle(cb);
    scheduleWorkerJob([this, cb, guid]() {
        cb->state.store(AssetState::LoadingCpu, std::memory_order_release);
        std::vector<std::uint8_t> bytes;
        std::filesystem::path watched;
        std::string logicalPath;
        std::string err;
        bool verified = false;
        if (!readCookedBytesByGuid(guid, AssetType::Audio, bytes, &watched, &logicalPath, &err,
                                   &verified)) {
            failControlBlock(cb, err);
            return;
        }
        auto audio = std::make_shared<CookedAudioData>();
        if (!CookedAudioData::deserialize(bytes, *audio, &err, !verified)) {
            failControlBlock(cb, "Cooked audio rejected: " + err);
            return;
        }
        Sha256Digest sha{};
        std::memcpy(sha.bytes.data(), bytes.data() + 36u, 32u);
        cb->logicalPath = logicalPath;
        completeControlBlock(cb, std::move(audio), sha, watched);
    });
    return handle;
}

AudioHandle AssetSystem::requestAudioAsync(const std::string& path)
{
    const std::string norm = AssetDatabase::normalizeLogicalPath(path);
    AssetGuid mappedGuid{};
    {
        std::lock_guard<std::mutex> mlock(m_mountMutex);
        if (!m_cookCache.cacheRoot().empty()) {
            if (const CookCacheEntry* e = m_cookCache.findByLogicalPath(norm)) {
                if (e->assetType == AssetType::Audio) {
                    mappedGuid = e->guid;
                }
            }
        }
        if (!mappedGuid.valid()) {
            for (auto it = m_paks.rbegin(); it != m_paks.rend(); ++it) {
                if (const PakEntryInfo* info = (*it)->findByLogicalPath(norm)) {
                    if (info->assetType == AssetType::Audio) {
                        mappedGuid = info->guid;
                        break;
                    }
                }
            }
        }
    }
    if (mappedGuid.valid()) {
        return requestAudioAsync(mappedGuid);
    }

    const std::string key = "path:" + norm;
    std::shared_ptr<detail::AssetControlBlock<CookedAudioData>> cb;
    {
        std::lock_guard<std::mutex> lock(m_tableMutex);
        if (const auto it = m_audios.find(key); it != m_audios.end()) {
            return AudioHandle(it->second);
        }
        if (m_audios.size() >= kMaxResidentAssets) {
            collectGarbageLocked();
            if (m_audios.size() >= kMaxResidentAssets) {
                return AudioHandle{};
            }
        }
        cb = std::make_shared<detail::AssetControlBlock<CookedAudioData>>();
        cb->logicalPath = norm;
        cb->cacheKey = key;
        cb->state.store(AssetState::Queued, std::memory_order_release);
        m_audios[key] = cb;
    }

    AudioHandle handle(cb);
    scheduleWorkerJob([this, cb, path]() {
        cb->state.store(AssetState::LoadingCpu, std::memory_order_release);
        std::vector<std::uint8_t> bytes;
        AssetGuid guid{};
        std::filesystem::path watched;
        std::string err;
        bool verified = false;
        if (readCookedBytesByPath(path, AssetType::Audio, bytes, &guid, &watched, &err,
                                  &verified)) {
            auto audio = std::make_shared<CookedAudioData>();
            if (!CookedAudioData::deserialize(bytes, *audio, &err, !verified)) {
                failControlBlock(cb, "Cooked audio rejected: " + err);
                return;
            }
            Sha256Digest sha{};
            std::memcpy(sha.bytes.data(), bytes.data() + 36u, 32u);
            cb->guid = audio->guid;
            completeControlBlock(cb, std::move(audio), sha, watched);
            return;
        }

        std::filesystem::path resolved;
        if (!AssetRoot::resolve(path, resolved) ||
            !readFileBounded(resolved, kMaxCookedAssetBytes, bytes)) {
            failControlBlock(cb, "Audio load failed: " + path);
            return;
        }
        auto audio = std::make_shared<CookedAudioData>();
        if (!decodeWavToCookedAudio(bytes, AssetGuid::fromPathDeterministic(path), path, false,
                                    false, false, *audio, &err)) {
            failControlBlock(cb, "WAV decode failed (" + err + "): " + path);
            return;
        }
        completeControlBlock(cb, std::move(audio));
    });
    return handle;
}

AudioHandle AssetSystem::loadAudio(const AssetGuid& guid)
{
    AudioHandle h = requestAudioAsync(guid);
    waitForAllAsyncLoads();
    return h;
}

AudioHandle AssetSystem::loadAudio(const std::string& path)
{
    AudioHandle h = requestAudioAsync(path);
    waitForAllAsyncLoads();
    return h;
}

// ===========================================================================
// Graphics / RHI Asset Loaders (Non-Headless)
// ===========================================================================

#if !defined(GE_HEADLESS) || GE_HEADLESS == 0

MeshHandle AssetSystem::requestMeshAsync(const AssetGuid& guid)
{
    const std::string key = "guid:" + guid.toString();
    std::shared_ptr<detail::AssetControlBlock<render::Mesh>> cb;
    {
        std::lock_guard<std::mutex> lock(m_tableMutex);
        if (const auto it = m_meshes.find(key); it != m_meshes.end()) {
            return MeshHandle(it->second);
        }
        if (!makeRoomLocked(kMaxResidentAssets)) {
            GE_LOG_ERROR("AssetSystem: mesh cache limit reached");
            return MeshHandle{};
        }
        cb = std::make_shared<detail::AssetControlBlock<render::Mesh>>();
        cb->guid = guid;
        cb->cacheKey = key;
        cb->state.store(AssetState::Queued, std::memory_order_release);
        m_meshes[key] = cb;
    }

    MeshHandle handle(cb);
    scheduleWorkerJob([this, cb, guid]() {
        cb->state.store(AssetState::LoadingCpu, std::memory_order_release);
        std::vector<std::uint8_t> bytes;
        std::filesystem::path watched;
        std::string logicalPath;
        std::string err;
        bool verified = false;
        if (!readCookedBytesByGuid(guid, AssetType::Mesh, bytes, &watched, &logicalPath, &err,
                                   &verified)) {
            failControlBlock(cb, err);
            return;
        }
        auto decoded = std::make_shared<CookedMeshData>();
        if (!CookedMeshData::deserialize(bytes, *decoded, &err, !verified)) {
            failControlBlock(cb, "Cooked mesh rejected: " + err);
            return;
        }
        cb->logicalPath = logicalPath;
        cb->state.store(AssetState::PendingGpu, std::memory_order_release);
        Sha256Digest sha{};
        std::memcpy(sha.bytes.data(), bytes.data() + 36u, 32u);

        enqueueGpuFinalizer([this, cb, decoded = std::move(decoded), sha, watched]() {
            try {
                auto gpuMesh = createRuntimeMeshFromCooked(m_device, *decoded);
                if (!gpuMesh) {
                    failControlBlock(cb, "Failed creating GPU mesh for " + cb->guid.toString());
                    return;
                }
                completeControlBlock(cb, std::move(gpuMesh), sha, watched);
            } catch (const std::exception& ex) {
                failControlBlock(cb, std::string("Mesh GPU upload exception: ") + ex.what());
            }
        });
    });
    return handle;
}

MeshHandle AssetSystem::requestMeshAsync(const std::string& path)
{
    const std::string norm = AssetDatabase::normalizeLogicalPath(path);
    AssetGuid mappedGuid{};
    {
        std::lock_guard<std::mutex> mlock(m_mountMutex);
        if (!m_cookCache.cacheRoot().empty()) {
            if (const CookCacheEntry* e = m_cookCache.findByLogicalPath(norm)) {
                if (e->assetType == AssetType::Mesh) {
                    mappedGuid = e->guid;
                }
            }
        }
        if (!mappedGuid.valid()) {
            for (auto it = m_paks.rbegin(); it != m_paks.rend(); ++it) {
                if (const PakEntryInfo* info = (*it)->findByLogicalPath(norm)) {
                    if (info->assetType == AssetType::Mesh) {
                        mappedGuid = info->guid;
                        break;
                    }
                }
            }
        }
    }
    if (mappedGuid.valid()) {
        return requestMeshAsync(mappedGuid);
    }

    const std::string key = "path:" + norm;
    std::shared_ptr<detail::AssetControlBlock<render::Mesh>> cb;
    {
        std::lock_guard<std::mutex> lock(m_tableMutex);
        if (const auto it = m_meshes.find(key); it != m_meshes.end()) {
            return MeshHandle(it->second);
        }
        if (!makeRoomLocked(kMaxResidentAssets)) {
            return MeshHandle{};
        }
        cb = std::make_shared<detail::AssetControlBlock<render::Mesh>>();
        cb->logicalPath = norm;
        cb->cacheKey = key;
        cb->state.store(AssetState::Queued, std::memory_order_release);
        m_meshes[key] = cb;
    }

    MeshHandle handle(cb);
    scheduleWorkerJob([this, cb, path]() {
        cb->state.store(AssetState::LoadingCpu, std::memory_order_release);
        std::vector<std::uint8_t> bytes;
        AssetGuid guid{};
        std::filesystem::path watched;
        std::string err;
        bool verified = false;
        if (!readCookedBytesByPath(path, AssetType::Mesh, bytes, &guid, &watched, &err,
                                   &verified)) {
            failControlBlock(cb, err);
            return;
        }
        auto decoded = std::make_shared<CookedMeshData>();
        if (!CookedMeshData::deserialize(bytes, *decoded, &err, !verified)) {
            failControlBlock(cb, "Cooked mesh rejected (" + err + "): " + path);
            return;
        }
        cb->guid = decoded->guid;
        cb->state.store(AssetState::PendingGpu, std::memory_order_release);
        Sha256Digest sha{};
        std::memcpy(sha.bytes.data(), bytes.data() + 36u, 32u);

        enqueueGpuFinalizer([this, cb, decoded = std::move(decoded), sha, watched]() {
            try {
                auto gpuMesh = createRuntimeMeshFromCooked(m_device, *decoded);
                if (!gpuMesh) {
                    failControlBlock(cb, "Failed creating GPU mesh for " + cb->logicalPath);
                    return;
                }
                completeControlBlock(cb, std::move(gpuMesh), sha, watched);
            } catch (const std::exception& ex) {
                failControlBlock(cb, std::string("Mesh GPU upload exception: ") + ex.what());
            }
        });
    });
    return handle;
}

TextureHandle AssetSystem::requestTextureAsync(const AssetGuid& guid)
{
    const std::string key = "guid:" + guid.toString();
    std::shared_ptr<detail::AssetControlBlock<rhi::ITexture>> cb;
    {
        std::lock_guard<std::mutex> lock(m_tableMutex);
        if (const auto it = m_textures.find(key); it != m_textures.end()) {
            return TextureHandle(it->second);
        }
        if (!makeRoomLocked(kMaxResidentAssets)) {
            GE_LOG_ERROR("AssetSystem: texture cache limit reached");
            return TextureHandle{};
        }
        cb = std::make_shared<detail::AssetControlBlock<rhi::ITexture>>();
        cb->guid = guid;
        cb->cacheKey = key;
        cb->state.store(AssetState::Queued, std::memory_order_release);
        m_textures[key] = cb;
    }

    TextureHandle handle(cb);
    scheduleWorkerJob([this, cb, guid]() {
        cb->state.store(AssetState::LoadingCpu, std::memory_order_release);
        std::vector<std::uint8_t> bytes;
        std::filesystem::path watched;
        std::string logicalPath;
        std::string err;
        bool verified = false;
        if (!readCookedBytesByGuid(guid, AssetType::Texture, bytes, &watched, &logicalPath, &err,
                                   &verified)) {
            failControlBlock(cb, err);
            return;
        }
        auto decoded = std::make_shared<CookedTextureData>();
        if (!CookedTextureData::deserialize(bytes, *decoded, &err, !verified)) {
            failControlBlock(cb, "Cooked texture rejected: " + err);
            return;
        }
        cb->logicalPath = logicalPath;
        cb->state.store(AssetState::PendingGpu, std::memory_order_release);
        Sha256Digest sha{};
        std::memcpy(sha.bytes.data(), bytes.data() + 36u, 32u);

        enqueueGpuFinalizer([this, cb, decoded = std::move(decoded), sha, watched]() {
            try {
                auto gpuTex = createRuntimeTextureFromCooked(m_device, *decoded);
                if (!gpuTex) {
                    failControlBlock(cb, "Failed creating GPU texture for " + cb->guid.toString());
                    return;
                }
                completeControlBlock(cb, std::move(gpuTex), sha, watched);
            } catch (const std::exception& ex) {
                failControlBlock(cb, std::string("Texture GPU upload exception: ") + ex.what());
            }
        });
    });
    return handle;
}

TextureHandle AssetSystem::requestTextureAsync(const std::string& path,
                                               render::TextureColorSpace colorSpace)
{
    const std::string norm = AssetDatabase::normalizeLogicalPath(path);
    AssetGuid mappedGuid{};
    {
        std::lock_guard<std::mutex> mlock(m_mountMutex);
        if (!m_cookCache.cacheRoot().empty()) {
            if (const CookCacheEntry* entry = m_cookCache.findByLogicalPath(norm)) {
                if (entry->assetType == AssetType::Texture) {
                    mappedGuid = entry->guid;
                }
            }
        }
        if (!mappedGuid.valid()) {
            for (auto it = m_paks.rbegin(); it != m_paks.rend(); ++it) {
                if (const PakEntryInfo* info = (*it)->findByLogicalPath(norm)) {
                    if (info->assetType == AssetType::Texture) {
                        mappedGuid = info->guid;
                        break;
                    }
                }
            }
        }
    }
    if (mappedGuid.valid()) {
        return requestTextureAsync(mappedGuid);
    }

    const std::string key =
        "path:" + path + "#" + std::to_string(static_cast<unsigned int>(colorSpace));
    std::shared_ptr<detail::AssetControlBlock<rhi::ITexture>> cb;
    {
        std::lock_guard<std::mutex> lock(m_tableMutex);
        if (const auto it = m_textures.find(key); it != m_textures.end()) {
            return TextureHandle(it->second);
        }
        if (!makeRoomLocked(kMaxResidentAssets)) {
            GE_LOG_ERROR("AssetSystem: texture cache limit reached (" << kMaxResidentAssets
                                                                      << " live entries)");
            return TextureHandle{};
        }
        cb = std::make_shared<detail::AssetControlBlock<rhi::ITexture>>();
        cb->logicalPath = path;
        cb->cacheKey = key;
        cb->state.store(AssetState::Queued, std::memory_order_release);
        m_textures[key] = cb;
    }

    const bool supportsBC7 = m_device.capabilities().supportsBC7;
    const bool supportsBC5 = m_device.capabilities().supportsBC5;

    TextureHandle handle(cb);
    scheduleWorkerJob([this, cb, path, colorSpace, supportsBC7, supportsBC5]() {
        cb->state.store(AssetState::LoadingCpu, std::memory_order_release);

        // 1. Check explicit `.getex` inside AssetRoot
        std::vector<std::uint8_t> cookedBytes;
        AssetGuid cookedGuid{};
        std::filesystem::path watched;
        std::string err;
        bool verified = false;
        if (readCookedBytesByPath(path, AssetType::Texture, cookedBytes, &cookedGuid, &watched,
                                  &err, &verified)) {
            auto decoded = std::make_shared<CookedTextureData>();
            if (!CookedTextureData::deserialize(cookedBytes, *decoded, &err, !verified)) {
                failControlBlock(cb, "Cooked texture rejected (" + err + "): " + path);
                return;
            }
            cb->guid = decoded->guid;
            cb->state.store(AssetState::PendingGpu, std::memory_order_release);
            Sha256Digest sha{};
            std::memcpy(sha.bytes.data(), cookedBytes.data() + 36u, 32u);
            enqueueGpuFinalizer([this, cb, decoded = std::move(decoded), sha, watched]() {
                try {
                    auto gpuTex = createRuntimeTextureFromCooked(m_device, *decoded);
                    if (!gpuTex) {
                        failControlBlock(cb, "Failed creating RHI texture for " + cb->logicalPath);
                        return;
                    }
                    completeControlBlock(cb, std::move(gpuTex), sha, watched);
                } catch (const std::exception& ex) {
                    failControlBlock(cb, std::string("Texture GPU upload exception: ") + ex.what());
                }
            });
            return;
        }

        // 2. Fallback: loose AssetRoot file decoded on worker thread (TGA / KTX2 / PNG / JPG)
        std::filesystem::path resolved;
        if (!AssetRoot::resolve(path, resolved)) {
            failControlBlock(cb, "Invalid or escaping texture path: " + path);
            return;
        }
        std::vector<std::uint8_t> rawBytes;
        if (!readFileBounded(resolved, kMaxTextureFileBytes, rawBytes)) {
            failControlBlock(cb, "Failed reading texture file: " + path);
            return;
        }

        const std::string ext = lowercaseExt(resolved);
        if (ext == ".tga") {
            auto tga = std::make_shared<TgaImage>();
            std::string tgaErr;
            if (!decodeTga(rawBytes.data(), rawBytes.size(), *tga, tgaErr)) {
                failControlBlock(cb, "TGA rejected (" + tgaErr + "): " + path);
                return;
            }
            cb->state.store(AssetState::PendingGpu, std::memory_order_release);
            enqueueGpuFinalizer([this, cb, tga = std::move(tga), path, colorSpace]() {
                try {
                    const std::uint32_t mips = render::computeMipCount(tga->width, tga->height);
                    rhi::TextureDesc desc{};
                    desc.dimension = rhi::TextureDimension::Tex2D;
                    desc.format = (colorSpace == render::TextureColorSpace::SrgbColor)
                                      ? rhi::TextureFormat::SRGB8_ALPHA8
                                      : rhi::TextureFormat::RGBA8_UNORM;
                    desc.width = tga->width;
                    desc.height = tga->height;
                    desc.mipLevels = mips;
                    desc.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::TransferDst;
                    desc.debugName = path;
                    auto tex = m_device.createTexture(desc, tga->pixels.data(), tga->pixels.size());
                    if (mips > 1u) {
                        tex->generateMipmaps();
                    }
                    completeControlBlock(cb, std::move(tex));
                } catch (const std::exception& ex) {
                    failControlBlock(cb, "TGA upload failed for " + path + ": " + ex.what());
                }
            });
        } else if (ext == ".ktx2") {
            auto decoded = std::make_shared<CookedTextureData>();
            std::string ktxErr;
            if (!decodeKtx2CpuOnly(rawBytes.data(), rawBytes.size(), colorSpace, supportsBC7,
                                   supportsBC5, path, *decoded, &ktxErr)) {
                failControlBlock(cb, "KTX2 rejected (" + ktxErr + "): " + path);
                return;
            }
            cb->state.store(AssetState::PendingGpu, std::memory_order_release);
            enqueueGpuFinalizer([this, cb, decoded = std::move(decoded)]() {
                try {
                    auto tex = createRuntimeTextureFromCooked(m_device, *decoded);
                    if (!tex) {
                        failControlBlock(cb, "KTX2 GPU upload failed");
                        return;
                    }
                    completeControlBlock(cb, std::move(tex));
                } catch (const std::exception& ex) {
                    failControlBlock(cb, std::string("KTX2 upload exception: ") + ex.what());
                }
            });
        } else {
            int w = 0;
            int h = 0;
            int comp = 0;
            stbi_uc* px = stbi_load_from_memory(rawBytes.data(), static_cast<int>(rawBytes.size()),
                                                &w, &h, &comp, 4);
            if (px == nullptr || w <= 0 || h <= 0) {
                failControlBlock(cb, "Image decode failed: " + path);
                return;
            }
            auto pixelVec = std::make_shared<std::vector<std::uint8_t>>(
                px, px + static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4u);
            stbi_image_free(px);
            const auto uw = static_cast<std::uint32_t>(w);
            const auto uh = static_cast<std::uint32_t>(h);

            cb->state.store(AssetState::PendingGpu, std::memory_order_release);
            enqueueGpuFinalizer(
                [this, cb, pixelVec = std::move(pixelVec), uw, uh, path, colorSpace]() {
                    try {
                        const std::uint32_t mips = render::computeMipCount(uw, uh);
                        rhi::TextureDesc desc{};
                        desc.dimension = rhi::TextureDimension::Tex2D;
                        desc.format = (colorSpace == render::TextureColorSpace::SrgbColor)
                                          ? rhi::TextureFormat::SRGB8_ALPHA8
                                          : rhi::TextureFormat::RGBA8_UNORM;
                        desc.width = uw;
                        desc.height = uh;
                        desc.mipLevels = mips;
                        desc.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::TransferDst;
                        desc.debugName = path;
                        auto tex = m_device.createTexture(desc, pixelVec->data(), pixelVec->size());
                        if (mips > 1u) {
                            tex->generateMipmaps();
                        }
                        completeControlBlock(cb, std::move(tex));
                    } catch (const std::exception& ex) {
                        failControlBlock(cb, "Image upload failed for " + path + ": " + ex.what());
                    }
                });
        }
    });
    return handle;
}

MaterialHandle AssetSystem::requestMaterialAsync(const AssetGuid& guid)
{
    const std::string key = "guid:" + guid.toString();
    std::shared_ptr<detail::AssetControlBlock<render::Material>> cb;
    {
        std::lock_guard<std::mutex> lock(m_tableMutex);
        if (const auto it = m_materials.find(key); it != m_materials.end()) {
            return MaterialHandle(it->second);
        }
        if (!makeRoomLocked(kMaxResidentAssets)) {
            return MaterialHandle{};
        }
        cb = std::make_shared<detail::AssetControlBlock<render::Material>>();
        cb->guid = guid;
        cb->cacheKey = key;
        cb->state.store(AssetState::Queued, std::memory_order_release);
        m_materials[key] = cb;
    }

    MaterialHandle handle(cb);
    scheduleWorkerJob([this, cb, guid]() {
        cb->state.store(AssetState::LoadingCpu, std::memory_order_release);
        std::vector<std::uint8_t> bytes;
        std::filesystem::path watched;
        std::string logicalPath;
        std::string err;
        bool verified = false;
        if (!readCookedBytesByGuid(guid, AssetType::Material, bytes, &watched, &logicalPath, &err,
                                   &verified)) {
            failControlBlock(cb, err);
            return;
        }
        auto decoded = std::make_shared<CookedMaterialData>();
        if (!CookedMaterialData::deserialize(bytes, *decoded, &err, !verified)) {
            failControlBlock(cb, "Cooked material rejected: " + err);
            return;
        }
        // Kick off async worker-thread CPU decodes for all referenced texture GUIDs!
        struct DepTextures {
            TextureHandle baseColor;
            TextureHandle metallicRoughness;
            TextureHandle normal;
            TextureHandle occlusion;
            TextureHandle emissive;
        };
        auto deps = std::make_shared<DepTextures>();
        if (decoded->baseColorTexGuid.valid()) {
            deps->baseColor = requestTextureAsync(decoded->baseColorTexGuid);
        } else if (!decoded->baseColorTexPath.empty()) {
            deps->baseColor = requestTextureAsync(decoded->baseColorTexPath,
                                                  render::TextureColorSpace::SrgbColor);
        }
        if (decoded->metallicRoughnessTexGuid.valid()) {
            deps->metallicRoughness = requestTextureAsync(decoded->metallicRoughnessTexGuid);
        } else if (!decoded->metallicRoughnessTexPath.empty()) {
            deps->metallicRoughness = requestTextureAsync(decoded->metallicRoughnessTexPath,
                                                          render::TextureColorSpace::LinearData);
        }
        if (decoded->normalTexGuid.valid()) {
            deps->normal = requestTextureAsync(decoded->normalTexGuid);
        } else if (!decoded->normalTexPath.empty()) {
            deps->normal = requestTextureAsync(decoded->normalTexPath,
                                               render::TextureColorSpace::LinearNormalMap);
        }
        if (decoded->occlusionTexGuid.valid()) {
            deps->occlusion = requestTextureAsync(decoded->occlusionTexGuid);
        } else if (!decoded->occlusionTexPath.empty()) {
            deps->occlusion = requestTextureAsync(decoded->occlusionTexPath,
                                                  render::TextureColorSpace::LinearData);
        }
        if (decoded->emissiveTexGuid.valid()) {
            deps->emissive = requestTextureAsync(decoded->emissiveTexGuid);
        } else if (!decoded->emissiveTexPath.empty()) {
            deps->emissive =
                requestTextureAsync(decoded->emissiveTexPath, render::TextureColorSpace::SrgbColor);
        }

        cb->logicalPath = logicalPath;
        cb->state.store(AssetState::PendingGpu, std::memory_order_release);
        Sha256Digest sha{};
        std::memcpy(sha.bytes.data(), bytes.data() + 36u, 32u);

        enqueueGpuFinalizer([this, cb, decoded = std::move(decoded), deps = std::move(deps), sha,
                             watched]() mutable {
            // If any dependency texture is still decoding on a worker thread, re-queue
            // this material finalizer behind it without blocking the render thread!
            if (deps->baseColor.isPending() || deps->metallicRoughness.isPending() ||
                deps->normal.isPending() || deps->occlusion.isPending() ||
                deps->emissive.isPending()) {
                enqueueGpuFinalizer([cb, decoded = std::move(decoded), deps = std::move(deps), sha,
                                     watched]() mutable {
                    auto mat = createRuntimeMaterialFromCooked(*decoded);
                    mat->baseColorTexture = deps->baseColor.get();
                    mat->metallicRoughnessTexture = deps->metallicRoughness.get();
                    mat->normalTexture = deps->normal.get();
                    mat->occlusionTexture = deps->occlusion.get();
                    mat->emissiveTexture = deps->emissive.get();
                    {
                        std::lock_guard<std::mutex> rlock(cb->mutex);
                        cb->lastMaterialSpec = *decoded;
                    }
                    completeControlBlock(cb, std::move(mat), sha, watched);
                });
                return;
            }

            auto mat = createRuntimeMaterialFromCooked(*decoded);
            mat->baseColorTexture = deps->baseColor.get();
            mat->metallicRoughnessTexture = deps->metallicRoughness.get();
            mat->normalTexture = deps->normal.get();
            mat->occlusionTexture = deps->occlusion.get();
            mat->emissiveTexture = deps->emissive.get();
            {
                std::lock_guard<std::mutex> rlock(cb->mutex);
                cb->lastMaterialSpec = *decoded;
            }
            completeControlBlock(cb, std::move(mat), sha, watched);
        });
    });
    return handle;
}

MaterialHandle AssetSystem::requestMaterialAsync(const std::string& path)
{
    const std::string norm = AssetDatabase::normalizeLogicalPath(path);
    AssetGuid mappedGuid{};
    {
        std::lock_guard<std::mutex> mlock(m_mountMutex);
        if (!m_cookCache.cacheRoot().empty()) {
            if (const CookCacheEntry* e = m_cookCache.findByLogicalPath(norm)) {
                if (e->assetType == AssetType::Material) {
                    mappedGuid = e->guid;
                }
            }
        }
        if (!mappedGuid.valid()) {
            for (auto it = m_paks.rbegin(); it != m_paks.rend(); ++it) {
                if (const PakEntryInfo* info = (*it)->findByLogicalPath(norm)) {
                    if (info->assetType == AssetType::Material) {
                        mappedGuid = info->guid;
                        break;
                    }
                }
            }
        }
    }
    if (mappedGuid.valid()) {
        return requestMaterialAsync(mappedGuid);
    }

    const std::string key = "path:" + norm;
    std::shared_ptr<detail::AssetControlBlock<render::Material>> cb;
    {
        std::lock_guard<std::mutex> lock(m_tableMutex);
        if (const auto it = m_materials.find(key); it != m_materials.end()) {
            return MaterialHandle(it->second);
        }
        if (!makeRoomLocked(kMaxResidentAssets)) {
            return MaterialHandle{};
        }
        cb = std::make_shared<detail::AssetControlBlock<render::Material>>();
        cb->logicalPath = norm;
        cb->cacheKey = key;
        cb->state.store(AssetState::Queued, std::memory_order_release);
        m_materials[key] = cb;
    }

    MaterialHandle handle(cb);
    scheduleWorkerJob([this, cb, path]() {
        cb->state.store(AssetState::LoadingCpu, std::memory_order_release);
        std::vector<std::uint8_t> bytes;
        AssetGuid guid{};
        std::filesystem::path watched;
        std::string err;
        bool verified = false;
        if (!readCookedBytesByPath(path, AssetType::Material, bytes, &guid, &watched, &err,
                                   &verified)) {
            failControlBlock(cb, err);
            return;
        }
        auto decoded = std::make_shared<CookedMaterialData>();
        if (!CookedMaterialData::deserialize(bytes, *decoded, &err, !verified)) {
            failControlBlock(cb, "Cooked material rejected: " + err);
            return;
        }
        cb->guid = decoded->guid;
        cb->state.store(AssetState::PendingGpu, std::memory_order_release);
        Sha256Digest sha{};
        std::memcpy(sha.bytes.data(), bytes.data() + 36u, 32u);

        enqueueGpuFinalizer([this, cb, decoded = std::move(decoded), sha, watched]() {
            auto resolver = [this](const AssetGuid& texGuid, std::string_view texPath,
                                   render::TextureColorSpace cs) -> std::shared_ptr<rhi::ITexture> {
                if (texGuid.valid()) {
                    if (auto h = loadTexture(texGuid)) {
                        return h.get();
                    }
                }
                if (!texPath.empty()) {
                    if (auto h = loadTexture(std::string(texPath), cs)) {
                        return h.get();
                    }
                }
                return nullptr;
            };
            auto mat = createRuntimeMaterialFromCooked(*decoded, resolver);
            {
                std::lock_guard<std::mutex> rlock(cb->mutex);
                cb->lastMaterialSpec = *decoded;
            }
            completeControlBlock(cb, std::move(mat), sha, watched);
        });
    });
    return handle;
}

ShaderHandle AssetSystem::requestShaderAsync(const AssetGuid& guid,
                                             const render::ShaderPermutationSet& permutations)
{
    const std::string permKey = permutations.canonicalKey();
    const std::string key = "guid:" + guid.toString() + "|" + permKey;
    std::shared_ptr<detail::AssetControlBlock<render::ShaderVariant>> cb;
    {
        std::lock_guard<std::mutex> lock(m_tableMutex);
        if (const auto it = m_shaders.find(key); it != m_shaders.end()) {
            return ShaderHandle(it->second);
        }
        if (!makeRoomLocked(kMaxResidentAssets)) {
            return ShaderHandle{};
        }
        cb = std::make_shared<detail::AssetControlBlock<render::ShaderVariant>>();
        cb->guid = guid;
        cb->cacheKey = key;
        cb->permutationKey = permKey;
        cb->state.store(AssetState::Queued, std::memory_order_release);
        m_shaders[key] = cb;
    }

    ShaderHandle handle(cb);
    scheduleWorkerJob([this, cb, guid, permKey]() {
        cb->state.store(AssetState::LoadingCpu, std::memory_order_release);
        std::vector<std::uint8_t> bytes;
        std::filesystem::path watched;
        std::string logicalPath;
        std::string err;
        bool verified = false;
        if (!readCookedBytesByGuid(guid, AssetType::Shader, bytes, &watched, &logicalPath, &err,
                                   &verified)) {
            failControlBlock(cb, err);
            return;
        }
        auto decoded = std::make_shared<CookedShaderData>();
        if (!CookedShaderData::deserialize(bytes, *decoded, &err, !verified)) {
            failControlBlock(cb, "Cooked shader rejected: " + err);
            return;
        }
        cb->logicalPath = logicalPath;
        cb->state.store(AssetState::PendingGpu, std::memory_order_release);
        Sha256Digest sha{};
        std::memcpy(sha.bytes.data(), bytes.data() + 36u, 32u);

        enqueueGpuFinalizer([this, cb, decoded = std::move(decoded), permKey, sha, watched]() {
            try {
                auto variant = createRuntimeShaderFromCooked(m_device, *decoded, permKey);
                if (!variant) {
                    failControlBlock(cb, "Failed compiling cooked shader " + cb->guid.toString());
                    return;
                }
                completeControlBlock(cb, std::move(variant), sha, watched);
            } catch (const std::exception& ex) {
                failControlBlock(cb, std::string("Cooked shader compile failed: ") + ex.what());
            }
        });
    });
    return handle;
}

ShaderHandle AssetSystem::requestShaderAsync(const std::string& vertOrCookedPath,
                                             const std::string& fragPath,
                                             const render::ShaderPermutationSet& permutations)
{
    const std::string norm = AssetDatabase::normalizeLogicalPath(vertOrCookedPath);
    AssetGuid mappedGuid{};
    {
        std::lock_guard<std::mutex> mlock(m_mountMutex);
        if (!m_cookCache.cacheRoot().empty()) {
            if (const CookCacheEntry* e = m_cookCache.findByLogicalPath(norm)) {
                if (e->assetType == AssetType::Shader) {
                    mappedGuid = e->guid;
                }
            }
        }
        if (!mappedGuid.valid()) {
            for (auto it = m_paks.rbegin(); it != m_paks.rend(); ++it) {
                if (const PakEntryInfo* info = (*it)->findByLogicalPath(norm)) {
                    if (info->assetType == AssetType::Shader) {
                        mappedGuid = info->guid;
                        break;
                    }
                }
            }
        }
    }
    if (mappedGuid.valid()) {
        return requestShaderAsync(mappedGuid, permutations);
    }

    const std::string permKey = permutations.canonicalKey();
    const std::string key = "path:" + vertOrCookedPath + "|" + fragPath + "|" + permKey;
    std::shared_ptr<detail::AssetControlBlock<render::ShaderVariant>> cb;
    {
        std::lock_guard<std::mutex> lock(m_tableMutex);
        if (const auto it = m_shaders.find(key); it != m_shaders.end()) {
            return ShaderHandle(it->second);
        }
        if (!makeRoomLocked(kMaxResidentAssets)) {
            return ShaderHandle{};
        }
        cb = std::make_shared<detail::AssetControlBlock<render::ShaderVariant>>();
        cb->logicalPath = vertOrCookedPath;
        cb->cacheKey = key;
        cb->permutationKey = permKey;
        cb->state.store(AssetState::Queued, std::memory_order_release);
        m_shaders[key] = cb;
    }

    ShaderHandle handle(cb);
    scheduleWorkerJob([this, cb, vertOrCookedPath, fragPath, permutations, permKey]() {
        cb->state.store(AssetState::LoadingCpu, std::memory_order_release);

        // 1. Check explicit `.geshader` file in AssetRoot
        std::vector<std::uint8_t> cookedBytes;
        AssetGuid guid{};
        std::filesystem::path watched;
        std::string err;
        bool verified = false;
        if (readCookedBytesByPath(vertOrCookedPath, AssetType::Shader, cookedBytes, &guid, &watched,
                                  &err, &verified)) {
            auto decoded = std::make_shared<CookedShaderData>();
            if (!CookedShaderData::deserialize(cookedBytes, *decoded, &err, !verified)) {
                failControlBlock(cb, "Cooked shader rejected: " + err);
                return;
            }
            cb->guid = decoded->guid;
            cb->state.store(AssetState::PendingGpu, std::memory_order_release);
            Sha256Digest sha{};
            std::memcpy(sha.bytes.data(), cookedBytes.data() + 36u, 32u);
            enqueueGpuFinalizer([this, cb, decoded = std::move(decoded), permKey, sha, watched]() {
                try {
                    auto variant = createRuntimeShaderFromCooked(m_device, *decoded, permKey);
                    if (!variant) {
                        failControlBlock(cb, "Cooked shader compile failed");
                        return;
                    }
                    completeControlBlock(cb, std::move(variant), sha, watched);
                } catch (const std::exception& ex) {
                    failControlBlock(cb, std::string("Shader compile error: ") + ex.what());
                }
            });
            return;
        }

        // 2. Fallback: preprocess loose GLSL sources on worker thread, compile on main thread!
        try {
            auto preVert =
                render::ShaderPreprocessor::preprocessAsset(vertOrCookedPath, permutations);
            auto preFrag = render::ShaderPreprocessor::preprocessAsset(fragPath, permutations);
            cb->state.store(AssetState::PendingGpu, std::memory_order_release);
            enqueueGpuFinalizer([this, cb, vertOrCookedPath, fragPath, permutations,
                                 vs = std::move(preVert.source), fs = std::move(preFrag.source)]() {
                try {
                    (void)vs;
                    (void)fs;
                    auto variant =
                        m_shaderSystem.loadGraphics(vertOrCookedPath, fragPath, permutations);
                    completeControlBlock(cb, std::move(variant));
                } catch (const std::exception& ex) {
                    failControlBlock(cb, std::string("Shader load failed: ") + ex.what());
                }
            });
        } catch (const std::exception& ex) {
            failControlBlock(cb, std::string("Shader preprocess failed: ") + ex.what());
        }
    });
    return handle;
}

SceneAssetHandle AssetSystem::requestSceneAsync(const AssetGuid& guid)
{
    const std::string key = "guid:" + guid.toString();
    std::shared_ptr<detail::AssetControlBlock<render::GltfSceneAsset>> cb;
    {
        std::lock_guard<std::mutex> lock(m_tableMutex);
        if (const auto it = m_scenes.find(key); it != m_scenes.end()) {
            return SceneAssetHandle(it->second);
        }
        if (!makeRoomLocked(kMaxResidentAssets)) {
            return SceneAssetHandle{};
        }
        cb = std::make_shared<detail::AssetControlBlock<render::GltfSceneAsset>>();
        cb->guid = guid;
        cb->cacheKey = key;
        cb->state.store(AssetState::Queued, std::memory_order_release);
        m_scenes[key] = cb;
    }

    SceneAssetHandle handle(cb);
    scheduleWorkerJob([this, cb, guid]() {
        cb->state.store(AssetState::LoadingCpu, std::memory_order_release);
        std::vector<std::uint8_t> bytes;
        std::filesystem::path watched;
        std::string logicalPath;
        std::string err;
        bool verified = false;
        if (!readCookedBytesByGuid(guid, AssetType::Scene, bytes, &watched, &logicalPath, &err,
                                   &verified)) {
            failControlBlock(cb, err);
            return;
        }
        auto decoded = std::make_shared<CookedSceneData>();
        if (!CookedSceneData::deserialize(bytes, *decoded, &err, !verified)) {
            failControlBlock(cb, "Cooked scene rejected: " + err);
            return;
        }

        // Fan out async worker-thread CPU decodes for ALL referenced external textures
        // across JobSystem worker cores in parallel!
        std::unordered_set<AssetGuid> embeddedTexGuids;
        embeddedTexGuids.reserve(decoded->embeddedTextures.size());
        for (const CookedTextureData& et : decoded->embeddedTextures) {
            if (et.guid.valid()) {
                embeddedTexGuids.insert(et.guid);
            }
        }
        auto extTexHandles = std::make_shared<std::unordered_map<AssetGuid, TextureHandle>>();
        auto queueTexIfNeeded = [&](const AssetGuid& tg) {
            if (tg.valid() && embeddedTexGuids.find(tg) == embeddedTexGuids.end() &&
                extTexHandles->find(tg) == extTexHandles->end()) {
                extTexHandles->emplace(tg, requestTextureAsync(tg));
            }
        };
        for (const CookedMaterialData& cm : decoded->embeddedMaterials) {
            queueTexIfNeeded(cm.baseColorTexGuid);
            queueTexIfNeeded(cm.metallicRoughnessTexGuid);
            queueTexIfNeeded(cm.normalTexGuid);
            queueTexIfNeeded(cm.occlusionTexGuid);
            queueTexIfNeeded(cm.emissiveTexGuid);
        }

        cb->logicalPath = logicalPath;
        cb->state.store(AssetState::PendingGpu, std::memory_order_release);
        Sha256Digest sha{};
        std::memcpy(sha.bytes.data(), bytes.data() + 36u, 32u);

        auto finalizeScene = std::make_shared<std::function<void()>>();
        *finalizeScene = [this, cb, decoded = std::move(decoded), extTexHandles, sha, watched,
                          finalizeScene]() mutable {
            for (const auto& [tg, th] : *extTexHandles) {
                (void)tg;
                if (th.isPending()) {
                    enqueueGpuFinalizer(*finalizeScene);
                    return;
                }
            }
            try {
                auto resolver =
                    [this, extTexHandles](
                        const AssetGuid& texGuid, std::string_view texPath,
                        render::TextureColorSpace cs) -> std::shared_ptr<rhi::ITexture> {
                    if (texGuid.valid()) {
                        if (const auto it = extTexHandles->find(texGuid);
                            it != extTexHandles->end()) {
                            return it->second.get();
                        }
                        if (auto h = loadTexture(texGuid)) {
                            return h.get();
                        }
                    }
                    if (!texPath.empty()) {
                        if (auto h = loadTexture(std::string(texPath), cs)) {
                            return h.get();
                        }
                    }
                    return nullptr;
                };
                auto sceneAsset = createRuntimeSceneAssetFromCooked(m_device, *decoded, resolver);
                if (!sceneAsset) {
                    failControlBlock(cb, "Failed hydrating runtime scene");
                    *finalizeScene = nullptr;
                    return;
                }
                completeControlBlock(cb, std::move(sceneAsset), sha, watched);
            } catch (const std::exception& ex) {
                failControlBlock(cb, std::string("Scene GPU upload exception: ") + ex.what());
            }
            *finalizeScene = nullptr;
        };
        enqueueGpuFinalizer(*finalizeScene);
    });
    return handle;
}

SceneAssetHandle AssetSystem::requestSceneAsync(const std::string& path,
                                                const render::GltfImportOptions& options)
{
    const std::string norm = AssetDatabase::normalizeLogicalPath(path);
    AssetGuid mappedGuid{};
    {
        std::lock_guard<std::mutex> mlock(m_mountMutex);
        if (!m_cookCache.cacheRoot().empty()) {
            if (const CookCacheEntry* e = m_cookCache.findByLogicalPath(norm)) {
                if (e->assetType == AssetType::Scene) {
                    mappedGuid = e->guid;
                }
            }
        }
        if (!mappedGuid.valid()) {
            for (auto it = m_paks.rbegin(); it != m_paks.rend(); ++it) {
                if (const PakEntryInfo* info = (*it)->findByLogicalPath(norm)) {
                    if (info->assetType == AssetType::Scene) {
                        mappedGuid = info->guid;
                        break;
                    }
                }
            }
        }
    }
    if (mappedGuid.valid()) {
        return requestSceneAsync(mappedGuid);
    }

    const std::string key = "path:" + norm;
    std::shared_ptr<detail::AssetControlBlock<render::GltfSceneAsset>> cb;
    {
        std::lock_guard<std::mutex> lock(m_tableMutex);
        if (const auto it = m_scenes.find(key); it != m_scenes.end()) {
            return SceneAssetHandle(it->second);
        }
        if (!makeRoomLocked(kMaxResidentAssets)) {
            return SceneAssetHandle{};
        }
        cb = std::make_shared<detail::AssetControlBlock<render::GltfSceneAsset>>();
        cb->logicalPath = norm;
        cb->cacheKey = key;
        cb->state.store(AssetState::Queued, std::memory_order_release);
        m_scenes[key] = cb;
    }

    SceneAssetHandle handle(cb);
    scheduleWorkerJob([this, cb, path, options]() {
        cb->state.store(AssetState::LoadingCpu, std::memory_order_release);
        std::vector<std::uint8_t> cookedBytes;
        AssetGuid guid{};
        std::filesystem::path watched;
        std::string err;
        if (readCookedBytesByPath(path, AssetType::Scene, cookedBytes, &guid, &watched, &err)) {
            CookedBinaryHeader hdr{};
            std::span<const std::uint8_t> payload{};
            auto decoded = std::make_shared<CookedSceneData>();
            if (!unpackCookedBinaryEnvelope(cookedBytes, hdr, payload, &err) ||
                !CookedSceneData::deserialize(cookedBytes, *decoded, &err)) {
                failControlBlock(cb, "Cooked scene rejected: " + err);
                return;
            }
            cb->guid = hdr.guid;
            cb->state.store(AssetState::PendingGpu, std::memory_order_release);
            const Sha256Digest sha = hdr.payloadSha256;
            enqueueGpuFinalizer([this, cb, decoded = std::move(decoded), sha, watched]() {
                try {
                    auto sceneAsset = createRuntimeSceneAssetFromCooked(m_device, *decoded);
                    if (!sceneAsset) {
                        failControlBlock(cb, "Failed hydrating runtime scene");
                        return;
                    }
                    completeControlBlock(cb, std::move(sceneAsset), sha, watched);
                } catch (const std::exception& ex) {
                    failControlBlock(cb, std::string("Scene GPU upload exception: ") + ex.what());
                }
            });
            return;
        }

        // Loose glTF fallback finalized on main thread
        cb->state.store(AssetState::PendingGpu, std::memory_order_release);
        enqueueGpuFinalizer([this, cb, path, options]() {
            std::string gltfErr;
            auto asset = render::GltfImporter::loadFromAsset(m_device, path, options, &gltfErr);
            if (!asset) {
                failControlBlock(cb, "glTF load failed (" + gltfErr + "): " + path);
                return;
            }
            completeControlBlock(cb, std::move(asset));
        });
    });
    return handle;
}

// ===========================================================================
// Synchronous Main-Thread Convenience Loaders
// ===========================================================================

MeshHandle AssetSystem::loadMesh(const AssetGuid& guid)
{
    MeshHandle h = requestMeshAsync(guid);
    waitForAllAsyncLoads();
    return h;
}

MeshHandle AssetSystem::loadMesh(const std::string& path)
{
    MeshHandle h = requestMeshAsync(path);
    waitForAllAsyncLoads();
    return h;
}

TextureHandle AssetSystem::loadTexture(const AssetGuid& guid)
{
    TextureHandle h = requestTextureAsync(guid);
    waitForAllAsyncLoads();
    return h;
}

TextureHandle AssetSystem::loadTexture(const std::string& path,
                                       render::TextureColorSpace colorSpace)
{
    TextureHandle h = requestTextureAsync(path, colorSpace);
    waitForAllAsyncLoads();
    return h;
}

MaterialHandle AssetSystem::loadMaterial(const AssetGuid& guid)
{
    MaterialHandle h = requestMaterialAsync(guid);
    waitForAllAsyncLoads();
    return h;
}

MaterialHandle AssetSystem::loadMaterial(const std::string& path)
{
    MaterialHandle h = requestMaterialAsync(path);
    waitForAllAsyncLoads();
    return h;
}

ShaderHandle AssetSystem::loadShader(const AssetGuid& guid,
                                     const render::ShaderPermutationSet& permutations)
{
    ShaderHandle h = requestShaderAsync(guid, permutations);
    waitForAllAsyncLoads();
    return h;
}

ShaderHandle AssetSystem::loadShader(const std::string& vertOrCookedPath,
                                     const std::string& fragPath,
                                     const render::ShaderPermutationSet& permutations)
{
    ShaderHandle h = requestShaderAsync(vertOrCookedPath, fragPath, permutations);
    waitForAllAsyncLoads();
    return h;
}

SceneAssetHandle AssetSystem::loadScene(const AssetGuid& guid)
{
    SceneAssetHandle h = requestSceneAsync(guid);
    waitForAllAsyncLoads();
    return h;
}

SceneAssetHandle AssetSystem::loadScene(const std::string& path,
                                        const render::GltfImportOptions& options)
{
    SceneAssetHandle h = requestSceneAsync(path, options);
    waitForAllAsyncLoads();
    return h;
}

void AssetSystem::propagateReloadedTextureToMaterials(
    const AssetGuid& texGuid, const std::shared_ptr<rhi::ITexture>& newTexture)
{
    if (!texGuid.valid() || !newTexture) {
        return;
    }

    std::vector<std::shared_ptr<detail::AssetControlBlock<render::Material>>> matBlocks;
    {
        std::lock_guard<std::mutex> lock(m_tableMutex);
        matBlocks.reserve(m_materials.size());
        for (const auto& [k, cb] : m_materials) {
            (void)k;
            if (cb->state.load(std::memory_order_acquire) == AssetState::Ready) {
                matBlocks.push_back(cb);
            }
        }
    }

    for (const auto& mcb : matBlocks) {
        bool touched = false;
        {
            std::lock_guard<std::mutex> rlock(mcb->mutex);
            if (!mcb->resource) {
                continue;
            }
            if (mcb->lastMaterialSpec.baseColorTexGuid == texGuid) {
                mcb->resource->baseColorTexture = newTexture;
                touched = true;
            }
            if (mcb->lastMaterialSpec.metallicRoughnessTexGuid == texGuid) {
                mcb->resource->metallicRoughnessTexture = newTexture;
                touched = true;
            }
            if (mcb->lastMaterialSpec.normalTexGuid == texGuid) {
                mcb->resource->normalTexture = newTexture;
                touched = true;
            }
            if (mcb->lastMaterialSpec.occlusionTexGuid == texGuid) {
                mcb->resource->occlusionTexture = newTexture;
                touched = true;
            }
            if (mcb->lastMaterialSpec.emissiveTexGuid == texGuid) {
                mcb->resource->emissiveTexture = newTexture;
                touched = true;
            }
        }
        if (touched) {
            mcb->revision.fetch_add(1u, std::memory_order_acq_rel);
        }
    }
}

#endif // !GE_HEADLESS

// ===========================================================================
// Hot Reload from Cook Cache (`pollHotReload`)
// ===========================================================================

std::size_t AssetSystem::pollHotReload()
{
    std::size_t reloaded = 0;

    // 1. Refresh CookCache manifest if modified on disk
    {
        std::lock_guard<std::mutex> mlock(m_mountMutex);
        if (!m_cookCache.cacheRoot().empty()) {
            std::error_code ec;
            const auto mp = m_cookCache.manifestPath();
            if (std::filesystem::exists(mp, ec)) {
                const auto curTs = std::filesystem::last_write_time(mp, ec);
                if (!ec && curTs != m_manifestLastWriteTime) {
                    m_cookCache.loadManifest(nullptr);
                    m_manifestLastWriteTime = curTs;
                }
            }
        }
    }

    // Helper checking whether a watched cooked file changed on disk (either mtime or SHA-256)
    auto hasChangedCookedPayload =
        [](const std::filesystem::path& path, const std::filesystem::file_time_type& prevMtime,
           const Sha256Digest& prevPayloadSha, std::vector<std::uint8_t>& outBytes,
           CookedBinaryHeader& outHdr) -> bool {
        if (path.empty()) {
            return false;
        }
        std::error_code ec;
        if (!std::filesystem::exists(path, ec)) {
            return false;
        }
        const auto curMtime = std::filesystem::last_write_time(path, ec);
        // Even if filesystem mtime granularity is coarse inside the same millisecond,
        // if CookCache was rewritten we can inspect the 68-byte header first!
        std::ifstream hdrStream(path, std::ios::binary);
        if (!hdrStream) {
            return false;
        }
        std::array<std::uint8_t, kCookedBinaryHeaderSize> hdrBuf{};
        hdrStream.read(reinterpret_cast<char*>(hdrBuf.data()), kCookedBinaryHeaderSize);
        if (hdrStream.gcount() != static_cast<std::streamsize>(kCookedBinaryHeaderSize)) {
            return false;
        }
        Sha256Digest diskPayloadSha{};
        std::memcpy(diskPayloadSha.bytes.data(), hdrBuf.data() + 36u, 32u);
        if (curMtime == prevMtime && diskPayloadSha == prevPayloadSha) {
            return false;
        }
        if (diskPayloadSha == prevPayloadSha) {
            return false;
        }

        if (!readFileBounded(path, kMaxCookedAssetBytes, outBytes)) {
            return false;
        }
        std::span<const std::uint8_t> payload{};
        if (!unpackCookedBinaryEnvelope(outBytes, outHdr, payload)) {
            GE_LOG_WARN(
                "AssetSystem: hot-reload skipped corrupted/incomplete file: " << path.string());
            return false;
        }
        return outHdr.payloadSha256 != prevPayloadSha;
    };

    // 2. Audio hot reload (headless & full)
    {
        std::vector<std::shared_ptr<detail::AssetControlBlock<CookedAudioData>>> audioSlots;
        {
            std::lock_guard<std::mutex> lock(m_tableMutex);
            for (const auto& [k, cb] : m_audios) {
                (void)k;
                if (cb->handleRefCount.load(std::memory_order_acquire) > 0u &&
                    cb->state.load(std::memory_order_acquire) == AssetState::Ready) {
                    audioSlots.push_back(cb);
                }
            }
        }
        for (const auto& cb : audioSlots) {
            std::filesystem::path watched;
            std::filesystem::file_time_type prevTime{};
            Sha256Digest prevSha{};
            {
                std::lock_guard<std::mutex> rlock(cb->mutex);
                watched = cb->watchedCookedPath;
                prevTime = cb->watchedWriteTime;
                prevSha = cb->lastPayloadSha256;
            }
            std::vector<std::uint8_t> bytes;
            CookedBinaryHeader hdr{};
            if (hasChangedCookedPayload(watched, prevTime, prevSha, bytes, hdr)) {
                auto newAudio = std::make_shared<CookedAudioData>();
                if (CookedAudioData::deserialize(bytes, *newAudio)) {
                    completeControlBlock(cb, std::move(newAudio), hdr.payloadSha256, watched);
                    ++reloaded;
                }
            }
        }
    }

#if !defined(GE_HEADLESS) || GE_HEADLESS == 0
    // 3. Texture hot reload + automatic propagation to live Materials!
    {
        std::vector<std::shared_ptr<detail::AssetControlBlock<rhi::ITexture>>> texSlots;
        {
            std::lock_guard<std::mutex> lock(m_tableMutex);
            for (const auto& [k, cb] : m_textures) {
                (void)k;
                if (cb->handleRefCount.load(std::memory_order_acquire) > 0u &&
                    cb->state.load(std::memory_order_acquire) == AssetState::Ready) {
                    texSlots.push_back(cb);
                }
            }
        }
        for (const auto& cb : texSlots) {
            std::filesystem::path watched;
            std::filesystem::file_time_type prevTime{};
            Sha256Digest prevSha{};
            {
                std::lock_guard<std::mutex> rlock(cb->mutex);
                watched = cb->watchedCookedPath;
                prevTime = cb->watchedWriteTime;
                prevSha = cb->lastPayloadSha256;
            }
            std::vector<std::uint8_t> bytes;
            CookedBinaryHeader hdr{};
            if (hasChangedCookedPayload(watched, prevTime, prevSha, bytes, hdr)) {
                CookedTextureData decoded{};
                if (CookedTextureData::deserialize(bytes, decoded)) {
                    try {
                        auto newTex = createRuntimeTextureFromCooked(m_device, decoded);
                        if (newTex) {
                            completeControlBlock(cb, newTex, hdr.payloadSha256, watched);
                            propagateReloadedTextureToMaterials(cb->guid, newTex);
                            GE_LOG_INFO("AssetSystem: hot-reloaded texture " << cb->logicalPath);
                            ++reloaded;
                        }
                    } catch (const std::exception& ex) {
                        GE_LOG_ERROR("AssetSystem: texture hot-reload failed: " << ex.what());
                    }
                }
            }
        }
    }

    // 4. Shader hot reload (both cooked `.geshader` via `replaceProgram` and loose `ShaderSystem`)
    {
        std::vector<std::shared_ptr<detail::AssetControlBlock<render::ShaderVariant>>> shdSlots;
        {
            std::lock_guard<std::mutex> lock(m_tableMutex);
            for (const auto& [k, cb] : m_shaders) {
                (void)k;
                if (cb->handleRefCount.load(std::memory_order_acquire) > 0u &&
                    cb->state.load(std::memory_order_acquire) == AssetState::Ready) {
                    shdSlots.push_back(cb);
                }
            }
        }
        for (const auto& cb : shdSlots) {
            std::filesystem::path watched;
            std::filesystem::file_time_type prevTime{};
            Sha256Digest prevSha{};
            std::string permKey;
            std::shared_ptr<render::ShaderVariant> existingVariant;
            {
                std::lock_guard<std::mutex> rlock(cb->mutex);
                watched = cb->watchedCookedPath;
                prevTime = cb->watchedWriteTime;
                prevSha = cb->lastPayloadSha256;
                permKey = cb->permutationKey;
                existingVariant = cb->resource;
            }
            std::vector<std::uint8_t> bytes;
            CookedBinaryHeader hdr{};
            if (hasChangedCookedPayload(watched, prevTime, prevSha, bytes, hdr)) {
                CookedShaderData decoded{};
                if (CookedShaderData::deserialize(bytes, decoded)) {
                    try {
                        auto fresh = createRuntimeShaderFromCooked(m_device, decoded, permKey);
                        if (fresh && existingVariant) {
                            existingVariant->replaceProgram(fresh->sharedProgram());
                            completeControlBlock(cb, existingVariant, hdr.payloadSha256, watched);
                            GE_LOG_INFO("AssetSystem: hot-reloaded cooked shader "
                                        << cb->logicalPath);
                            ++reloaded;
                        }
                    } catch (const std::exception& ex) {
                        GE_LOG_ERROR("AssetSystem: keeping previous shader after hot-reload error: "
                                     << ex.what());
                    }
                }
            }
        }
        reloaded += m_shaderSystem.reloadModified();
    }

    // 5. Material hot reload (updates scalar PBR properties + texture links in place!)
    {
        std::vector<std::shared_ptr<detail::AssetControlBlock<render::Material>>> matSlots;
        {
            std::lock_guard<std::mutex> lock(m_tableMutex);
            for (const auto& [k, cb] : m_materials) {
                (void)k;
                if (cb->handleRefCount.load(std::memory_order_acquire) > 0u &&
                    cb->state.load(std::memory_order_acquire) == AssetState::Ready) {
                    matSlots.push_back(cb);
                }
            }
        }
        for (const auto& cb : matSlots) {
            std::filesystem::path watched;
            std::filesystem::file_time_type prevTime{};
            Sha256Digest prevSha{};
            std::shared_ptr<render::Material> existingMat;
            {
                std::lock_guard<std::mutex> rlock(cb->mutex);
                watched = cb->watchedCookedPath;
                prevTime = cb->watchedWriteTime;
                prevSha = cb->lastPayloadSha256;
                existingMat = cb->resource;
            }
            std::vector<std::uint8_t> bytes;
            CookedBinaryHeader hdr{};
            if (existingMat && hasChangedCookedPayload(watched, prevTime, prevSha, bytes, hdr)) {
                CookedMaterialData decoded{};
                if (CookedMaterialData::deserialize(bytes, decoded)) {
                    auto resolver =
                        [this](const AssetGuid& texGuid, std::string_view texPath,
                               render::TextureColorSpace cs) -> std::shared_ptr<rhi::ITexture> {
                        if (texGuid.valid()) {
                            if (auto h = loadTexture(texGuid)) {
                                return h.get();
                            }
                        }
                        if (!texPath.empty()) {
                            if (auto h = loadTexture(std::string(texPath), cs)) {
                                return h.get();
                            }
                        }
                        return nullptr;
                    };
                    auto updated = createRuntimeMaterialFromCooked(decoded, resolver);
                    existingMat->baseColorFactor = updated->baseColorFactor;
                    existingMat->metallicFactor = updated->metallicFactor;
                    existingMat->roughnessFactor = updated->roughnessFactor;
                    existingMat->normalScale = updated->normalScale;
                    existingMat->occlusionStrength = updated->occlusionStrength;
                    existingMat->emissiveFactor = updated->emissiveFactor;
                    existingMat->alphaMode = updated->alphaMode;
                    existingMat->alphaCutoff = updated->alphaCutoff;
                    existingMat->doubleSided = updated->doubleSided;
                    existingMat->unlit = updated->unlit;
                    existingMat->baseColorTexture = updated->baseColorTexture;
                    existingMat->metallicRoughnessTexture = updated->metallicRoughnessTexture;
                    existingMat->normalTexture = updated->normalTexture;
                    existingMat->occlusionTexture = updated->occlusionTexture;
                    existingMat->emissiveTexture = updated->emissiveTexture;
                    {
                        std::lock_guard<std::mutex> rlock(cb->mutex);
                        cb->lastMaterialSpec = decoded;
                    }
                    completeControlBlock(cb, existingMat, hdr.payloadSha256, watched);
                    ++reloaded;
                }
            }
        }
    }

    // 6. Mesh & Scene hot reload
    {
        std::vector<std::shared_ptr<detail::AssetControlBlock<render::Mesh>>> meshSlots;
        {
            std::lock_guard<std::mutex> lock(m_tableMutex);
            for (const auto& [k, cb] : m_meshes) {
                (void)k;
                if (cb->handleRefCount.load(std::memory_order_acquire) > 0u &&
                    cb->state.load(std::memory_order_acquire) == AssetState::Ready) {
                    meshSlots.push_back(cb);
                }
            }
        }
        for (const auto& cb : meshSlots) {
            std::filesystem::path watched;
            std::filesystem::file_time_type prevTime{};
            Sha256Digest prevSha{};
            {
                std::lock_guard<std::mutex> rlock(cb->mutex);
                watched = cb->watchedCookedPath;
                prevTime = cb->watchedWriteTime;
                prevSha = cb->lastPayloadSha256;
            }
            std::vector<std::uint8_t> bytes;
            CookedBinaryHeader hdr{};
            if (hasChangedCookedPayload(watched, prevTime, prevSha, bytes, hdr)) {
                CookedMeshData decoded{};
                if (CookedMeshData::deserialize(bytes, decoded)) {
                    auto newMesh = createRuntimeMeshFromCooked(m_device, decoded);
                    if (newMesh) {
                        completeControlBlock(cb, std::move(newMesh), hdr.payloadSha256, watched);
                        ++reloaded;
                    }
                }
            }
        }
    }
#endif

    return reloaded;
}

// ===========================================================================
// Diagnostics
// ===========================================================================

std::size_t AssetSystem::residentAudioCount() const noexcept
{
    std::lock_guard<std::mutex> lock(m_tableMutex);
    std::size_t live = 0;
    for (const auto& [k, cb] : m_audios) {
        (void)k;
        if (cb->state.load(std::memory_order_acquire) == AssetState::Ready) {
            ++live;
        }
    }
    return live;
}

#if !defined(GE_HEADLESS) || GE_HEADLESS == 0
std::size_t AssetSystem::residentMeshCount() const noexcept
{
    std::lock_guard<std::mutex> lock(m_tableMutex);
    std::size_t live = 0;
    for (const auto& [k, cb] : m_meshes) {
        (void)k;
        if (cb->state.load(std::memory_order_acquire) == AssetState::Ready) {
            ++live;
        }
    }
    return live;
}

std::size_t AssetSystem::residentTextureCount() const noexcept
{
    std::lock_guard<std::mutex> lock(m_tableMutex);
    std::size_t live = 0;
    for (const auto& [k, cb] : m_textures) {
        (void)k;
        if (cb->state.load(std::memory_order_acquire) == AssetState::Ready) {
            ++live;
        }
    }
    return live;
}

std::size_t AssetSystem::residentMaterialCount() const noexcept
{
    std::lock_guard<std::mutex> lock(m_tableMutex);
    std::size_t live = 0;
    for (const auto& [k, cb] : m_materials) {
        (void)k;
        if (cb->state.load(std::memory_order_acquire) == AssetState::Ready) {
            ++live;
        }
    }
    return live;
}

std::size_t AssetSystem::residentShaderCount() const noexcept
{
    std::lock_guard<std::mutex> lock(m_tableMutex);
    std::size_t live = 0;
    for (const auto& [k, cb] : m_shaders) {
        (void)k;
        if (cb->state.load(std::memory_order_acquire) == AssetState::Ready) {
            ++live;
        }
    }
    return live;
}

std::size_t AssetSystem::residentSceneCount() const noexcept
{
    std::lock_guard<std::mutex> lock(m_tableMutex);
    std::size_t live = 0;
    for (const auto& [k, cb] : m_scenes) {
        (void)k;
        if (cb->state.load(std::memory_order_acquire) == AssetState::Ready) {
            ++live;
        }
    }
    return live;
}
#endif

} // namespace ge::assets
