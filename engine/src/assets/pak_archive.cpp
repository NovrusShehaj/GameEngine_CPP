// engine/src/assets/pak_archive.cpp
#include "assets/pak_archive.h"

#include "assets/cooked_formats.h"

#include <algorithm>
#include <cstring>
#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#endif

namespace ge::assets
{

namespace
{

constexpr std::uint32_t kMaxPakEntries = 524288;
constexpr std::uint32_t kMaxLogicalPathLen = 4096;
constexpr std::uint64_t kMaxSingleAssetBytes = 512ull * 1024ull * 1024ull;

void writeU32LE(std::vector<std::uint8_t>& dst, std::uint32_t v)
{
    dst.push_back(static_cast<std::uint8_t>(v & 0xFFu));
    dst.push_back(static_cast<std::uint8_t>((v >> 8u) & 0xFFu));
    dst.push_back(static_cast<std::uint8_t>((v >> 16u) & 0xFFu));
    dst.push_back(static_cast<std::uint8_t>((v >> 24u) & 0xFFu));
}

void writeU64LE(std::vector<std::uint8_t>& dst, std::uint64_t v)
{
    for (unsigned int s = 0; s < 64u; s += 8u) {
        dst.push_back(static_cast<std::uint8_t>((v >> s) & 0xFFu));
    }
}

bool readU32LE(std::span<const std::uint8_t> src, std::size_t& off, std::uint32_t& out) noexcept
{
    if (off + 4u > src.size()) {
        return false;
    }
    out = static_cast<std::uint32_t>(src[off]) | (static_cast<std::uint32_t>(src[off + 1u]) << 8u) |
          (static_cast<std::uint32_t>(src[off + 2u]) << 16u) |
          (static_cast<std::uint32_t>(src[off + 3u]) << 24u);
    off += 4u;
    return true;
}

bool readU64LE(std::span<const std::uint8_t> src, std::size_t& off, std::uint64_t& out) noexcept
{
    if (off + 8u > src.size()) {
        return false;
    }
    std::uint64_t v = 0;
    for (unsigned int i = 0; i < 8u; ++i) {
        v |= static_cast<std::uint64_t>(src[off + i]) << (i * 8u);
    }
    off += 8u;
    out = v;
    return true;
}

std::size_t alignUp(std::size_t val, std::size_t alignment) noexcept
{
    return (val + alignment - 1u) & ~(alignment - 1u);
}

} // namespace

PakArchive::~PakArchive()
{
#ifndef _WIN32
    if (m_posixFd >= 0) {
        ::close(m_posixFd);
        m_posixFd = -1;
    }
#endif
}

bool PakArchiveWriter::buildToMemory(std::vector<PakBuildInput> inputs,
                                     std::vector<std::uint8_t>& outPakBytes, std::string* outError)
{
    outPakBytes.clear();

    // Sort deterministically by AssetGuid and reject invalid/duplicate GUIDs
    std::sort(inputs.begin(), inputs.end(),
              [](const PakBuildInput& a, const PakBuildInput& b) { return a.guid < b.guid; });

    for (std::size_t i = 0; i < inputs.size(); ++i) {
        if (!inputs[i].guid.valid()) {
            if (outError != nullptr) {
                *outError = "PakArchiveWriter: cannot pack entry with nil AssetGuid";
            }
            return false;
        }
        if (i > 0 && inputs[i].guid == inputs[i - 1u].guid) {
            if (outError != nullptr) {
                *outError = "PakArchiveWriter: duplicate AssetGuid " + inputs[i].guid.toString();
            }
            return false;
        }
        if (inputs[i].cookedBytes.empty()) {
            if (outError != nullptr) {
                *outError = "PakArchiveWriter: empty cooked payload for " + inputs[i].logicalPath;
            }
            return false;
        }
    }

    // Reserve 64-byte header at offset 0
    outPakBytes.resize(kPakHeaderSize, 0u);

    std::vector<PakEntryInfo> tocEntries;
    tocEntries.reserve(inputs.size());

    for (const PakBuildInput& item : inputs) {
        const std::size_t alignedOff = alignUp(outPakBytes.size(), kPakPayloadAlignment);
        if (alignedOff > outPakBytes.size()) {
            outPakBytes.resize(alignedOff, 0u);
        }

        PakEntryInfo info{};
        info.guid = item.guid;
        info.assetType = item.assetType;
        info.schemaVersion = item.schemaVersion;
        info.dataOffset = static_cast<std::uint64_t>(outPakBytes.size());
        info.dataByteSize = static_cast<std::uint64_t>(item.cookedBytes.size());
        info.sha256 = Sha256Hasher::hashBytes(item.cookedBytes);
        info.logicalPath = AssetDatabase::normalizeLogicalPath(item.logicalPath);

        outPakBytes.insert(outPakBytes.end(), item.cookedBytes.begin(), item.cookedBytes.end());
        tocEntries.push_back(std::move(info));
    }

    const std::size_t alignedTocOff = alignUp(outPakBytes.size(), 8u);
    if (alignedTocOff > outPakBytes.size()) {
        outPakBytes.resize(alignedTocOff, 0u);
    }

    std::vector<std::uint8_t> tocBytes;
    tocBytes.reserve(tocEntries.size() * 96u);
    for (const PakEntryInfo& e : tocEntries) {
        writeU64LE(tocBytes, e.guid.hi);
        writeU64LE(tocBytes, e.guid.lo);
        tocBytes.push_back(static_cast<std::uint8_t>(e.assetType));
        tocBytes.push_back(0u);
        tocBytes.push_back(0u);
        tocBytes.push_back(0u);
        writeU32LE(tocBytes, e.schemaVersion);
        writeU64LE(tocBytes, e.dataOffset);
        writeU64LE(tocBytes, e.dataByteSize);
        tocBytes.insert(tocBytes.end(), e.sha256.bytes.begin(), e.sha256.bytes.end());
        writeU32LE(tocBytes, static_cast<std::uint32_t>(e.logicalPath.size()));
        tocBytes.insert(tocBytes.end(), e.logicalPath.begin(), e.logicalPath.end());
    }

    const std::uint64_t tocOffset = static_cast<std::uint64_t>(outPakBytes.size());
    const std::uint64_t tocByteSize = static_cast<std::uint64_t>(tocBytes.size());
    const Sha256Digest tocSha = Sha256Hasher::hashBytes(tocBytes);

    outPakBytes.insert(outPakBytes.end(), tocBytes.begin(), tocBytes.end());

    // Fill 64-byte header in place
    std::vector<std::uint8_t> hdr;
    hdr.reserve(kPakHeaderSize);
    writeU32LE(hdr, kPakMagic);                                      // 0..3
    writeU32LE(hdr, kPakFormatVersion);                              // 4..7
    writeU32LE(hdr, static_cast<std::uint32_t>(inputs.size()));      // 8..11
    writeU32LE(hdr, 0u);                                             // 12..15 (flags)
    writeU64LE(hdr, tocOffset);                                      // 16..23
    writeU64LE(hdr, tocByteSize);                                    // 24..31
    hdr.insert(hdr.end(), tocSha.bytes.begin(), tocSha.bytes.end()); // 32..63
    std::memcpy(outPakBytes.data(), hdr.data(), kPakHeaderSize);

    return true;
}

bool PakArchiveWriter::buildToFile(std::vector<PakBuildInput> inputs,
                                   const std::filesystem::path& outputPakPath,
                                   std::string* outError)
{
    std::vector<std::uint8_t> pakBytes;
    if (!buildToMemory(std::move(inputs), pakBytes, outError)) {
        return false;
    }

    std::error_code ec;
    if (outputPakPath.has_parent_path()) {
        std::filesystem::create_directories(outputPakPath.parent_path(), ec);
    }
    std::ofstream out(outputPakPath, std::ios::binary | std::ios::trunc);
    if (!out) {
        if (outError != nullptr) {
            *outError = "PakArchiveWriter: cannot open output file: " + outputPakPath.string();
        }
        return false;
    }
    out.write(reinterpret_cast<const char*>(pakBytes.data()),
              static_cast<std::streamsize>(pakBytes.size()));
    if (!out) {
        if (outError != nullptr) {
            *outError = "PakArchiveWriter: I/O write error on: " + outputPakPath.string();
        }
        return false;
    }
    return true;
}

bool PakArchiveWriter::buildFromCookCache(const std::filesystem::path& cookCacheRoot,
                                          const std::filesystem::path& outputPakPath,
                                          std::size_t* outPackedCount, std::string* outError)
{
    CookCache cache(cookCacheRoot);
    if (!cache.loadManifest(outError)) {
        return false;
    }

    std::vector<PakBuildInput> inputs;
    inputs.reserve(cache.entries().size());
    for (const auto& [guid, entry] : cache.entries()) {
        const std::filesystem::path cookedPath = cookCacheRoot / entry.cookedRelativePath;
        std::ifstream in(cookedPath, std::ios::binary | std::ios::ate);
        if (!in) {
            if (outError != nullptr) {
                *outError =
                    "PakArchiveWriter: missing cooked file in cache: " + cookedPath.string();
            }
            return false;
        }
        const std::streamoff sz = in.tellg();
        if (sz <= 0) {
            if (outError != nullptr) {
                *outError = "PakArchiveWriter: empty cooked file: " + cookedPath.string();
            }
            return false;
        }
        in.seekg(0, std::ios::beg);
        PakBuildInput item{};
        item.guid = guid;
        item.assetType = entry.assetType;
        item.schemaVersion = entry.schemaVersion;
        item.logicalPath = entry.logicalPath;
        item.cookedBytes.resize(static_cast<std::size_t>(sz));
        in.read(reinterpret_cast<char*>(item.cookedBytes.data()), sz);
        if (!in) {
            if (outError != nullptr) {
                *outError = "PakArchiveWriter: short read on: " + cookedPath.string();
            }
            return false;
        }

        // Verify GECK envelope integrity before packing
        CookedBinaryHeader hdr{};
        std::span<const std::uint8_t> payload{};
        if (!unpackCookedBinaryEnvelope(item.cookedBytes, hdr, payload, outError)) {
            return false;
        }

        inputs.push_back(std::move(item));
    }

    if (outPackedCount != nullptr) {
        *outPackedCount = inputs.size();
    }
    return buildToFile(std::move(inputs), outputPakPath, outError);
}

bool PakArchive::parseHeaderAndToc(std::span<const std::uint8_t> headerBytes,
                                   std::uint64_t totalFileSize,
                                   std::span<const std::uint8_t> tocBytes, std::string* outError)
{
    if (headerBytes.size() < kPakHeaderSize) {
        if (outError != nullptr) {
            *outError = "PakArchive: truncated header";
        }
        return false;
    }

    std::size_t off = 0;
    std::uint32_t magic = 0;
    std::uint32_t version = 0;
    std::uint32_t entryCount = 0;
    std::uint32_t flags = 0;
    std::uint64_t tocOffset = 0;
    std::uint64_t tocByteSize = 0;
    if (!readU32LE(headerBytes, off, magic) || !readU32LE(headerBytes, off, version) ||
        !readU32LE(headerBytes, off, entryCount) || !readU32LE(headerBytes, off, flags) ||
        !readU64LE(headerBytes, off, tocOffset) || !readU64LE(headerBytes, off, tocByteSize)) {
        return false;
    }
    (void)flags;

    if (magic != kPakMagic) {
        if (outError != nullptr) {
            *outError = "PakArchive: invalid magic (expected 'GPAK')";
        }
        return false;
    }
    if (version != kPakFormatVersion) {
        if (outError != nullptr) {
            *outError = "PakArchive: unsupported format version " + std::to_string(version);
        }
        return false;
    }
    if (entryCount > kMaxPakEntries) {
        if (outError != nullptr) {
            *outError = "PakArchive: entryCount exceeds limit";
        }
        return false;
    }
    if (tocOffset < kPakHeaderSize || tocOffset > totalFileSize ||
        tocByteSize > (totalFileSize - tocOffset) || tocBytes.size() != tocByteSize) {
        if (outError != nullptr) {
            *outError = "PakArchive: out-of-bounds TOC offset/size";
        }
        return false;
    }

    Sha256Digest expectedTocSha{};
    std::memcpy(expectedTocSha.bytes.data(), headerBytes.data() + 32u, 32u);
    const Sha256Digest actualTocSha = Sha256Hasher::hashBytes(tocBytes);
    if (actualTocSha != expectedTocSha) {
        if (outError != nullptr) {
            *outError = "PakArchive: TOC SHA-256 integrity check failed";
        }
        return false;
    }

    std::map<AssetGuid, PakEntryInfo> parsedEntries;
    std::unordered_map<std::string, AssetGuid> parsedPaths;
    std::size_t tocCursor = 0;

    for (std::uint32_t i = 0; i < entryCount; ++i) {
        if (tocCursor + 76u > tocBytes.size()) {
            if (outError != nullptr) {
                *outError = "PakArchive: truncated TOC entry";
            }
            return false;
        }
        PakEntryInfo info{};
        if (!readU64LE(tocBytes, tocCursor, info.guid.hi) ||
            !readU64LE(tocBytes, tocCursor, info.guid.lo)) {
            return false;
        }
        const std::uint8_t rawType = tocBytes[tocCursor];
        tocCursor += 4u; // type + 3 reserved bytes

        if (rawType < static_cast<std::uint8_t>(AssetType::Mesh) ||
            rawType > static_cast<std::uint8_t>(AssetType::Scene) || !info.guid.valid()) {
            if (outError != nullptr) {
                *outError = "PakArchive: invalid entry GUID or AssetType in TOC";
            }
            return false;
        }
        info.assetType = static_cast<AssetType>(rawType);

        if (!readU32LE(tocBytes, tocCursor, info.schemaVersion) ||
            !readU64LE(tocBytes, tocCursor, info.dataOffset) ||
            !readU64LE(tocBytes, tocCursor, info.dataByteSize)) {
            return false;
        }
        if (info.dataOffset < kPakHeaderSize || info.dataByteSize == 0 ||
            info.dataByteSize > kMaxSingleAssetBytes || info.dataOffset > tocOffset ||
            info.dataByteSize > (tocOffset - info.dataOffset)) {
            if (outError != nullptr) {
                *outError = "PakArchive: entry payload range out of bounds";
            }
            return false;
        }

        std::memcpy(info.sha256.bytes.data(), tocBytes.data() + tocCursor, 32u);
        tocCursor += 32u;

        std::uint32_t pathLen = 0;
        if (!readU32LE(tocBytes, tocCursor, pathLen) || pathLen > kMaxLogicalPathLen ||
            tocCursor + pathLen > tocBytes.size()) {
            if (outError != nullptr) {
                *outError = "PakArchive: invalid logicalPath length in TOC";
            }
            return false;
        }
        info.logicalPath.assign(reinterpret_cast<const char*>(tocBytes.data() + tocCursor),
                                pathLen);
        tocCursor += pathLen;
        info.logicalPath = AssetDatabase::normalizeLogicalPath(info.logicalPath);

        if (parsedEntries.find(info.guid) != parsedEntries.end()) {
            if (outError != nullptr) {
                *outError = "PakArchive: duplicate GUID in TOC";
            }
            return false;
        }
        if (!info.logicalPath.empty()) {
            parsedPaths[info.logicalPath] = info.guid;
        }
        parsedEntries.emplace(info.guid, std::move(info));
    }

    if (tocCursor != tocBytes.size()) {
        if (outError != nullptr) {
            *outError = "PakArchive: trailing unparsed bytes in TOC";
        }
        return false;
    }

    m_entries = std::move(parsedEntries);
    m_pathIndex = std::move(parsedPaths);
    return true;
}

bool PakArchive::openFromMemory(std::span<const std::uint8_t> pakBytes, std::string* outError)
{
    std::lock_guard<std::mutex> lock(m_ioMutex);
    m_open = false;
    m_entries.clear();
    m_pathIndex.clear();
    m_filePath.clear();
    if (m_fileStream.is_open()) {
        m_fileStream.close();
    }
#ifndef _WIN32
    if (m_posixFd >= 0) {
        ::close(m_posixFd);
        m_posixFd = -1;
    }
#endif

    if (pakBytes.size() < kPakHeaderSize) {
        if (outError != nullptr) {
            *outError = "PakArchive: buffer smaller than 64-byte header";
        }
        return false;
    }

    std::size_t off = 16u;
    std::uint64_t tocOffset = 0;
    std::uint64_t tocByteSize = 0;
    readU64LE(pakBytes, off, tocOffset);
    readU64LE(pakBytes, off, tocByteSize);
    if (tocOffset > pakBytes.size() || tocByteSize > (pakBytes.size() - tocOffset)) {
        if (outError != nullptr) {
            *outError = "PakArchive: TOC range exceeds memory buffer";
        }
        return false;
    }

    const auto tocSpan = pakBytes.subspan(static_cast<std::size_t>(tocOffset),
                                          static_cast<std::size_t>(tocByteSize));
    if (!parseHeaderAndToc(pakBytes.subspan(0, kPakHeaderSize), pakBytes.size(), tocSpan,
                           outError)) {
        return false;
    }

    m_memoryBacking.assign(pakBytes.begin(), pakBytes.end());
    m_inMemory = true;
    m_open = true;
    return true;
}

bool PakArchive::openFromFile(const std::filesystem::path& pakPath, std::string* outError)
{
    std::lock_guard<std::mutex> lock(m_ioMutex);
    m_open = false;
    m_inMemory = false;
    m_memoryBacking.clear();
    m_entries.clear();
    m_pathIndex.clear();
    if (m_fileStream.is_open()) {
        m_fileStream.close();
    }
#ifndef _WIN32
    if (m_posixFd >= 0) {
        ::close(m_posixFd);
        m_posixFd = -1;
    }
#endif

    m_fileStream.open(pakPath, std::ios::binary | std::ios::ate);
    if (!m_fileStream) {
        if (outError != nullptr) {
            *outError = "PakArchive: cannot open file: " + pakPath.string();
        }
        return false;
    }

    const std::streamoff fileSz = m_fileStream.tellg();
    if (fileSz < static_cast<std::streamoff>(kPakHeaderSize)) {
        if (outError != nullptr) {
            *outError = "PakArchive: file smaller than 64-byte header: " + pakPath.string();
        }
        return false;
    }
    const auto totalSize = static_cast<std::uint64_t>(fileSz);

    std::array<std::uint8_t, kPakHeaderSize> hdr{};
    m_fileStream.seekg(0, std::ios::beg);
    m_fileStream.read(reinterpret_cast<char*>(hdr.data()), kPakHeaderSize);
    if (!m_fileStream) {
        if (outError != nullptr) {
            *outError = "PakArchive: failed to read header";
        }
        return false;
    }

    std::size_t off = 16u;
    std::uint64_t tocOffset = 0;
    std::uint64_t tocByteSize = 0;
    readU64LE(hdr, off, tocOffset);
    readU64LE(hdr, off, tocByteSize);
    if (tocOffset > totalSize || tocByteSize > (totalSize - tocOffset) ||
        tocByteSize > 256ull * 1024ull * 1024ull) {
        if (outError != nullptr) {
            *outError = "PakArchive: invalid TOC offset/size in file header";
        }
        return false;
    }

    std::vector<std::uint8_t> tocBytes(static_cast<std::size_t>(tocByteSize));
    if (tocByteSize > 0) {
        m_fileStream.seekg(static_cast<std::streamoff>(tocOffset), std::ios::beg);
        m_fileStream.read(reinterpret_cast<char*>(tocBytes.data()),
                          static_cast<std::streamsize>(tocByteSize));
        if (!m_fileStream) {
            if (outError != nullptr) {
                *outError = "PakArchive: failed to read TOC bytes";
            }
            return false;
        }
    }

    if (!parseHeaderAndToc(hdr, totalSize, tocBytes, outError)) {
        return false;
    }

    m_filePath = pakPath;
#ifndef _WIN32
    m_posixFd = ::open(pakPath.c_str(), O_RDONLY);
#endif
    m_open = true;
    return true;
}

const PakEntryInfo* PakArchive::findEntry(const AssetGuid& guid) const
{
    const auto it = m_entries.find(guid);
    return it != m_entries.end() ? &it->second : nullptr;
}

const PakEntryInfo* PakArchive::findByLogicalPath(std::string_view logicalPath) const
{
    const std::string norm = AssetDatabase::normalizeLogicalPath(logicalPath);
    const auto it = m_pathIndex.find(norm);
    if (it == m_pathIndex.end()) {
        return nullptr;
    }
    return findEntry(it->second);
}

bool PakArchive::readEntryBytes(const AssetGuid& guid, std::vector<std::uint8_t>& outBytes,
                                std::string* outError) const
{
    const PakEntryInfo* info = findEntry(guid);
    if (info == nullptr) {
        if (outError != nullptr) {
            *outError = "PakArchive: GUID not found in archive: " + guid.toString();
        }
        return false;
    }

    outBytes.resize(static_cast<std::size_t>(info->dataByteSize));
    if (m_inMemory) {
        const auto start = static_cast<std::size_t>(info->dataOffset);
        const auto len = static_cast<std::size_t>(info->dataByteSize);
        if (start + len > m_memoryBacking.size()) {
            if (outError != nullptr) {
                *outError = "PakArchive: corrupted in-memory entry bounds";
            }
            return false;
        }
        std::memcpy(outBytes.data(), m_memoryBacking.data() + start, len);
#ifndef _WIN32
    } else if (m_posixFd >= 0) {
        // Lock-free parallel positional reads across all JobSystem worker threads!
        std::size_t totalRead = 0;
        const auto targetLen = static_cast<std::size_t>(info->dataByteSize);
        while (totalRead < targetLen) {
            const ssize_t got = ::pread(
                m_posixFd, outBytes.data() + totalRead, targetLen - totalRead,
                static_cast<off_t>(info->dataOffset + static_cast<std::uint64_t>(totalRead)));
            if (got <= 0) {
                if (outError != nullptr) {
                    *outError = "PakArchive: pread error reading entry " + info->logicalPath;
                }
                return false;
            }
            totalRead += static_cast<std::size_t>(got);
        }
#endif
    } else {
        std::lock_guard<std::mutex> lock(m_ioMutex);
        if (!m_open || !m_fileStream.is_open()) {
            if (outError != nullptr) {
                *outError = "PakArchive: archive is not open";
            }
            return false;
        }
        m_fileStream.clear();
        m_fileStream.seekg(static_cast<std::streamoff>(info->dataOffset), std::ios::beg);
        m_fileStream.read(reinterpret_cast<char*>(outBytes.data()),
                          static_cast<std::streamsize>(info->dataByteSize));
        if (!m_fileStream) {
            if (outError != nullptr) {
                *outError = "PakArchive: I/O error reading entry " + info->logicalPath;
            }
            return false;
        }
    }

    const Sha256Digest actual = Sha256Hasher::hashBytes(outBytes);
    if (actual != info->sha256) {
        outBytes.clear();
        if (outError != nullptr) {
            *outError = "PakArchive: SHA-256 mismatch on entry " + info->logicalPath;
        }
        return false;
    }
    return true;
}

bool PakArchive::readEntryBytesByPath(std::string_view logicalPath,
                                      std::vector<std::uint8_t>& outBytes,
                                      std::string* outError) const
{
    const PakEntryInfo* info = findByLogicalPath(logicalPath);
    if (info == nullptr) {
        if (outError != nullptr) {
            *outError = "PakArchive: path not found in archive: " + std::string(logicalPath);
        }
        return false;
    }
    return readEntryBytes(info->guid, outBytes, outError);
}

} // namespace ge::assets
