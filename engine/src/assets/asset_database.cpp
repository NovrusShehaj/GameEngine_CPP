// engine/src/assets/asset_database.cpp
#include "assets/asset_database.h"

#include "assets/cooked_formats.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <queue>
#include <sstream>

namespace ge::assets
{

namespace
{

std::string toLowerAscii(std::string_view sv)
{
    std::string out(sv);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

std::string_view trimView(std::string_view sv) noexcept
{
    while (!sv.empty() &&
           (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n')) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() &&
           (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n')) {
        sv.remove_suffix(1);
    }
    return sv;
}

std::string readFileStringBounded(const std::filesystem::path& path,
                                  std::size_t maxBytes = std::size_t{4} * 1024u * 1024u)
{
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) {
        return {};
    }
    const std::streamoff sz = file.tellg();
    if (sz <= 0 || static_cast<std::size_t>(sz) > maxBytes) {
        return {};
    }
    file.seekg(0, std::ios::beg);
    std::string text(static_cast<std::size_t>(sz), '\0');
    file.read(text.data(), sz);
    return text;
}

} // namespace

// ===========================================================================
// AssetDependencyGraph
// ===========================================================================

void AssetDependencyGraph::addNode(const AssetGuid& guid)
{
    if (!guid.valid()) {
        return;
    }
    m_nodes.insert(guid);
    m_forwardDeps.try_emplace(guid);
    m_reverseDeps.try_emplace(guid);
}

void AssetDependencyGraph::setDependencies(const AssetGuid& dependent,
                                           const std::vector<AssetGuid>& dependencies)
{
    if (!dependent.valid()) {
        return;
    }
    addNode(dependent);

    if (const auto it = m_forwardDeps.find(dependent); it != m_forwardDeps.end()) {
        for (const AssetGuid& oldDep : it->second) {
            if (auto revIt = m_reverseDeps.find(oldDep); revIt != m_reverseDeps.end()) {
                revIt->second.erase(dependent);
            }
        }
        it->second.clear();
    }

    for (const AssetGuid& dep : dependencies) {
        if (!dep.valid() || dep == dependent) {
            continue;
        }
        addNode(dep);
        m_forwardDeps[dependent].insert(dep);
        m_reverseDeps[dep].insert(dependent);
    }
}

void AssetDependencyGraph::addDependency(const AssetGuid& dependent, const AssetGuid& dependency)
{
    if (!dependent.valid() || !dependency.valid() || dependent == dependency) {
        return;
    }
    addNode(dependent);
    addNode(dependency);
    m_forwardDeps[dependent].insert(dependency);
    m_reverseDeps[dependency].insert(dependent);
}

void AssetDependencyGraph::removeNode(const AssetGuid& guid)
{
    if (const auto it = m_forwardDeps.find(guid); it != m_forwardDeps.end()) {
        for (const AssetGuid& dep : it->second) {
            if (auto revIt = m_reverseDeps.find(dep); revIt != m_reverseDeps.end()) {
                revIt->second.erase(guid);
            }
        }
        m_forwardDeps.erase(it);
    }
    if (const auto revIt = m_reverseDeps.find(guid); revIt != m_reverseDeps.end()) {
        for (const AssetGuid& dependent : revIt->second) {
            if (auto fwdIt = m_forwardDeps.find(dependent); fwdIt != m_forwardDeps.end()) {
                fwdIt->second.erase(guid);
            }
        }
        m_reverseDeps.erase(revIt);
    }
    m_nodes.erase(guid);
}

void AssetDependencyGraph::clear()
{
    m_nodes.clear();
    m_forwardDeps.clear();
    m_reverseDeps.clear();
}

std::size_t AssetDependencyGraph::edgeCount() const noexcept
{
    std::size_t total = 0;
    for (const auto& [node, deps] : m_forwardDeps) {
        (void)node;
        total += deps.size();
    }
    return total;
}

std::vector<AssetGuid> AssetDependencyGraph::dependenciesOf(const AssetGuid& dependent) const
{
    const auto it = m_forwardDeps.find(dependent);
    if (it == m_forwardDeps.end()) {
        return {};
    }
    return std::vector<AssetGuid>(it->second.begin(), it->second.end());
}

std::vector<AssetGuid> AssetDependencyGraph::dependentsOf(const AssetGuid& dependency) const
{
    const auto it = m_reverseDeps.find(dependency);
    if (it == m_reverseDeps.end()) {
        return {};
    }
    return std::vector<AssetGuid>(it->second.begin(), it->second.end());
}

std::vector<AssetGuid>
AssetDependencyGraph::transitiveDependenciesOf(const AssetGuid& dependent) const
{
    std::set<AssetGuid> visited;
    std::queue<AssetGuid> q;
    for (const AssetGuid& d : dependenciesOf(dependent)) {
        if (visited.insert(d).second) {
            q.push(d);
        }
    }
    while (!q.empty()) {
        const AssetGuid cur = q.front();
        q.pop();
        for (const AssetGuid& next : dependenciesOf(cur)) {
            if (visited.insert(next).second) {
                q.push(next);
            }
        }
    }
    return std::vector<AssetGuid>(visited.begin(), visited.end());
}

std::vector<AssetGuid> AssetDependencyGraph::invalidationSet(const AssetGuid& changedGuid) const
{
    if (m_nodes.find(changedGuid) == m_nodes.end()) {
        return {};
    }
    std::set<AssetGuid> affected;
    std::queue<AssetGuid> q;
    affected.insert(changedGuid);
    q.push(changedGuid);

    while (!q.empty()) {
        const AssetGuid cur = q.front();
        q.pop();
        for (const AssetGuid& rev : dependentsOf(cur)) {
            if (affected.insert(rev).second) {
                q.push(rev);
            }
        }
    }

    std::vector<AssetGuid> topo;
    if (topologicalCookOrder(topo)) {
        std::vector<AssetGuid> ordered;
        ordered.reserve(affected.size());
        for (const AssetGuid& g : topo) {
            if (affected.find(g) != affected.end()) {
                ordered.push_back(g);
            }
        }
        return ordered;
    }
    return std::vector<AssetGuid>(affected.begin(), affected.end());
}

bool AssetDependencyGraph::hasCycle(std::vector<AssetGuid>* outCyclePath) const
{
    enum class Color : std::uint8_t { White = 0, Gray = 1, Black = 2 };
    std::map<AssetGuid, Color> color;
    std::map<AssetGuid, AssetGuid> parent;
    for (const AssetGuid& n : m_nodes) {
        color[n] = Color::White;
    }

    auto dfs = [&](auto& self, const AssetGuid& u) -> bool {
        color[u] = Color::Gray;
        if (const auto it = m_forwardDeps.find(u); it != m_forwardDeps.end()) {
            for (const AssetGuid& v : it->second) {
                const Color c = color[v];
                if (c == Color::Gray) {
                    if (outCyclePath != nullptr) {
                        outCyclePath->clear();
                        outCyclePath->push_back(v);
                        AssetGuid cur = u;
                        while (cur != v && cur.valid()) {
                            outCyclePath->push_back(cur);
                            cur = parent[cur];
                        }
                        outCyclePath->push_back(v);
                        std::reverse(outCyclePath->begin(), outCyclePath->end());
                    }
                    return true;
                }
                if (c == Color::White) {
                    parent[v] = u;
                    if (self(self, v)) {
                        return true;
                    }
                }
            }
        }
        color[u] = Color::Black;
        return false;
    };

    for (const AssetGuid& n : m_nodes) {
        if (color[n] == Color::White) {
            if (dfs(dfs, n)) {
                return true;
            }
        }
    }
    return false;
}

bool AssetDependencyGraph::topologicalCookOrder(std::vector<AssetGuid>& outOrder,
                                                std::string* outError) const
{
    outOrder.clear();
    outOrder.reserve(m_nodes.size());

    // In-degree = number of dependencies that must be cooked BEFORE a node.
    std::map<AssetGuid, std::size_t> unresolvedDeps;
    std::set<AssetGuid> ready;

    for (const AssetGuid& node : m_nodes) {
        std::size_t depCount = 0;
        if (const auto it = m_forwardDeps.find(node); it != m_forwardDeps.end()) {
            depCount = it->second.size();
        }
        unresolvedDeps[node] = depCount;
        if (depCount == 0) {
            ready.insert(node);
        }
    }

    while (!ready.empty()) {
        const auto firstIt = ready.begin();
        const AssetGuid current = *firstIt;
        ready.erase(firstIt);
        outOrder.push_back(current);

        if (const auto revIt = m_reverseDeps.find(current); revIt != m_reverseDeps.end()) {
            for (const AssetGuid& dependent : revIt->second) {
                auto& rem = unresolvedDeps[dependent];
                if (rem > 0) {
                    --rem;
                    if (rem == 0) {
                        ready.insert(dependent);
                    }
                }
            }
        }
    }

    if (outOrder.size() != m_nodes.size()) {
        if (outError != nullptr) {
            std::vector<AssetGuid> cycle;
            hasCycle(&cycle);
            std::ostringstream oss;
            oss << "AssetDependencyGraph cycle detected";
            if (!cycle.empty()) {
                oss << ": ";
                for (std::size_t i = 0; i < cycle.size(); ++i) {
                    if (i > 0) {
                        oss << " -> ";
                    }
                    oss << cycle[i].toString();
                }
            }
            *outError = oss.str();
        }
        return false;
    }
    return true;
}

// ===========================================================================
// CookCache
// ===========================================================================

CookCache::CookCache(std::filesystem::path cacheRoot) : m_cacheRoot(std::move(cacheRoot)) {}

void CookCache::setCacheRoot(std::filesystem::path cacheRoot)
{
    m_cacheRoot = std::move(cacheRoot);
}

std::filesystem::path CookCache::manifestPath() const
{
    return m_cacheRoot / "cook_cache.manifest";
}

std::filesystem::path CookCache::cookedFilePath(const AssetGuid& guid, AssetType type) const
{
    std::string filename = guid.toString();
    filename += cookedExtensionForType(type);
    return m_cacheRoot / "cooked" / filename;
}

std::filesystem::path CookCache::blobFilePath(const Sha256Digest& artifactKey) const
{
    return m_cacheRoot / "blobs" / (artifactKey.toHex() + ".gebin");
}

bool CookCache::loadManifest(std::string* outError)
{
    clear();
    if (m_cacheRoot.empty()) {
        return true;
    }
    const std::filesystem::path mp = manifestPath();
    std::error_code ec;
    if (!std::filesystem::exists(mp, ec)) {
        return true;
    }

    std::ifstream file(mp, std::ios::binary);
    if (!file) {
        if (outError != nullptr) {
            *outError = "Cannot open cook cache manifest: " + mp.string();
        }
        return false;
    }

    std::string line;
    std::size_t lineNum = 0;
    while (std::getline(file, line)) {
        ++lineNum;
        const std::string_view sv = trimView(line);
        if (sv.empty() || sv.front() == '#') {
            continue;
        }
        if (sv.starts_with("manifest_version=")) {
            continue;
        }

        // Tab-separated columns:
        // guid \t assetType \t schemaVersion \t artifactKeyHex \t payloadHashHex \t byteSize \t
        // cookedRelPath \t logicalPath
        std::vector<std::string_view> cols;
        std::size_t start = 0;
        while (start <= sv.size()) {
            const std::size_t tab = sv.find('\t', start);
            cols.push_back(tab == std::string_view::npos ? sv.substr(start)
                                                         : sv.substr(start, tab - start));
            if (tab == std::string_view::npos) {
                break;
            }
            start = tab + 1;
        }
        if (cols.size() != 8) {
            if (outError != nullptr) {
                *outError = "Malformed cook_cache.manifest line " + std::to_string(lineNum);
            }
            return false;
        }

        CookCacheEntry entry{};
        entry.guid = AssetGuid::parse(cols[0]);
        entry.assetType = assetTypeFromString(cols[1]);
        entry.schemaVersion =
            static_cast<std::uint32_t>(std::strtoul(std::string(cols[2]).c_str(), nullptr, 10));
        if (!entry.guid.valid() || entry.assetType == AssetType::Unknown ||
            !Sha256Digest::fromHex(cols[3], entry.artifactKeyHash) ||
            !Sha256Digest::fromHex(cols[4], entry.cookedPayloadHash)) {
            if (outError != nullptr) {
                *outError = "Invalid entry in cook_cache.manifest line " + std::to_string(lineNum);
            }
            return false;
        }
        entry.cookedByteSize =
            static_cast<std::uint64_t>(std::strtoull(std::string(cols[5]).c_str(), nullptr, 10));
        entry.cookedRelativePath = std::string(cols[6]);
        entry.logicalPath = AssetDatabase::normalizeLogicalPath(cols[7]);

        m_pathToGuid[entry.logicalPath] = entry.guid;
        m_entries[entry.guid] = std::move(entry);
    }
    return true;
}

bool CookCache::saveManifest(std::string* outError) const
{
    if (m_cacheRoot.empty()) {
        return true;
    }
    std::error_code ec;
    std::filesystem::create_directories(m_cacheRoot, ec);
    const std::filesystem::path mp = manifestPath();
    std::ofstream file(mp, std::ios::binary | std::ios::trunc);
    if (!file) {
        if (outError != nullptr) {
            *outError = "Cannot write cook cache manifest: " + mp.string();
        }
        return false;
    }

    file << "# GameEngine Content-Hashed Cook Cache Manifest (M4-01, M4-02)\n";
    file << "manifest_version=1\n";
    for (const auto& [guid, entry] : m_entries) {
        file << guid.toString() << '\t' << assetTypeToString(entry.assetType) << '\t'
             << entry.schemaVersion << '\t' << entry.artifactKeyHash.toHex() << '\t'
             << entry.cookedPayloadHash.toHex() << '\t' << entry.cookedByteSize << '\t'
             << entry.cookedRelativePath << '\t' << entry.logicalPath << '\n';
    }
    return static_cast<bool>(file);
}

bool CookCache::isUpToDate(const AssetGuid& guid, std::uint32_t expectedSchemaVersion,
                           const Sha256Digest& expectedArtifactKey,
                           std::filesystem::path* outCookedFile) const
{
    const auto it = m_entries.find(guid);
    if (it == m_entries.end()) {
        return false;
    }
    const CookCacheEntry& entry = it->second;
    if (entry.schemaVersion != expectedSchemaVersion ||
        entry.artifactKeyHash != expectedArtifactKey) {
        return false;
    }

    const std::filesystem::path cookedPath = m_cacheRoot / entry.cookedRelativePath;
    std::error_code ec;
    if (!std::filesystem::exists(cookedPath, ec) ||
        std::filesystem::file_size(cookedPath, ec) != entry.cookedByteSize) {
        return false;
    }

    // Verify the 64-byte cooked binary header & payload SHA-256 on disk
    std::ifstream file(cookedPath, std::ios::binary);
    if (!file) {
        return false;
    }
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(entry.cookedByteSize));
    file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!file) {
        return false;
    }

