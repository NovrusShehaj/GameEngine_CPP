// engine/include/assets/pak_archive.h
// M4-03 Deterministic Versioned `.gepak` Archive Builder and Concurrent Reader:
//  - 64-byte `GPAK` v1 header with full SHA-256 digest over the Table of Contents
//  - 64-byte-aligned contiguous cooked `GECK` asset payloads sorted by AssetGuid
//  - O(1) lookup by AssetGuid or normalized logical path
//  - Thread-safe concurrent slice reads for JobSystem worker threads + SHA-256 verification
#pragma once

#include "assets/asset_database.h"
#include "assets/asset_guid.h"
#include "assets/asset_meta.h"
#include "assets/sha256.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ge::assets
{

inline constexpr std::size_t kPakHeaderSize = 64;
inline constexpr std::uint32_t kPakMagic = 0x4B415047u; // "GPAK" in little-endian
inline constexpr std::uint32_t kPakFormatVersion = 1;
inline constexpr std::size_t kPakPayloadAlignment = 64;

struct PakEntryInfo {
    AssetGuid guid{};
    AssetType assetType = AssetType::Unknown;
    std::uint32_t schemaVersion = 1;
    std::uint64_t dataOffset = 0;
    std::uint64_t dataByteSize = 0;
    Sha256Digest sha256{};
    std::string logicalPath;
};

struct PakBuildInput {
    AssetGuid guid{};
    AssetType assetType = AssetType::Unknown;
    std::uint32_t schemaVersion = 1;
    std::string logicalPath;
    std::vector<std::uint8_t> cookedBytes;
};

class PakArchiveWriter
{
public:
    // Serializes a set of cooked assets deterministically (sorted by AssetGuid,
    // 64-byte aligned payloads, SHA-256 TOC integrity) into an in-memory `.gepak` image.
    static bool buildToMemory(std::vector<PakBuildInput> inputs,
                              std::vector<std::uint8_t>& outPakBytes,
                              std::string* outError = nullptr);

    static bool buildToFile(std::vector<PakBuildInput> inputs,
                            const std::filesystem::path& outputPakPath,
                            std::string* outError = nullptr);

    // Packs every cooked entry recorded in `cookCacheRoot/cook_cache.manifest`
    // into `outputPakPath`.
    static bool buildFromCookCache(const std::filesystem::path& cookCacheRoot,
                                   const std::filesystem::path& outputPakPath,
                                   std::size_t* outPackedCount = nullptr,
                                   std::string* outError = nullptr);
};

class PakArchive
{
public:
    PakArchive() = default;
    ~PakArchive();

    PakArchive(const PakArchive&) = delete;
    PakArchive& operator=(const PakArchive&) = delete;
    PakArchive(PakArchive&&) = delete;
    PakArchive& operator=(PakArchive&&) = delete;

    bool openFromFile(const std::filesystem::path& pakPath, std::string* outError = nullptr);
    bool openFromMemory(std::span<const std::uint8_t> pakBytes, std::string* outError = nullptr);

    bool isOpen() const noexcept
    {
        return m_open;
    }

    const std::filesystem::path& filePath() const noexcept
    {
        return m_filePath;
    }

    std::size_t entryCount() const noexcept
    {
        return m_entries.size();
    }

    const std::map<AssetGuid, PakEntryInfo>& entries() const noexcept
    {
        return m_entries;
    }

    const PakEntryInfo* findEntry(const AssetGuid& guid) const;
    const PakEntryInfo* findByLogicalPath(std::string_view logicalPath) const;

    // Thread-safe concurrent read + SHA-256 verification of a single asset's cooked bytes.
    bool readEntryBytes(const AssetGuid& guid, std::vector<std::uint8_t>& outBytes,
                        std::string* outError = nullptr) const;

    bool readEntryBytesByPath(std::string_view logicalPath, std::vector<std::uint8_t>& outBytes,
                              std::string* outError = nullptr) const;

private:
    bool parseHeaderAndToc(std::span<const std::uint8_t> headerBytes, std::uint64_t totalFileSize,
                           std::span<const std::uint8_t> tocBytes, std::string* outError);

    bool m_open = false;
    bool m_inMemory = false;
    std::filesystem::path m_filePath;
    std::vector<std::uint8_t> m_memoryBacking;
    mutable std::mutex m_ioMutex;
    mutable std::ifstream m_fileStream;
#ifndef _WIN32
    int m_posixFd = -1;
#endif

    std::map<AssetGuid, PakEntryInfo> m_entries;
    std::unordered_map<std::string, AssetGuid> m_pathIndex;
};

} // namespace ge::assets
