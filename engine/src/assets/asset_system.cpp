// engine/src/assets/asset_system.cpp
#include "assets/asset_system.h"

#include "core/asset_path.h"
#include "core/log.h"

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
        m_deferredFinalizers.clear();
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

void AssetSystem::deferGpuFinalizer(std::function<void()> mainThreadGpuJob)
{
    std::lock_guard<std::mutex> lock(m_gpuQueueMutex);
    m_deferredFinalizers.push_back(std::move(mainThreadGpuJob));
}

std::size_t AssetSystem::processMainThreadQueue(std::size_t maxFinalizations)
{
    std::size_t processed = 0;
    // Deferred jobs (a material waiting on its textures) get a turn at the
    // start of each drain, and again whenever another job made progress since
    // they were deferred. A pass in which every job only deferred itself ends
    // the drain, so waiting never spins the main thread.
    bool progressSinceDeferral = true;
    for (;;) {
        if (maxFinalizations > 0 && processed >= maxFinalizations) {
            break;
        }
        std::function<void()> job;
        std::size_t deferredBefore = 0;
        {
            std::lock_guard<std::mutex> lock(m_gpuQueueMutex);
            if (m_gpuFinalizeQueue.empty()) {
                if (m_deferredFinalizers.empty() || !progressSinceDeferral) {
                    break;
                }
                for (auto& deferred : m_deferredFinalizers) {
                    m_gpuFinalizeQueue.push_back(std::move(deferred));
                }
                m_deferredFinalizers.clear();
                progressSinceDeferral = false;
                continue;
            }
            job = std::move(m_gpuFinalizeQueue.front());
            m_gpuFinalizeQueue.pop_front();
            deferredBefore = m_deferredFinalizers.size();
        }
        if (job) {
            if (std::this_thread::get_id() == m_mainThreadId) {
                m_mainThreadGpuFinalizes.fetch_add(1u, std::memory_order_relaxed);
            }
            job();
            ++processed;
            std::lock_guard<std::mutex> lock(m_gpuQueueMutex);
            if (m_deferredFinalizers.size() == deferredBefore) {
                progressSinceDeferral = true;
            }
        }
    }
    return processed;
}