    CookedBinaryHeader hdr{};
    std::span<const std::uint8_t> payload{};
    if (!unpackCookedBinaryEnvelope(bytes, hdr, payload)) {
        return false;
    }
    if (hdr.guid != guid || hdr.assetType != entry.assetType ||
        hdr.schemaVersion != expectedSchemaVersion ||
        hdr.payloadSha256 != entry.cookedPayloadHash) {
        return false;
    }

    if (outCookedFile != nullptr) {
        *outCookedFile = cookedPath;
    }
    return true;
}

bool CookCache::tryRestoreFromBlobCache(const AssetGuid& guid, std::string_view logicalPath,
                                        AssetType type, std::uint32_t schemaVersion,
                                        const Sha256Digest& artifactKey,
                                        std::filesystem::path& outCookedFile)
{
    if (m_cacheRoot.empty()) {
        return false;
    }
    const std::filesystem::path blobPath = blobFilePath(artifactKey);
    std::error_code ec;
    if (!std::filesystem::exists(blobPath, ec)) {
        return false;
    }

    std::ifstream in(blobPath, std::ios::binary | std::ios::ate);
    if (!in) {
        return false;
    }
    const std::streamoff sz = in.tellg();
    if (sz < static_cast<std::streamoff>(kCookedBinaryHeaderSize)) {
        return false;
    }
    in.seekg(0, std::ios::beg);
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(sz));
    in.read(reinterpret_cast<char*>(bytes.data()), sz);
    if (!in) {
        return false;
    }

