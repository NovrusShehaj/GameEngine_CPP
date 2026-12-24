// engine/include/assets/asset_database.h
// M4-01 Asset Database: stable GUID registry, .meta sidecar synchronization,
// directed dependency graph with cycle detection & topological invalidation,
// and content-hashed cook cache manifest + blob store.
#pragma once

#include "assets/asset_guid.h"
#include "assets/asset_meta.h"
#include "assets/sha256.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ge::assets
{

class AssetDependencyGraph
{
public:
    void addNode(const AssetGuid& guid);
    void setDependencies(const AssetGuid& dependent, const std::vector<AssetGuid>& dependencies);
    void addDependency(const AssetGuid& dependent, const AssetGuid& dependency);
    void removeNode(const AssetGuid& guid);
    void clear();

    std::size_t nodeCount() const noexcept
    {
        return m_nodes.size();
    }
    std::size_t edgeCount() const noexcept;

    // Direct dependencies (edges `dependent -> dep`). Sorted deterministically.
    std::vector<AssetGuid> dependenciesOf(const AssetGuid& dependent) const;

    // Direct reverse dependents (edges `other -> dependency`). Sorted deterministically.
    std::vector<AssetGuid> dependentsOf(const AssetGuid& dependency) const;

    // All transitive dependencies required before `dependent` can be cooked.
    std::vector<AssetGuid> transitiveDependenciesOf(const AssetGuid& dependent) const;

    // Returns `changedGuid` plus all direct & transitive reverse dependents in
    // topological cook order (dependencies first, dependents after).
    std::vector<AssetGuid> invalidationSet(const AssetGuid& changedGuid) const;

    // Returns true if the graph contains any directed cycle, optionally filling
    // `outCyclePath` with the cycle sequence.
    bool hasCycle(std::vector<AssetGuid>* outCyclePath = nullptr) const;

    // Produces a deterministic topological ordering of all nodes such that every
    // dependency appears before all of its dependents. Ties are broken by AssetGuid.
    bool topologicalCookOrder(std::vector<AssetGuid>& outOrder,
                              std::string* outError = nullptr) const;

private:
    std::set<AssetGuid> m_nodes;
    std::map<AssetGuid, std::set<AssetGuid>> m_forwardDeps; // dependent -> {dependencies}
    std::map<AssetGuid, std::set<AssetGuid>> m_reverseDeps; // dependency -> {dependents}
};

struct CookCacheEntry {
    AssetGuid guid{};
    std::string logicalPath;
    AssetType assetType = AssetType::Unknown;
    std::uint32_t schemaVersion = 1;
    Sha256Digest artifactKeyHash{};
    Sha256Digest cookedPayloadHash{};
    std::string cookedRelativePath;
    std::uint64_t cookedByteSize = 0;
};

class CookCache
{
public:
    explicit CookCache(std::filesystem::path cacheRoot = {});

    void setCacheRoot(std::filesystem::path cacheRoot);
    const std::filesystem::path& cacheRoot() const noexcept
    {
        return m_cacheRoot;
    }

    std::filesystem::path manifestPath() const;
    std::filesystem::path cookedFilePath(const AssetGuid& guid, AssetType type) const;
    std::filesystem::path blobFilePath(const Sha256Digest& artifactKey) const;

    bool loadManifest(std::string* outError = nullptr);
    bool saveManifest(std::string* outError = nullptr) const;

    // Verifies that `guid` is recorded in the manifest with `expectedArtifactKey`,
    // that the cooked binary file exists on disk, and that its 64-byte header +
    // payload SHA-256 digest match.
    bool isUpToDate(const AssetGuid& guid, std::uint32_t expectedSchemaVersion,
                    const Sha256Digest& expectedArtifactKey,
                    std::filesystem::path* outCookedFile = nullptr) const;

    // If a content-addressed blob for `artifactKey` already exists in `blobs/`,
    // restores it into `cooked/<guid>.<ext>` and updates the manifest without
    // re-running the cooker.
    bool tryRestoreFromBlobCache(const AssetGuid& guid, std::string_view logicalPath,
                                 AssetType type, std::uint32_t schemaVersion,
                                 const Sha256Digest& artifactKey,
                                 std::filesystem::path& outCookedFile);

    // Writes the cooked binary to both `cooked/<guid>.<ext>` and content-addressed
    // `blobs/<artifactKey>.gebin`, and updates the in-memory manifest entry.
    bool storeCookedArtifact(const AssetGuid& guid, std::string_view logicalPath, AssetType type,
                             std::uint32_t schemaVersion, const Sha256Digest& artifactKey,
                             const Sha256Digest& payloadSha256,
                             std::span<const std::uint8_t> cookedBinaryBytes,
                             std::filesystem::path& outCookedFile, std::string* outError = nullptr);

    const CookCacheEntry* findEntry(const AssetGuid& guid) const;
    const CookCacheEntry* findByLogicalPath(std::string_view logicalPath) const;

    const std::map<AssetGuid, CookCacheEntry>& entries() const noexcept
    {
        return m_entries;
    }

    void clear() noexcept
    {
        m_entries.clear();
        m_pathToGuid.clear();
    }

private:
    std::filesystem::path m_cacheRoot;
    std::map<AssetGuid, CookCacheEntry> m_entries;
    std::unordered_map<std::string, AssetGuid> m_pathToGuid;
};

struct AssetRecord {
    AssetGuid guid{};
    std::string logicalPath; // normalized forward-slash path relative to sourceRoot
    std::filesystem::path absoluteSourcePath;
    std::filesystem::path absoluteMetaPath;
    AssetMeta meta{};
    Sha256Digest currentSourceSha256{};
};

class AssetDatabase
{
public:
    explicit AssetDatabase(std::filesystem::path sourceRoot, std::filesystem::path cacheRoot = {});

    const std::filesystem::path& sourceRoot() const noexcept
    {
        return m_sourceRoot;
    }
    const std::filesystem::path& cacheRoot() const noexcept
    {
        return m_cookCache.cacheRoot();
    }

    // Scans `sourceRoot` deterministically, loads or creates `.meta` sidecars,
    // preserves GUIDs across moved/renamed assets, discovers source dependencies,
    // builds `AssetDependencyGraph`, and rejects cycles or GUID collisions.
    bool scan(bool writeMissingMetaSidecars = true, std::string* outError = nullptr);

    const AssetRecord* findByGuid(const AssetGuid& guid) const;
    const AssetRecord* findByPath(std::string_view logicalPath) const;

    const std::map<AssetGuid, AssetRecord>& records() const noexcept
    {
        return m_records;
    }

    const AssetDependencyGraph& dependencyGraph() const noexcept
    {
        return m_graph;
    }
    AssetDependencyGraph& dependencyGraph() noexcept
    {
        return m_graph;
    }

    const CookCache& cookCache() const noexcept
    {
        return m_cookCache;
    }
    CookCache& cookCache() noexcept
    {
        return m_cookCache;
    }

    // Computes the deterministic 256-bit content-addressed cook cache key for `guid`,
    // incorporating source SHA-256, canonical .meta settings hash, schemaVersion, and
    // the recursive artifact keys of all dependencies.
    Sha256Digest computeArtifactKey(const AssetGuid& guid, std::uint32_t schemaVersion) const;

    // Extra text folded into the artifact key of every asset of `type` (M4-04,
    // M4-06). The cooker sets the component-registry and bake-hook signatures
    // here, so changing a component definition or a baker recooks the assets
    // that depend on it. Dependents inherit the change through the key chain.
    void setArtifactSalt(AssetType type, std::string salt);
    const std::string& artifactSalt(AssetType type) const noexcept;

    // Returns the list of assets requiring cooking in deterministic topological
    // order (dependencies before dependents).
    bool determineCookPlan(std::vector<AssetGuid>& outCookPlan, bool forceAll = false,
                           std::string* outError = nullptr) const;

    static std::string normalizeLogicalPath(std::string_view rawPath);
    static std::uint32_t schemaVersionForType(AssetType type) noexcept;

private:
    void discoverImplicitDependencies(const AssetRecord& record,
                                      std::vector<AssetGuid>& outDeps) const;

    Sha256Digest computeArtifactKeyInternal(const AssetGuid& guid, std::uint32_t schemaVersion,
                                            std::unordered_map<AssetGuid, Sha256Digest>& memo,
                                            std::set<AssetGuid>& visiting) const;

    std::filesystem::path m_sourceRoot;
    CookCache m_cookCache;
    std::map<AssetGuid, AssetRecord> m_records;
    std::unordered_map<std::string, AssetGuid> m_pathIndex;
    AssetDependencyGraph m_graph;
    std::map<AssetType, std::string> m_artifactSalts;
};

} // namespace ge::assets