std::size_t AssetSystem::pendingGpuFinalizationCount() const noexcept
{
    std::lock_guard<std::mutex> lock(m_gpuQueueMutex);
    return m_gpuFinalizeQueue.size() + m_deferredFinalizers.size();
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
    evicted += purgeZeroRefEntries(m_prefabs);
    evicted += purgeZeroRefEntries(m_levels);
    evicted += purgeZeroRefEntries(m_modelData);
    // Clips before skeletons: an evicted clip releases the skeleton handle it
    // holds, so the skeleton can go in the same pass.
    evicted += purgeZeroRefEntries(m_clips);
    evicted += purgeZeroRefEntries(m_skeletons);
    evicted += purgeZeroRefEntries(m_skeletonData);
    evicted += purgeZeroRefEntries(m_clipData);
#if !defined(GE_HEADLESS) || GE_HEADLESS == 0
    evicted += purgeZeroRefEntries(m_meshes);
    // Materials before textures: an evicted material releases its texture
    // handles, so those textures can go in the same pass.
    evicted += purgeZeroRefEntries(m_materials);
    evicted += purgeZeroRefEntries(m_textures);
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
template <typename Table>
bool AssetSystem::makeRoomLocked(Table& table)
{
    if (table.size() >= kMaxResidentAssets) {
        collectGarbageLocked();
    }
    return table.size() < kMaxResidentAssets;
}
#endif

// ===========================================================================
// CPU-only cooked assets: audio, prefabs, levels, model data (headless + full)
// ===========================================================================
//
// D-12 / M4-07: only cooked GECK binaries are loaded. A path that is not in the
// cook cache, a mounted pak, or an explicit cooked file under AssetRoot fails
// instead of falling back to parsing source formats (WAV, glTF, ...).

bool AssetSystem::makeCpuRoomLocked(std::size_t currentSize)
{
    if (currentSize >= kMaxResidentAssets) {
        collectGarbageLocked();
        return false; // caller re-checks its own table size
    }
    return true;
}

bool AssetSystem::resolveMountedGuid(const std::string& normalizedPath, AssetType type,
                                     AssetGuid& outGuid) const
{
    std::lock_guard<std::mutex> mlock(m_mountMutex);
    if (!m_cookCache.cacheRoot().empty()) {
        if (const CookCacheEntry* e = m_cookCache.findByLogicalPath(normalizedPath)) {
            if (e->assetType == type) {
                outGuid = e->guid;
                return true;
            }
        }
    }
    for (auto it = m_paks.rbegin(); it != m_paks.rend(); ++it) {
        if (const PakEntryInfo* info = (*it)->findByLogicalPath(normalizedPath)) {
            if (info->assetType == type) {
                outGuid = info->guid;
                return true;
            }
        }
    }
    return false;
}

template <typename T>
AssetHandle<T> AssetSystem::requestCpuAssetByGuid(CpuTable<T>& table, const AssetGuid& guid,
                                                  AssetType type)
{
    const std::string key = "guid:" + guid.toString();
    std::shared_ptr<detail::AssetControlBlock<T>> cb;
    {
        std::lock_guard<std::mutex> lock(m_tableMutex);
        if (const auto it = table.find(key); it != table.end()) {
            return AssetHandle<T>(it->second);
        }
        if (!makeCpuRoomLocked(table.size()) && table.size() >= kMaxResidentAssets) {
            GE_LOG_ERROR("AssetSystem: " << assetTypeToString(type) << " cache limit reached");
            return AssetHandle<T>{};
        }
        cb = std::make_shared<detail::AssetControlBlock<T>>();
        cb->guid = guid;
        cb->cacheKey = key;
        cb->state.store(AssetState::Queued, std::memory_order_release);
        table[key] = cb;
    }

    AssetHandle<T> handle(cb);
    scheduleWorkerJob([this, cb, guid, type]() {
        cb->state.store(AssetState::LoadingCpu, std::memory_order_release);
        std::vector<std::uint8_t> bytes;
        std::filesystem::path watched;
        std::string logicalPath;
        std::string err;
        bool verified = false;
        if (!readCookedBytesByGuid(guid, type, bytes, &watched, &logicalPath, &err, &verified)) {
            failControlBlock(cb, err);
            return;
        }
        auto data = std::make_shared<T>();
        if (!T::deserialize(bytes, *data, &err, !verified)) {
            failControlBlock(cb, std::string("Cooked ") + std::string(assetTypeToString(type)) +
                                     " rejected: " + err);
            return;
        }
        Sha256Digest sha{};
        std::memcpy(sha.bytes.data(), bytes.data() + 36u, 32u);
        {
            std::lock_guard<std::mutex> lock(cb->mutex);
            cb->logicalPath = logicalPath;
        }
        completeControlBlock(cb, std::move(data), sha, watched);
    });
    return handle;
}

template <typename T>
AssetHandle<T> AssetSystem::requestCpuAssetByPath(CpuTable<T>& table, const std::string& path,
                                                  AssetType type)
{
    const std::string norm = AssetDatabase::normalizeLogicalPath(path);
    AssetGuid mappedGuid{};
    if (resolveMountedGuid(norm, type, mappedGuid)) {
        return requestCpuAssetByGuid(table, mappedGuid, type);
    }

    const std::string key = "path:" + norm;
    std::shared_ptr<detail::AssetControlBlock<T>> cb;
    {
        std::lock_guard<std::mutex> lock(m_tableMutex);
        if (const auto it = table.find(key); it != table.end()) {
            return AssetHandle<T>(it->second);
        }
        if (!makeCpuRoomLocked(table.size()) && table.size() >= kMaxResidentAssets) {
            return AssetHandle<T>{};
        }
        cb = std::make_shared<detail::AssetControlBlock<T>>();
        cb->logicalPath = norm;
        cb->cacheKey = key;
        cb->state.store(AssetState::Queued, std::memory_order_release);
        table[key] = cb;
    }

    AssetHandle<T> handle(cb);
    scheduleWorkerJob([this, cb, path, type]() {
        cb->state.store(AssetState::LoadingCpu, std::memory_order_release);
        std::vector<std::uint8_t> bytes;
        AssetGuid guid{};
        std::filesystem::path watched;
        std::string err;
        bool verified = false;
        if (!readCookedBytesByPath(path, type, bytes, &guid, &watched, &err, &verified)) {
            failControlBlock(cb, err);
            return;
        }
        auto data = std::make_shared<T>();
        if (!T::deserialize(bytes, *data, &err, !verified)) {
            failControlBlock(cb, std::string("Cooked ") + std::string(assetTypeToString(type)) +
                                     " rejected: " + err);
            return;
        }
        Sha256Digest sha{};
        std::memcpy(sha.bytes.data(), bytes.data() + 36u, 32u);
        cb->guid = data->guid;
        completeControlBlock(cb, std::move(data), sha, watched);
    });
    return handle;
}

AudioHandle AssetSystem::requestAudioAsync(const AssetGuid& guid)
{
    return requestCpuAssetByGuid(m_audios, guid, AssetType::Audio);
}

AudioHandle AssetSystem::requestAudioAsync(const std::string& path)
{
    return requestCpuAssetByPath(m_audios, path, AssetType::Audio);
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

PrefabHandle AssetSystem::requestPrefabAsync(const AssetGuid& guid)
{
    return requestCpuAssetByGuid(m_prefabs, guid, AssetType::Prefab);
}

PrefabHandle AssetSystem::requestPrefabAsync(const std::string& path)
{
    return requestCpuAssetByPath(m_prefabs, path, AssetType::Prefab);
}

PrefabHandle AssetSystem::loadPrefab(const AssetGuid& guid)
{
    PrefabHandle h = requestPrefabAsync(guid);
    waitForAllAsyncLoads();
    return h;
}

PrefabHandle AssetSystem::loadPrefab(const std::string& path)
{
    PrefabHandle h = requestPrefabAsync(path);
    waitForAllAsyncLoads();
    return h;
}

LevelHandle AssetSystem::requestLevelAsync(const AssetGuid& guid)
{
    return requestCpuAssetByGuid(m_levels, guid, AssetType::Level);
}

LevelHandle AssetSystem::requestLevelAsync(const std::string& path)
{
    return requestCpuAssetByPath(m_levels, path, AssetType::Level);
}

LevelHandle AssetSystem::loadLevel(const AssetGuid& guid)
{
    LevelHandle h = requestLevelAsync(guid);
    waitForAllAsyncLoads();
    return h;
}

LevelHandle AssetSystem::loadLevel(const std::string& path)
{
    LevelHandle h = requestLevelAsync(path);
    waitForAllAsyncLoads();
    return h;
}

ModelDataHandle AssetSystem::requestModelDataAsync(const AssetGuid& guid)
{
    return requestCpuAssetByGuid(m_modelData, guid, AssetType::Scene);
}

ModelDataHandle AssetSystem::requestModelDataAsync(const std::string& path)
{
    return requestCpuAssetByPath(m_modelData, path, AssetType::Scene);
}

ModelDataHandle AssetSystem::loadModelData(const AssetGuid& guid)
{
    ModelDataHandle h = requestModelDataAsync(guid);
    waitForAllAsyncLoads();
    return h;
}

ModelDataHandle AssetSystem::loadModelData(const std::string& path)
{
    ModelDataHandle h = requestModelDataAsync(path);
    waitForAllAsyncLoads();
    return h;
}

// ---------------------------------------------------------------------------
// Cooked animation (R5-01, M5-04)
// ---------------------------------------------------------------------------
//
// Skeletons and clips are CPU assets like audio and levels, so they decode on a
// worker thread and follow the same hot-reload path. A clip additionally needs
// its skeleton, which may still be decoding: rather than blocking a worker on
// another worker's job, the clip finalizer goes through the deferred queue,
// which retries it while other jobs make progress.
//
// `AssetControlBlock<T>::dependencies` holds the skeleton handle, so a live clip
// keeps its skeleton resident and hot-reload-watched.

namespace
{

// The payload digest the loader already verified, taken from the envelope
// header. Reading it here keeps hot reload comparing the value the loader
// recorded.
Sha256Digest payloadDigestOf(std::span<const std::uint8_t> cookedBytes)
{
    Sha256Digest sha{};
    if (cookedBytes.size() >= kCookedBinaryHeaderSize) {
        std::memcpy(sha.bytes.data(), cookedBytes.data() + 36u, sha.bytes.size());
    }
    return sha;
}

// Decodes a cooked payload into its own struct. Hot reload and the first load
// share the format's own `deserialize`, so the two cannot disagree about what a
// valid payload is.
template <typename T>
std::shared_ptr<T> decodeCookedPayload(std::span<const std::uint8_t> bytes, std::string* outError)
{
    auto data = std::make_shared<T>();
    if (!T::deserialize(bytes, *data, outError)) {
        return nullptr;
    }
    return data;
}

// Converts a cooked skeleton payload into the runtime's own skeleton data.
animation::SkeletonData skeletonDataFromCooked(const CookedSkeletonData& cooked)
{
    animation::SkeletonData data;
    data.jointNames = cooked.jointNames;
    data.jointParents = cooked.jointParents;
    data.restPoses.resize(cooked.jointCount());
    for (std::size_t i = 0; i < cooked.jointCount(); ++i) {
        data.restPoses[i].translation = cooked.restTranslations[i];
        data.restPoses[i].rotation = cooked.restRotations[i];
        data.restPoses[i].scale = cooked.restScales[i];
    }
    return data;
}

// The identity hash of a built skeleton, recomputed from its data. Comparing it
// against the hash a clip recorded turns a stale cook into an error instead of a
// subtly wrong pose.
Sha256Digest skeletonDataIdentity(const animation::Skeleton& skeleton)
{
    const animation::SkeletonData& data = skeleton.data();
    std::vector<glm::vec3> translations;
    std::vector<glm::quat> rotations;
    std::vector<glm::vec3> scales;
    translations.reserve(data.restPoses.size());
    rotations.reserve(data.restPoses.size());
    scales.reserve(data.restPoses.size());
    for (const animation::JointTransform& pose : data.restPoses) {
        translations.push_back(pose.translation);
        rotations.push_back(pose.rotation);
        scales.push_back(pose.scale);
    }
    return skeletonJointIdentityHash(data.jointNames, data.jointParents, translations, rotations,
                                     scales);
}

// Builds a runtime clip from a cooked payload and the skeleton it names,
// refusing a mismatch instead of producing a wrong pose.
animation::ClipPtr buildRuntimeClip(const CookedClipData& cooked,
                                    const animation::Skeleton& skeleton, std::string* outError)
{
    if (cooked.jointCount != skeleton.jointCount()) {
        if (outError != nullptr) {
            *outError = "clip '" + cooked.name + "' has " + std::to_string(cooked.jointCount) +
                        " joints but its skeleton has " + std::to_string(skeleton.jointCount());
        }
        return nullptr;
    }
    animation::ClipData data;
    data.name = cooked.name;
    data.duration = cooked.duration;
    data.sampleRate = cooked.sampleRate;
    data.jointCount = cooked.jointCount;
    data.sampleCount = cooked.sampleCount;
    data.translations = cooked.translations;
    data.rotations = cooked.rotations;
    data.scales = cooked.scales;
    data.eventTracks.resize(cooked.eventTracks.size());
    for (std::size_t i = 0; i < cooked.eventTracks.size(); ++i) {
        data.eventTracks[i].name = cooked.eventTracks[i].name;
        data.eventTracks[i].values = cooked.eventTracks[i].values;
        data.eventTracks[i].threshold = cooked.eventTracks[i].threshold;
    }
    return animation::buildClipFromCooked(data, skeleton, outError);
}

} // namespace

SkeletonDataHandle AssetSystem::requestSkeletonDataAsync(const AssetGuid& guid)
{
    return requestCpuAssetByGuid(m_skeletonData, guid, AssetType::Skeleton);
}

SkeletonDataHandle AssetSystem::requestSkeletonDataAsync(const std::string& path)
{
    return requestCpuAssetByPath(m_skeletonData, path, AssetType::Skeleton);
}

SkeletonDataHandle AssetSystem::loadSkeletonData(const AssetGuid& guid)
{
    SkeletonDataHandle h = requestSkeletonDataAsync(guid);
    waitForAllAsyncLoads();
    return h;
}

SkeletonDataHandle AssetSystem::loadSkeletonData(const std::string& path)
{
    SkeletonDataHandle h = requestSkeletonDataAsync(path);
    waitForAllAsyncLoads();
    return h;
}

SkeletonHandle AssetSystem::requestSkeletonAsync(const AssetGuid& guid)
{
    const std::string key = "guid:" + guid.toString();
    std::shared_ptr<detail::AssetControlBlock<const animation::Skeleton>> cb;
    {
        std::lock_guard<std::mutex> lock(m_tableMutex);
        if (const auto it = m_skeletons.find(key); it != m_skeletons.end()) {
            return SkeletonHandle(it->second);
        }
        if (m_skeletons.size() >= kMaxResidentAssets) {
            collectGarbageLocked();
        }
        if (m_skeletons.size() >= kMaxResidentAssets) {
            GE_LOG_ERROR("AssetSystem: skeleton cache limit reached");
            return SkeletonHandle{};
        }
        cb = std::make_shared<detail::AssetControlBlock<const animation::Skeleton>>();
        cb->guid = guid;
        cb->cacheKey = key;
        cb->state.store(AssetState::Queued, std::memory_order_release);
        m_skeletons[key] = cb;
    }

    SkeletonHandle handle(cb);
    scheduleWorkerJob([this, cb, guid]() {
        cb->state.store(AssetState::LoadingCpu, std::memory_order_release);
        std::vector<std::uint8_t> bytes;
        std::filesystem::path watched;
        std::string logicalPath;
        std::string err;
        bool verified = false;
        if (!readCookedBytesByGuid(guid, AssetType::Skeleton, bytes, &watched, &logicalPath, &err,
                                   &verified)) {
            failControlBlock(cb, err);
            return;
        }
        CookedSkeletonData cooked{};
        if (!CookedSkeletonData::deserialize(bytes, cooked, &err, !verified)) {
            failControlBlock(cb, "Cooked skeleton rejected: " + err);
            return;
        }
        auto skeleton = animation::buildSkeletonFromCooked(skeletonDataFromCooked(cooked), &err);
        if (!skeleton) {
            failControlBlock(cb, "Skeleton build failed: " + err);
            return;
        }
        {
            std::lock_guard<std::mutex> lock(cb->mutex);
            cb->logicalPath = logicalPath;
        }
        completeControlBlock(cb, std::move(skeleton), payloadDigestOf(bytes), watched);
    });
    return handle;
}

SkeletonHandle AssetSystem::requestSkeletonAsync(const std::string& path)
{
    AssetGuid mappedGuid{};
    if (resolveMountedGuid(path, AssetType::Skeleton, mappedGuid)) {
        return requestSkeletonAsync(mappedGuid);
    }

    const std::string norm = AssetDatabase::normalizeLogicalPath(path);
    const std::string key = "path:" + norm;
    std::shared_ptr<detail::AssetControlBlock<const animation::Skeleton>> cb;
    {
        std::lock_guard<std::mutex> lock(m_tableMutex);
        if (const auto it = m_skeletons.find(key); it != m_skeletons.end()) {
            return SkeletonHandle(it->second);
        }
        if (m_skeletons.size() >= kMaxResidentAssets) {
            collectGarbageLocked();
        }
        if (m_skeletons.size() >= kMaxResidentAssets) {
            return SkeletonHandle{};
        }
        cb = std::make_shared<detail::AssetControlBlock<const animation::Skeleton>>();
        cb->logicalPath = norm;
        cb->cacheKey = key;
        cb->state.store(AssetState::Queued, std::memory_order_release);
        m_skeletons[key] = cb;
    }

    SkeletonHandle handle(cb);
    scheduleWorkerJob([this, cb, path]() {
        cb->state.store(AssetState::LoadingCpu, std::memory_order_release);
        std::vector<std::uint8_t> bytes;
        AssetGuid guid{};
        std::filesystem::path watched;
        std::string err;
        bool verified = false;
        if (!readCookedBytesByPath(path, AssetType::Skeleton, bytes, &guid, &watched, &err,
                                   &verified)) {
            failControlBlock(cb, err);
            return;
        }
        CookedSkeletonData cooked{};
        if (!CookedSkeletonData::deserialize(bytes, cooked, &err, !verified)) {
            failControlBlock(cb, "Cooked skeleton rejected: " + err);
            return;
        }
        auto skeleton = animation::buildSkeletonFromCooked(skeletonDataFromCooked(cooked), &err);
        if (!skeleton) {
            failControlBlock(cb, "Skeleton build failed: " + err);
            return;
        }
        cb->guid = cooked.guid;
        completeControlBlock(cb, std::move(skeleton), payloadDigestOf(bytes), watched);
    });
    return handle;
}

SkeletonHandle AssetSystem::loadSkeleton(const AssetGuid& guid)
{
    SkeletonHandle h = requestSkeletonAsync(guid);
    waitForAllAsyncLoads();
    return h;
}

SkeletonHandle AssetSystem::loadSkeleton(const std::string& path)
{
    SkeletonHandle h = requestSkeletonAsync(path);
    waitForAllAsyncLoads();
    return h;
}

ClipDataHandle AssetSystem::requestClipDataAsync(const AssetGuid& guid)
{
    return requestCpuAssetByGuid(m_clipData, guid, AssetType::Clip);
}

ClipDataHandle AssetSystem::requestClipDataAsync(const std::string& path)
{
    return requestCpuAssetByPath(m_clipData, path, AssetType::Clip);
}

ClipDataHandle AssetSystem::loadClipData(const AssetGuid& guid)
{
    ClipDataHandle h = requestClipDataAsync(guid);
    waitForAllAsyncLoads();
    return h;
}

ClipDataHandle AssetSystem::loadClipData(const std::string& path)
{
    ClipDataHandle h = requestClipDataAsync(path);
    waitForAllAsyncLoads();
    return h;
}

namespace
{

// The finalizer that turns a decoded clip payload plus its skeleton into a
// runtime clip. It runs on the main-thread queue because the skeleton may still
// be decoding; when it is, the finalizer defers itself and runs again in the
// next drain that makes progress.
void finalizeClip(const std::shared_ptr<detail::AssetControlBlock<const animation::Clip>>& cb,
                  const CookedClipData& cooked, const SkeletonHandle& skeleton,
                  const Sha256Digest& payloadDigest, const std::filesystem::path& watched)
{
    if (skeleton.isFailed()) {
        failControlBlock(cb, "Clip's skeleton failed to load: " + skeleton.error());
        return;
    }
    std::shared_ptr<const animation::Skeleton> runtimeSkeleton = skeleton.get();
    if (!runtimeSkeleton) {
        failControlBlock(cb, "Clip's skeleton is not resident");
        return;
    }
    if (cooked.skeletonIdentityHash != skeletonDataIdentity(*runtimeSkeleton)) {
        failControlBlock(cb, "Clip '" + cooked.name +
                                 "' was cooked against a different skeleton than the one it "
                                 "resolved to");
        return;
    }
    std::string err;
    auto clip = buildRuntimeClip(cooked, *runtimeSkeleton, &err);
    if (!clip) {
        failControlBlock(cb, "Clip build failed: " + err);
        return;
    }
    completeControlBlock(cb, std::move(clip), payloadDigest, watched);
}

} // namespace

ClipHandle AssetSystem::requestClipAsync(const AssetGuid& guid)
{
    const std::string key = "guid:" + guid.toString();
    std::shared_ptr<detail::AssetControlBlock<const animation::Clip>> cb;
    {
        std::lock_guard<std::mutex> lock(m_tableMutex);
        if (const auto it = m_clips.find(key); it != m_clips.end()) {
            return ClipHandle(it->second);
        }
        if (m_clips.size() >= kMaxResidentAssets) {
            collectGarbageLocked();
        }
        if (m_clips.size() >= kMaxResidentAssets) {
            GE_LOG_ERROR("AssetSystem: clip cache limit reached");
            return ClipHandle{};
        }
        cb = std::make_shared<detail::AssetControlBlock<const animation::Clip>>();
        cb->guid = guid;
        cb->cacheKey = key;
        cb->state.store(AssetState::Queued, std::memory_order_release);
        m_clips[key] = cb;
    }

    ClipHandle handle(cb);
    scheduleWorkerJob([this, cb, guid]() {
        cb->state.store(AssetState::LoadingCpu, std::memory_order_release);
        std::vector<std::uint8_t> bytes;
        std::filesystem::path watched;
        std::string logicalPath;
        std::string err;
        bool verified = false;
        if (!readCookedBytesByGuid(guid, AssetType::Clip, bytes, &watched, &logicalPath, &err,
                                   &verified)) {
            failControlBlock(cb, err);
            return;
        }
        CookedClipData cooked{};
        if (!CookedClipData::deserialize(bytes, cooked, &err, !verified)) {
            failControlBlock(cb, "Cooked clip rejected: " + err);
            return;
        }
        if (!cooked.skeletonGuid.valid()) {
            failControlBlock(cb, "Cooked clip '" + cooked.name + "' names no skeleton");
            return;
        }
        {
            std::lock_guard<std::mutex> lock(cb->mutex);
            cb->logicalPath = logicalPath;
        }
        // The skeleton may still be decoding. Requesting it only queues it; the
        // finalizer waits for it on the main-thread queue.
        SkeletonHandle skeleton = requestSkeletonAsync(cooked.skeletonGuid);
        if (!skeleton.valid()) {
            failControlBlock(cb, "Cooked clip '" + cooked.name + "' cannot resolve skeleton " +
                                     cooked.skeletonGuid.toString());
            return;
        }
        {
            std::lock_guard<std::mutex> lock(cb->mutex);
            cb->dependencies = std::make_shared<SkeletonHandle>(skeleton);
        }
        const Sha256Digest payloadDigest = payloadDigestOf(bytes);
        // Copying the handles into a self-retrying finalizer keeps the clip and
        // its skeleton alive until the build succeeds or fails.
        // The retry keeps itself alive across deferrals. It has to: the queue
        // stores a copy of the callable, not an owner of the shared function
        // object, and this worker's local `retry` dies when the worker returns.
        // A weak self-reference would therefore expire before the skeleton
        // finished decoding and the clip would stay in LoadingCpu forever.
        //
        // The cycle is broken explicitly: the last attempt clears the captured
        // owner, so nothing outlives the build.
        auto retry = std::make_shared<std::function<void()>>();
        *retry = [this, cb, cooked, skeleton, payloadDigest, watched, retry]() {
            if (!skeleton.isReady() && !skeleton.isFailed()) {
                deferGpuFinalizer(*retry);
                return;
            }
            finalizeClip(cb, cooked, skeleton, payloadDigest, watched);
            *retry = nullptr; // release the self-reference
        };
        enqueueGpuFinalizer(*retry);
    });
    return handle;
}

ClipHandle AssetSystem::requestClipAsync(const std::string& path)
{
    AssetGuid mappedGuid{};
    if (resolveMountedGuid(path, AssetType::Clip, mappedGuid)) {
        return requestClipAsync(mappedGuid);
    }

    const std::string norm = AssetDatabase::normalizeLogicalPath(path);
    const std::string key = "path:" + norm;
    std::shared_ptr<detail::AssetControlBlock<const animation::Clip>> cb;
    {
        std::lock_guard<std::mutex> lock(m_tableMutex);
        if (const auto it = m_clips.find(key); it != m_clips.end()) {
            return ClipHandle(it->second);
        }
        if (m_clips.size() >= kMaxResidentAssets) {
            collectGarbageLocked();
        }
        if (m_clips.size() >= kMaxResidentAssets) {
            return ClipHandle{};
        }
        cb = std::make_shared<detail::AssetControlBlock<const animation::Clip>>();
        cb->logicalPath = norm;
        cb->cacheKey = key;
        cb->state.store(AssetState::Queued, std::memory_order_release);
        m_clips[key] = cb;
    }

    ClipHandle handle(cb);
    scheduleWorkerJob([this, cb, path]() {
        cb->state.store(AssetState::LoadingCpu, std::memory_order_release);
        std::vector<std::uint8_t> bytes;
        AssetGuid guid{};
        std::filesystem::path watched;
        std::string err;
        bool verified = false;
        if (!readCookedBytesByPath(path, AssetType::Clip, bytes, &guid, &watched, &err,
                                   &verified)) {
            failControlBlock(cb, err);
            return;
        }
        CookedClipData cooked{};
        if (!CookedClipData::deserialize(bytes, cooked, &err, !verified)) {
            failControlBlock(cb, "Cooked clip rejected: " + err);
            return;
        }
        if (!cooked.skeletonGuid.valid()) {
            failControlBlock(cb, "Cooked clip '" + cooked.name + "' names no skeleton");
            return;
        }
        cb->guid = cooked.guid;
        SkeletonHandle skeleton = requestSkeletonAsync(cooked.skeletonGuid);
        if (!skeleton.valid()) {
            failControlBlock(cb, "Cooked clip '" + cooked.name + "' cannot resolve skeleton " +
                                     cooked.skeletonGuid.toString());
            return;
        }
        {
            std::lock_guard<std::mutex> lock(cb->mutex);
            cb->dependencies = std::make_shared<SkeletonHandle>(skeleton);
        }
        const Sha256Digest payloadDigest = payloadDigestOf(bytes);
        // The retry keeps itself alive across deferrals. It has to: the queue
        // stores a copy of the callable, not an owner of the shared function
        // object, and this worker's local `retry` dies when the worker returns.
        // A weak self-reference would therefore expire before the skeleton
        // finished decoding and the clip would stay in LoadingCpu forever.
        //
        // The cycle is broken explicitly: the last attempt clears the captured
        // owner, so nothing outlives the build.
        auto retry = std::make_shared<std::function<void()>>();
        *retry = [this, cb, cooked, skeleton, payloadDigest, watched, retry]() {
            if (!skeleton.isReady() && !skeleton.isFailed()) {
                deferGpuFinalizer(*retry);
                return;
            }
            finalizeClip(cb, cooked, skeleton, payloadDigest, watched);
            *retry = nullptr; // release the self-reference
        };
        enqueueGpuFinalizer(*retry);
    });
    return handle;
}

ClipHandle AssetSystem::loadClip(const AssetGuid& guid)
{
    ClipHandle h = requestClipAsync(guid);
    waitForAllAsyncLoads();
    return h;
}

ClipHandle AssetSystem::loadClip(const std::string& path)
{
    ClipHandle h = requestClipAsync(path);
    waitForAllAsyncLoads();
    return h;
}

std::size_t AssetSystem::residentSkeletonCount() const noexcept
{
    std::lock_guard<std::mutex> lock(m_tableMutex);
    std::size_t live = 0;
    for (const auto& [k, cb] : m_skeletons) {
        (void)k;
        if (cb->state.load(std::memory_order_acquire) == AssetState::Ready) {
            ++live;
        }
    }
    return live;
}

std::size_t AssetSystem::residentClipCount() const noexcept
{
    std::lock_guard<std::mutex> lock(m_tableMutex);
    std::size_t live = 0;
    for (const auto& [k, cb] : m_clips) {
        (void)k;
        if (cb->state.load(std::memory_order_acquire) == AssetState::Ready) {
            ++live;
        }
    }
    return live;
}

template <typename T, typename DecodeFn>
std::size_t AssetSystem::hotReloadCpuTable(CpuTable<T>& table, DecodeFn decode)
{
    std::vector<std::shared_ptr<detail::AssetControlBlock<T>>> slots;
    {
        std::lock_guard<std::mutex> lock(m_tableMutex);
        for (const auto& [k, cb] : table) {
            (void)k;
            if (cb->handleRefCount.load(std::memory_order_acquire) > 0u &&
                cb->state.load(std::memory_order_acquire) == AssetState::Ready) {
                slots.push_back(cb);
            }
        }
    }
    std::size_t reloaded = 0;
    for (const auto& cb : slots) {
        std::filesystem::path watched;
        std::filesystem::file_time_type prevTime{};
        Sha256Digest prevSha{};
        {
            std::lock_guard<std::mutex> rlock(cb->mutex);
            watched = cb->watchedCookedPath;
            prevTime = cb->watchedWriteTime;
            prevSha = cb->lastPayloadSha256;
        }
        if (watched.empty()) {
            continue;
        }
        (void)prevTime;
        // Compare the payload digest in the 68-byte header first, so neither
        // coarse mtime granularity nor an untouched file costs a full read.
        {
            std::ifstream hdrStream(watched, std::ios::binary);
            std::array<std::uint8_t, kCookedBinaryHeaderSize> hdrBuf{};
            hdrStream.read(reinterpret_cast<char*>(hdrBuf.data()), kCookedBinaryHeaderSize);
            if (!hdrStream ||
                hdrStream.gcount() != static_cast<std::streamsize>(kCookedBinaryHeaderSize)) {
                continue;
            }
            Sha256Digest diskSha{};
            std::memcpy(diskSha.bytes.data(), hdrBuf.data() + 36u, 32u);
            if (diskSha == prevSha) {
                continue;
            }
        }
        std::vector<std::uint8_t> bytes;
        if (!readFileBounded(watched, kMaxCookedAssetBytes, bytes)) {
            continue;
        }
        CookedBinaryHeader hdr{};
        std::span<const std::uint8_t> payload{};
        if (!unpackCookedBinaryEnvelope(bytes, hdr, payload) || hdr.payloadSha256 == prevSha) {
            continue; // unchanged, or a partially written file
        }
        std::string decodeError;
        std::shared_ptr<T> data = decode(bytes, &decodeError);
        if (data) {
            completeControlBlock(cb, std::move(data), hdr.payloadSha256, watched);
            ++reloaded;
        } else if (!decodeError.empty()) {
            GE_LOG_WARN("AssetSystem: hot reload of " << watched.string()
                                                      << " failed: " << decodeError);
        }
    }
    return reloaded;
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
        if (!makeRoomLocked(m_meshes)) {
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
        {
            std::lock_guard<std::mutex> lock(cb->mutex);
            cb->logicalPath = logicalPath;
        }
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
        if (!makeRoomLocked(m_meshes)) {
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
        if (!makeRoomLocked(m_textures)) {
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
        {
            std::lock_guard<std::mutex> lock(cb->mutex);
            cb->logicalPath = logicalPath;
        }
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
        if (!makeRoomLocked(m_textures)) {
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

    TextureHandle handle(cb);
    scheduleWorkerJob([this, cb, path, colorSpace]() {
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

        // D-12 / M4-07: no source fallback. PNG/JPEG/TGA/KTX2/HDR are decoded by
        // gecook into `.getex`; the runtime links no image decoder.
        (void)colorSpace;
        failControlBlock(cb,
                         "Texture is not cooked (" + err + "): " + path + "; cook it with gecook");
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
        if (!makeRoomLocked(m_materials)) {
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

            bool anyPending() const
            {
                return baseColor.isPending() || metallicRoughness.isPending() ||
                       normal.isPending() || occlusion.isPending() || emissive.isPending();
            }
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

        {
            std::lock_guard<std::mutex> lock(cb->mutex);
            cb->logicalPath = logicalPath;
        }
        cb->state.store(AssetState::PendingGpu, std::memory_order_release);
        Sha256Digest sha{};
        std::memcpy(sha.bytes.data(), bytes.data() + 36u, 32u);

        // Finalize once every referenced texture has finished loading, Ready or
        // Failed. While one is still loading, the finalizer defers itself: the
        // drain retries it after other jobs (the textures' own uploads) make
        // progress, or in the next drain. Re-queueing it once, as before, could
        // run it again before the texture upload was even queued, completing the
        // material with null textures that nothing filled in later.
        auto finalize = std::make_shared<std::function<void()>>();
        const std::weak_ptr<std::function<void()>> weakFinalize = finalize;
        *finalize = [this, cb, decoded, deps, sha, watched, weakFinalize]() {
            if (deps->anyPending()) {
                if (const auto self = weakFinalize.lock()) {
                    deferGpuFinalizer([self] { (*self)(); });
                }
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
                // Without this the texture handles die with this lambda, the
                // textures' ref counts drop to zero, and a texture edit never
                // hot-reloads into a material that is on screen.
                cb->dependencies = deps;
            }
            completeControlBlock(cb, std::move(mat), sha, watched);
        };
        enqueueGpuFinalizer([finalize] { (*finalize)(); });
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
        if (!makeRoomLocked(m_materials)) {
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
            auto held = std::make_shared<std::vector<TextureHandle>>();
            auto resolver = [this,
                             held](const AssetGuid& texGuid, std::string_view texPath,
                                   render::TextureColorSpace cs) -> std::shared_ptr<rhi::ITexture> {
                if (texGuid.valid()) {
                    if (auto h = loadTexture(texGuid)) {
                        held->push_back(h);
                        return h.get();
                    }
                }
                if (!texPath.empty()) {
                    if (auto h = loadTexture(std::string(texPath), cs)) {
                        held->push_back(h);
                        return h.get();
                    }
                }
                return nullptr;
            };
            auto mat = createRuntimeMaterialFromCooked(*decoded, resolver);
            {
                std::lock_guard<std::mutex> rlock(cb->mutex);
                cb->lastMaterialSpec = *decoded;
                cb->dependencies = std::move(held);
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
        if (!makeRoomLocked(m_shaders)) {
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
        {
            std::lock_guard<std::mutex> lock(cb->mutex);
            cb->logicalPath = logicalPath;
        }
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
        if (!makeRoomLocked(m_shaders)) {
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

        // D-12 / M4-07: no source fallback. Shaders are cooked to `.geshader`
        // (#include expansion and permutations happen in gecook).
        (void)fragPath;
        (void)permutations;
        failControlBlock(cb, "Shader is not cooked (" + err + "): " + vertOrCookedPath +
                                 "; cook it with gecook");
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
        if (!makeRoomLocked(m_scenes)) {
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

        {
            std::lock_guard<std::mutex> lock(cb->mutex);
            cb->logicalPath = logicalPath;
        }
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

SceneAssetHandle AssetSystem::requestSceneAsync(const std::string& path)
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
        if (!makeRoomLocked(m_scenes)) {
            return SceneAssetHandle{};
        }
        cb = std::make_shared<detail::AssetControlBlock<render::GltfSceneAsset>>();
        cb->logicalPath = norm;
        cb->cacheKey = key;
        cb->state.store(AssetState::Queued, std::memory_order_release);
        m_scenes[key] = cb;
    }

    SceneAssetHandle handle(cb);
    scheduleWorkerJob([this, cb, path]() {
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

        // D-12 / M4-07: no glTF parsing at runtime; models are cooked to .gescene.
        failControlBlock(cb,
                         "Model is not cooked (" + err + "): " + path + "; cook it with gecook");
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

SceneAssetHandle AssetSystem::loadScene(const std::string& path)
{
    SceneAssetHandle h = requestSceneAsync(path);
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

    // 2. CPU-only cooked assets (headless & full)
    //
    // A payload table's element type is the cooked struct itself, so its decode
    // is just `deserialize`. The runtime animation tables hold ozz-backed
    // objects, so their decode rebuilds from the payload the same way the
    // initial load does.
    reloaded += hotReloadCpuTable(m_audios, [](std::span<const std::uint8_t> b, std::string* e) {
        return decodeCookedPayload<CookedAudioData>(b, e);
    });
    reloaded += hotReloadCpuTable(m_prefabs, [](std::span<const std::uint8_t> b, std::string* e) {
        return decodeCookedPayload<CookedPrefabData>(b, e);
    });
    reloaded += hotReloadCpuTable(m_levels, [](std::span<const std::uint8_t> b, std::string* e) {
        return decodeCookedPayload<CookedLevelData>(b, e);
    });
    reloaded += hotReloadCpuTable(m_modelData, [](std::span<const std::uint8_t> b, std::string* e) {
        return decodeCookedPayload<CookedSceneData>(b, e);
    });
    reloaded +=
        hotReloadCpuTable(m_skeletonData, [](std::span<const std::uint8_t> b, std::string* e) {
            return decodeCookedPayload<CookedSkeletonData>(b, e);
        });
    reloaded += hotReloadCpuTable(m_clipData, [](std::span<const std::uint8_t> b, std::string* e) {
        return decodeCookedPayload<CookedClipData>(b, e);
    });
    // Skeletons before clips: a clip rebuild needs its skeleton's new build.
    reloaded += hotReloadCpuTable(
        m_skeletons,
        [](std::span<const std::uint8_t> bytes,
           std::string* outError) -> std::shared_ptr<const animation::Skeleton> {
            std::shared_ptr<CookedSkeletonData> cooked =
                decodeCookedPayload<CookedSkeletonData>(bytes, outError);
            if (!cooked) {
                return nullptr;
            }
            return animation::buildSkeletonFromCooked(skeletonDataFromCooked(*cooked), outError);
        });
    reloaded += hotReloadCpuTable(
        m_clips,
        [this](std::span<const std::uint8_t> bytes,
               std::string* outError) -> std::shared_ptr<const animation::Clip> {
            std::shared_ptr<CookedClipData> cooked =
                decodeCookedPayload<CookedClipData>(bytes, outError);
            if (!cooked) {
                return nullptr;
            }
            std::shared_ptr<const animation::Skeleton> runtimeSkeleton =
                requestSkeletonAsync(cooked->skeletonGuid).get();
            if (!runtimeSkeleton) {
                if (outError != nullptr) {
                    *outError = "clip's skeleton is not resident";
                }
                return nullptr;
            }
            // The same identity check the initial load makes:
            // a recooked clip whose skeleton no longer matches
            // must not replace a valid resident one, and
            // buildRuntimeClip alone only compares joint counts.
            if (cooked->skeletonIdentityHash != skeletonDataIdentity(*runtimeSkeleton)) {
                if (outError != nullptr) {
                    *outError = "clip's skeleton identity changed; recook the "
                                "model";
                }
                return nullptr;
            }
            return buildRuntimeClip(*cooked, *runtimeSkeleton, outError);
        });

#if !defined(GE_HEADLESS) || GE_HEADLESS == 0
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
                    auto held = std::make_shared<std::vector<TextureHandle>>();
                    auto resolver =
                        [this,
                         held](const AssetGuid& texGuid, std::string_view texPath,
                               render::TextureColorSpace cs) -> std::shared_ptr<rhi::ITexture> {
                        if (texGuid.valid()) {
                            if (auto h = loadTexture(texGuid)) {
                                held->push_back(h);
                                return h.get();
                            }
                        }
                        if (!texPath.empty()) {
                            if (auto h = loadTexture(std::string(texPath), cs)) {
                                held->push_back(h);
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
                        cb->dependencies = std::move(held);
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

std::size_t AssetSystem::residentPrefabCount() const noexcept
{
    std::lock_guard<std::mutex> lock(m_tableMutex);
    std::size_t live = 0;
    for (const auto& [k, cb] : m_prefabs) {
        (void)k;
        if (cb->state.load(std::memory_order_acquire) == AssetState::Ready) {
            ++live;
        }
    }
    return live;
}

std::size_t AssetSystem::residentLevelCount() const noexcept
{
    std::lock_guard<std::mutex> lock(m_tableMutex);
    std::size_t live = 0;
    for (const auto& [k, cb] : m_levels) {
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