    CookedBinaryHeader hdr{};
    std::span<const std::uint8_t> payload{};
    if (!unpackCookedBinaryEnvelope(bytes, hdr, payload)) {
        return false;
    }
    if (hdr.guid != guid || hdr.assetType != type || hdr.schemaVersion != schemaVersion) {
        return false;
    }

    return storeCookedArtifact(guid, logicalPath, type, schemaVersion, artifactKey,
                               hdr.payloadSha256, bytes, outCookedFile, nullptr);
}

bool CookCache::storeCookedArtifact(const AssetGuid& guid, std::string_view logicalPath,
                                    AssetType type, std::uint32_t schemaVersion,
                                    const Sha256Digest& artifactKey,
                                    const Sha256Digest& payloadSha256,
                                    std::span<const std::uint8_t> cookedBinaryBytes,
                                    std::filesystem::path& outCookedFile, std::string* outError)
{
    if (m_cacheRoot.empty()) {
        if (outError != nullptr) {
            *outError = "CookCache root directory is not configured";
        }
        return false;
    }

    const std::filesystem::path targetPath = cookedFilePath(guid, type);
    const std::filesystem::path blobPath = blobFilePath(artifactKey);

    std::error_code ec;
    std::filesystem::create_directories(targetPath.parent_path(), ec);
    std::filesystem::create_directories(blobPath.parent_path(), ec);

    {
        std::ofstream out(targetPath, std::ios::binary | std::ios::trunc);
        if (!out) {
            if (outError != nullptr) {
                *outError = "Failed to open cooked output file: " + targetPath.string();
            }
            return false;
        }
        out.write(reinterpret_cast<const char*>(cookedBinaryBytes.data()),
                  static_cast<std::streamsize>(cookedBinaryBytes.size()));
        if (!out) {
            if (outError != nullptr) {
                *outError = "Failed to write cooked output file: " + targetPath.string();
            }
            return false;
        }
    }

    if (!std::filesystem::exists(blobPath, ec)) {
        std::ofstream blobOut(blobPath, std::ios::binary | std::ios::trunc);
        if (blobOut) {
            blobOut.write(reinterpret_cast<const char*>(cookedBinaryBytes.data()),
                          static_cast<std::streamsize>(cookedBinaryBytes.size()));
        }
    }

    CookCacheEntry entry{};
    entry.guid = guid;
    entry.logicalPath = AssetDatabase::normalizeLogicalPath(logicalPath);
    entry.assetType = type;
    entry.schemaVersion = schemaVersion;
    entry.artifactKeyHash = artifactKey;
    entry.cookedPayloadHash = payloadSha256;
    entry.cookedRelativePath =
        std::string("cooked/") + guid.toString() + std::string(cookedExtensionForType(type));
    entry.cookedByteSize = static_cast<std::uint64_t>(cookedBinaryBytes.size());

    m_pathToGuid[entry.logicalPath] = guid;
    m_entries[guid] = std::move(entry);
    outCookedFile = targetPath;
    return true;
}

const CookCacheEntry* CookCache::findEntry(const AssetGuid& guid) const
{
    const auto it = m_entries.find(guid);
    return it != m_entries.end() ? &it->second : nullptr;
}

const CookCacheEntry* CookCache::findByLogicalPath(std::string_view logicalPath) const
{
    const std::string norm = AssetDatabase::normalizeLogicalPath(logicalPath);
    const auto it = m_pathToGuid.find(norm);
    if (it == m_pathToGuid.end()) {
        return nullptr;
    }
    return findEntry(it->second);
}

// ===========================================================================
// AssetDatabase
// ===========================================================================

AssetDatabase::AssetDatabase(std::filesystem::path sourceRoot, std::filesystem::path cacheRoot)
    : m_sourceRoot(std::move(sourceRoot)), m_cookCache(std::move(cacheRoot))
{
}

std::string AssetDatabase::normalizeLogicalPath(std::string_view rawPath)
{
    std::string out;
    out.reserve(rawPath.size());
    for (const char c : rawPath) {
        const char norm = (c == '\\') ? '/' : c;
        if (norm == '/' && !out.empty() && out.back() == '/') {
            continue;
        }
        out.push_back(norm);
    }
    out = std::filesystem::path(out).lexically_normal().generic_string();
    while (out.size() >= 2 && out[0] == '.' && out[1] == '/') {
        out.erase(0, 2);
    }
    if (out == ".") {
        out.clear();
    }
    return out;
}

std::uint32_t AssetDatabase::schemaVersionForType(AssetType type) noexcept
{
    switch (type) {
    case AssetType::Mesh:
        return kCookedMeshSchemaVersion;
    case AssetType::Texture:
        return kCookedTextureSchemaVersion;
    case AssetType::Material:
        return kCookedMaterialSchemaVersion;
    case AssetType::Shader:
        return kCookedShaderSchemaVersion;
    case AssetType::Audio:
        return kCookedAudioSchemaVersion;
    case AssetType::Scene:
        return kCookedSceneSchemaVersion;
    case AssetType::Prefab:
        return kCookedPrefabSchemaVersion;
    case AssetType::Level:
        return kCookedLevelSchemaVersion;
    case AssetType::Skeleton:
        return kCookedSkeletonSchemaVersion;
    case AssetType::Clip:
        return kCookedClipSchemaVersion;
    case AssetType::Unknown:
    default:
        return 1;
    }
}

bool AssetDatabase::scan(bool writeMissingMetaSidecars, std::string* outError)
{
    m_records.clear();
    m_pathIndex.clear();
    m_graph.clear();

    std::error_code ec;
    if (!std::filesystem::exists(m_sourceRoot, ec) ||
        !std::filesystem::is_directory(m_sourceRoot, ec)) {
        if (outError != nullptr) {
            *outError = "Asset source root does not exist: " + m_sourceRoot.string();
        }
        return false;
    }

    const std::filesystem::path canonicalSourceRoot =
        std::filesystem::weakly_canonical(m_sourceRoot, ec);
    const std::filesystem::path canonicalCacheRoot =
        m_cookCache.cacheRoot().empty()
            ? std::filesystem::path{}
            : std::filesystem::weakly_canonical(m_cookCache.cacheRoot(), ec);

    // Collect candidate files in deterministic lexicographical order
    std::vector<std::filesystem::path> sourceFiles;
    for (auto it = std::filesystem::recursive_directory_iterator(m_sourceRoot, ec);
         it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        if (ec) {
            break;
        }
        const std::filesystem::path entryPath = it->path();
        const std::string filename = entryPath.filename().string();
        if (!filename.empty() && filename.front() == '.') {
            if (it->is_directory(ec)) {
                it.disable_recursion_pending();
            }
            continue;
        }
        if (!canonicalCacheRoot.empty() && it->is_directory(ec)) {
            const std::filesystem::path canonEntry =
                std::filesystem::weakly_canonical(entryPath, ec);
            if (canonEntry == canonicalCacheRoot) {
                it.disable_recursion_pending();
                continue;
            }
        }
        if (!it->is_regular_file(ec)) {
            continue;
        }
        if (entryPath.extension() == ".meta") {
            continue;
        }
        const AssetType inferred = inferAssetTypeFromPath(entryPath);
        if (inferred == AssetType::Unknown) {
            continue;
        }
        sourceFiles.push_back(entryPath);
    }

    std::sort(sourceFiles.begin(), sourceFiles.end());

    // Pass 1: Load or generate .meta sidecars and register AssetRecords
    for (const std::filesystem::path& absPath : sourceFiles) {
        const std::filesystem::path relPath = std::filesystem::relative(absPath, m_sourceRoot, ec);
        const std::string logicalPath = normalizeLogicalPath(relPath.generic_string());
        const std::filesystem::path metaPath = AssetMeta::sidecarPathFor(absPath);

        Sha256Digest sourceSha{};
        if (!Sha256Hasher::hashFile(absPath, sourceSha, outError)) {
            return false;
        }

        AssetMeta meta{};
        if (std::filesystem::exists(metaPath, ec)) {
            if (!AssetMeta::loadFromFile(metaPath, meta, outError)) {
                return false;
            }
            if (meta.assetType == AssetType::Unknown) {
                meta.assetType = inferAssetTypeFromPath(absPath);
            }
            // M4-04 migration: `.scene` documents were cooked as model scenes in
            // M4-02/03 and are levels now. The GUID is kept, so references to
            // the level stay valid; only the recorded type changes.
            if (meta.assetType == AssetType::Scene &&
                inferAssetTypeFromPath(absPath) == AssetType::Level) {
                meta.assetType = AssetType::Level;
                if (writeMissingMetaSidecars && !meta.saveToFile(metaPath, outError)) {
                    return false;
                }
            }
        } else {
            meta.metaVersion = AssetMeta::kCurrentMetaVersion;
            meta.guid = AssetGuid::fromPathDeterministic(logicalPath);
            meta.assetType = inferAssetTypeFromPath(absPath);
            meta.importerVersion = 1;
            meta.sourceSha256 = sourceSha;

            // Default normal-map heuristic from filename
            const std::string lowerName = toLowerAscii(absPath.stem().string());
            if (meta.assetType == AssetType::Texture) {
                if (lowerName.ends_with("_normal") || lowerName.ends_with("_norm") ||
                    lowerName.ends_with("_nrm")) {
                    meta.importSettings.colorSpace = "normal_map";
                } else if (lowerName.ends_with("_mr") || lowerName.ends_with("_orm") ||
                           lowerName.ends_with("_roughness") || lowerName.ends_with("_metallic") ||
                           lowerName.ends_with("_ao") ||
                           toLowerAscii(absPath.extension().string()) == ".hdr") {
                    meta.importSettings.colorSpace = "linear";
                }
            }

            if (writeMissingMetaSidecars) {
                if (!meta.saveToFile(metaPath, outError)) {
                    return false;
                }
            }
        }

        // Reject duplicate GUID collisions
        if (const auto existingIt = m_records.find(meta.guid); existingIt != m_records.end()) {
            if (outError != nullptr) {
                *outError = "Duplicate AssetGuid " + meta.guid.toString() + " shared by '" +
                            existingIt->second.logicalPath + "' and '" + logicalPath + "'";
            }
            return false;
        }

        AssetRecord rec{};
        rec.guid = meta.guid;
        rec.logicalPath = logicalPath;
        rec.absoluteSourcePath = absPath;
        rec.absoluteMetaPath = metaPath;
        rec.meta = std::move(meta);
        rec.currentSourceSha256 = sourceSha;

        m_pathIndex[rec.logicalPath] = rec.guid;
        m_graph.addNode(rec.guid);
        m_records.emplace(rec.guid, std::move(rec));
    }

    // Pass 2: Resolve explicit & implicit dependencies into AssetDependencyGraph
    for (const auto& [guid, rec] : m_records) {
        std::vector<AssetGuid> deps;
        for (const AssetGuid& explicitGuid : rec.meta.dependencyGuids) {
            if (m_records.find(explicitGuid) != m_records.end()) {
                deps.push_back(explicitGuid);
            }
        }
        for (const std::string& explicitPath : rec.meta.dependencyPaths) {
            if (const AssetRecord* target = findByPath(explicitPath)) {
                deps.push_back(target->guid);
            }
        }
        discoverImplicitDependencies(rec, deps);
        m_graph.setDependencies(guid, deps);
    }

    // Verify dependency graph has no cycles
    std::vector<AssetGuid> topo;
    if (!m_graph.topologicalCookOrder(topo, outError)) {
        return false;
    }

    if (!m_cookCache.cacheRoot().empty()) {
        if (!m_cookCache.loadManifest(outError)) {
            return false;
        }
    }

    (void)canonicalSourceRoot;
    return true;
}

void AssetDatabase::discoverImplicitDependencies(const AssetRecord& record,
                                                 std::vector<AssetGuid>& outDeps) const
{
    const std::filesystem::path parentRel = std::filesystem::path(record.logicalPath).parent_path();

    auto resolveRelativeOrRoot = [&](std::string_view refText) -> const AssetRecord* {
        refText = trimView(refText);
        if (refText.empty()) {
            return nullptr;
        }
        const AssetGuid maybeGuid = AssetGuid::parse(refText);
        if (maybeGuid.valid()) {
            return findByGuid(maybeGuid);
        }
        if (!parentRel.empty()) {
            const std::string relCandidate =
                normalizeLogicalPath((parentRel / std::filesystem::path(refText)).generic_string());
            if (const AssetRecord* hit = findByPath(relCandidate)) {
                return hit;
            }
        }
        return findByPath(refText);
    };

    if (record.meta.assetType == AssetType::Shader) {
        const std::string ext = toLowerAscii(record.absoluteSourcePath.extension().string());
        if (!record.meta.importSettings.companionStagePath.empty()) {
            if (const AssetRecord* comp =
                    resolveRelativeOrRoot(record.meta.importSettings.companionStagePath)) {
                outDeps.push_back(comp->guid);
            }
        } else if (ext == ".vert") {
            std::filesystem::path autoFrag = std::filesystem::path(record.logicalPath);
            autoFrag.replace_extension(".frag");
            if (const AssetRecord* fragRec = findByPath(autoFrag.generic_string())) {
                outDeps.push_back(fragRec->guid);
            }
        }

        const std::string text = readFileStringBounded(record.absoluteSourcePath);
        std::size_t lineStart = 0;
        while (lineStart <= text.size()) {
            const std::size_t lineEnd = text.find('\n', lineStart);
            std::string_view line =
                (lineEnd == std::string_view::npos)
                    ? std::string_view(text).substr(lineStart)
                    : std::string_view(text).substr(lineStart, lineEnd - lineStart);
            line = trimView(line);
            if (line.starts_with("#include")) {
                const std::size_t q1 = line.find('"');
                const std::size_t q2 = (q1 != std::string_view::npos) ? line.find('"', q1 + 1)
                                                                      : std::string_view::npos;
                if (q1 != std::string_view::npos && q2 != std::string_view::npos && q2 > q1 + 1) {
                    const std::string_view incTarget = line.substr(q1 + 1, q2 - q1 - 1);
                    if (const AssetRecord* incRec = resolveRelativeOrRoot(incTarget)) {
                        outDeps.push_back(incRec->guid);
                    }
                }
            } else if (ext == ".shader" && !line.empty() && line.front() != '#') {
                const std::size_t eq = line.find('=');
                if (eq != std::string_view::npos) {
                    const std::string key = toLowerAscii(trimView(line.substr(0, eq)));
                    const std::string_view val = trimView(line.substr(eq + 1));
                    if (key == "vertex" || key == "fragment" || key == "compute") {
                        if (const AssetRecord* stageRec = resolveRelativeOrRoot(val)) {
                            outDeps.push_back(stageRec->guid);
                        }
                    }
                }
            }
            if (lineEnd == std::string_view::npos) {
                break;
            }
            lineStart = lineEnd + 1;
        }
    } else if (record.meta.assetType == AssetType::Material ||
               record.meta.assetType == AssetType::Scene ||
               record.meta.assetType == AssetType::Prefab ||
               record.meta.assetType == AssetType::Level) {
        const std::string text = readFileStringBounded(record.absoluteSourcePath);
        const std::string ext = toLowerAscii(record.absoluteSourcePath.extension().string());
        const bool jsonDocument = (record.meta.assetType == AssetType::Prefab ||
                                   record.meta.assetType == AssetType::Level) &&
                                  text.find_first_not_of(" \t\r\n") != std::string::npos &&
                                  text[text.find_first_not_of(" \t\r\n")] == '{';
        if (jsonDocument) {
            // M4-04 JSON documents reference assets and prefabs by GUID string.
            // Every canonical 36-character GUID literal that names a database
            // record is a dependency, so editing a prefab recooks every level
            // and prefab that instances it.
            std::size_t pos = 0;
            while ((pos = text.find('"', pos)) != std::string::npos) {
                const std::size_t end = text.find('"', pos + 1);
                if (end == std::string::npos) {
                    break;
                }
                if (end - pos - 1 == 36u) {
                    const AssetGuid g =
                        AssetGuid::parse(std::string_view(text).substr(pos + 1, 36));
                    if (g.valid() && g != record.guid && findByGuid(g) != nullptr) {
                        outDeps.push_back(g);
                    }
                }
                pos = end + 1;
            }
        } else if (ext == ".mat" || ext == ".material" || ext == ".scene") {
            std::size_t lineStart = 0;
            while (lineStart <= text.size()) {
                const std::size_t lineEnd = text.find('\n', lineStart);
                std::string_view line =
                    (lineEnd == std::string_view::npos)
                        ? std::string_view(text).substr(lineStart)
                        : std::string_view(text).substr(lineStart, lineEnd - lineStart);
                line = trimView(line);
                if (!line.empty() && line.front() != '#') {
                    const std::size_t eq = line.find('=');
                    if (eq != std::string_view::npos) {
                        const std::string key = toLowerAscii(trimView(line.substr(0, eq)));
                        const std::string_view val = trimView(line.substr(eq + 1));
                        if (key.find("texture") != std::string::npos ||
                            key.find("shader") != std::string::npos ||
                            key.find("mesh") != std::string::npos ||
                            key.find("material") != std::string::npos ||
                            key.find("audio") != std::string::npos) {
                            std::size_t tokStart = 0;
                            while (tokStart <= val.size()) {
                                const std::size_t comma = val.find(',', tokStart);
                                const std::string_view item =
                                    (comma == std::string_view::npos)
                                        ? val.substr(tokStart)
                                        : val.substr(tokStart, comma - tokStart);
                                if (const AssetRecord* depRec = resolveRelativeOrRoot(item)) {
                                    outDeps.push_back(depRec->guid);
                                }
                                if (comma == std::string_view::npos) {
                                    break;
                                }
                                tokStart = comma + 1;
                            }
                        }
                    }
                }
                if (lineEnd == std::string_view::npos) {
                    break;
                }
                lineStart = lineEnd + 1;
            }
        } else if (ext == ".gltf") {
            // Scan `"uri"` fields inside .gltf JSON for referenced textures in the database
            std::size_t pos = 0;
            while ((pos = text.find("\"uri\"", pos)) != std::string::npos) {
                const std::size_t colon = text.find(':', pos + 5);
                if (colon == std::string::npos) {
                    break;
                }
                const std::size_t q1 = text.find('"', colon + 1);
                const std::size_t q2 =
                    (q1 != std::string::npos) ? text.find('"', q1 + 1) : std::string::npos;
                if (q1 == std::string::npos || q2 == std::string::npos) {
                    break;
                }
                const std::string_view uri(text.data() + q1 + 1, q2 - q1 - 1);
                if (!uri.starts_with("data:")) {
                    if (const AssetRecord* depRec = resolveRelativeOrRoot(uri)) {
                        outDeps.push_back(depRec->guid);
                    }
                }
                pos = q2 + 1;
            }
        }
    }
}

const AssetRecord* AssetDatabase::findByGuid(const AssetGuid& guid) const
{
    const auto it = m_records.find(guid);
    return it != m_records.end() ? &it->second : nullptr;
}

const AssetRecord* AssetDatabase::findByPath(std::string_view logicalPath) const
{
    const std::string norm = normalizeLogicalPath(logicalPath);
    const auto it = m_pathIndex.find(norm);
    if (it == m_pathIndex.end()) {
        return nullptr;
    }
    return findByGuid(it->second);
}

void AssetDatabase::setArtifactSalt(AssetType type, std::string salt)
{
    if (salt.empty()) {
        m_artifactSalts.erase(type);
    } else {
        m_artifactSalts[type] = std::move(salt);
    }
}

const std::string& AssetDatabase::artifactSalt(AssetType type) const noexcept
{
    static const std::string kEmpty;
    const auto it = m_artifactSalts.find(type);
    return it != m_artifactSalts.end() ? it->second : kEmpty;
}

Sha256Digest AssetDatabase::computeArtifactKey(const AssetGuid& guid,
                                               std::uint32_t schemaVersion) const
{
    std::unordered_map<AssetGuid, Sha256Digest> memo;
    std::set<AssetGuid> visiting;
    return computeArtifactKeyInternal(guid, schemaVersion, memo, visiting);
}

Sha256Digest
AssetDatabase::computeArtifactKeyInternal(const AssetGuid& guid, std::uint32_t schemaVersion,
                                          std::unordered_map<AssetGuid, Sha256Digest>& memo,
                                          std::set<AssetGuid>& visiting) const
{
    if (const auto memoIt = memo.find(guid); memoIt != memo.end()) {
        return memoIt->second;
    }
    const AssetRecord* rec = findByGuid(guid);
    if (rec == nullptr || !visiting.insert(guid).second) {
        return Sha256Digest{};
    }

    Sha256Hasher h;
    h.update("ge::assets::artifact_key::v1:");
    h.updateUint64LE(rec->guid.hi);
    h.updateUint64LE(rec->guid.lo);
    h.updateUint8(static_cast<std::uint8_t>(rec->meta.assetType));
    h.updateUint32LE(rec->meta.importerVersion);
    h.updateUint32LE(schemaVersion);
    h.updateDigest(rec->currentSourceSha256);
    h.updateDigest(rec->meta.importSettings.canonicalHash(rec->meta.assetType));
    if (const auto salt = m_artifactSalts.find(rec->meta.assetType);
        salt != m_artifactSalts.end()) {
        h.update("salt:");
        h.update(salt->second);
    }

    // Also include external sidecar buffer hashes for .gltf files referencing .bin files
    if (toLowerAscii(rec->absoluteSourcePath.extension().string()) == ".gltf") {
        const std::string text = readFileStringBounded(rec->absoluteSourcePath);
        std::size_t pos = 0;
        while ((pos = text.find("\"uri\"", pos)) != std::string::npos) {
            const std::size_t colon = text.find(':', pos + 5);
            if (colon == std::string::npos) {
                break;
            }
            const std::size_t q1 = text.find('"', colon + 1);
            const std::size_t q2 =
                (q1 != std::string::npos) ? text.find('"', q1 + 1) : std::string::npos;
            if (q1 == std::string::npos || q2 == std::string::npos) {
                break;
            }
            const std::string uri(text.data() + q1 + 1, q2 - q1 - 1);
            if (!uri.starts_with("data:")) {
                const std::filesystem::path binPath = rec->absoluteSourcePath.parent_path() / uri;
                Sha256Digest binHash{};
                if (Sha256Hasher::hashFile(binPath, binHash)) {
                    h.update(uri);
                    h.updateDigest(binHash);
                }
            }
            pos = q2 + 1;
        }
    }

    const std::vector<AssetGuid> deps = m_graph.dependenciesOf(guid);
    h.updateUint32LE(static_cast<std::uint32_t>(deps.size()));
    for (const AssetGuid& depGuid : deps) {
        const AssetRecord* depRec = findByGuid(depGuid);
        const std::uint32_t depSchema =
            depRec != nullptr ? schemaVersionForType(depRec->meta.assetType) : 1u;
        const Sha256Digest depKey = computeArtifactKeyInternal(depGuid, depSchema, memo, visiting);
        h.updateUint64LE(depGuid.hi);
        h.updateUint64LE(depGuid.lo);
        h.updateDigest(depKey);
    }

    visiting.erase(guid);
    const Sha256Digest finalKey = h.finalize();
    memo[guid] = finalKey;
    return finalKey;
}

bool AssetDatabase::determineCookPlan(std::vector<AssetGuid>& outCookPlan, bool forceAll,
                                      std::string* outError) const
{
    outCookPlan.clear();
    std::vector<AssetGuid> topo;
    if (!m_graph.topologicalCookOrder(topo, outError)) {
        return false;
    }

    if (forceAll) {
        outCookPlan = std::move(topo);
        return true;
    }

    std::unordered_map<AssetGuid, Sha256Digest> memo;
    std::set<AssetGuid> visiting;
    std::set<AssetGuid> dirtySet;

    for (const AssetGuid& guid : topo) {
        const AssetRecord* rec = findByGuid(guid);
        if (rec == nullptr) {
            continue;
        }
        const std::uint32_t schemaVer = schemaVersionForType(rec->meta.assetType);
        const Sha256Digest key = computeArtifactKeyInternal(guid, schemaVer, memo, visiting);
        if (!m_cookCache.isUpToDate(guid, schemaVer, key)) {
            dirtySet.insert(guid);
            for (const AssetGuid& rev : m_graph.invalidationSet(guid)) {
                dirtySet.insert(rev);
            }
        }
    }

    for (const AssetGuid& guid : topo) {
        if (dirtySet.find(guid) != dirtySet.end()) {
            outCookPlan.push_back(guid);
        }
    }
    return true;
}

} // namespace ge::assets
