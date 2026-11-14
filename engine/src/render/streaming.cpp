// engine/src/render/streaming.cpp
#include "render/streaming.h"

#include <algorithm>
#include <limits>
#include <utility>

namespace ge::render
{
namespace
{

std::size_t mipByteSize(const TextureStreamDesc& desc, std::uint32_t mip)
{
    if (mip >= desc.mipCount) {
        return 0;
    }
    if (desc.baseBytes > 0) {
        const std::size_t shifted = desc.baseBytes >> std::min<std::uint32_t>(mip * 2u, 30u);
        return std::max<std::size_t>(shifted, 1);
    }
    const std::size_t pixels =
        static_cast<std::size_t>(std::max(1u, desc.width >> std::min(mip, 30u))) *
        std::max(1u, desc.height >> std::min(mip, 30u));
    return std::max<std::size_t>(pixels * 4u, 1);
}

} // namespace

// ---------------------------------------------------------------------------
// TextureStreamer
// ---------------------------------------------------------------------------
TextureStreamer::TextureStreamer(StreamingConfig config) : m_config(std::move(config)) {}

void TextureStreamer::setBudget(std::size_t bytes)
{
    m_config.vramBudgetBytes = std::max<std::size_t>(bytes, 1);
    const double now = std::numeric_limits<double>::max();
    evictFor(0, now, {});
}

bool TextureStreamer::registerTexture(const TextureStreamDesc& desc)
{
    if (!desc.guid.valid() || desc.mipCount == 0) {
        return false;
    }
    Record record;
    record.desc = desc;
    record.desc.mipCount = std::max<std::uint32_t>(desc.mipCount, 1u);
    m_records[desc.guid] = std::move(record);
    return true;
}

void TextureStreamer::unregisterTexture(const assets::AssetGuid& guid)
{
    m_records.erase(guid);
}

std::size_t TextureStreamer::mipBytes(const TextureStreamDesc& desc, std::uint32_t mip)
{
    return mipByteSize(desc, mip);
}

std::size_t TextureStreamer::estimatedBytes(const assets::AssetGuid& guid, std::uint32_t mip) const
{
    const auto it = m_records.find(guid);
    return it != m_records.end() ? mipByteSize(it->second.desc, mip) : 0;
}

std::size_t TextureStreamer::totalReserved() const
{
    std::size_t total = 0;
    for (const auto& [guid, record] : m_records) {
        (void)guid;
        total += record.residentBytes;
    }
    return total;
}

void TextureStreamer::evictFor(std::size_t needed, double nowSeconds,
                               const assets::AssetGuid& requester)
{
    while (totalReserved() + needed > m_config.vramBudgetBytes) {
        const Record* victim = nullptr;
        assets::AssetGuid victimGuid{};
        for (const auto& [guid, record] : m_records) {
            if (record.residentBytes == 0 || record.pinned || guid == requester) {
                continue;
            }
            if (nowSeconds - record.lastUsed < m_config.graceSeconds) {
                continue;
            }
            if (victim == nullptr || record.lastUsed < victim->lastUsed) {
                victim = &record;
                victimGuid = guid;
            }
        }
        if (victim == nullptr) {
            return;
        }
        auto it = m_records.find(victimGuid);
        it->second.residentBytes = 0;
        it->second.residentMip = -1;
        ++m_evictions;
    }
}

void TextureStreamer::request(const assets::AssetGuid& guid, std::uint32_t desiredMip, int priority,
                              double nowSeconds)
{
    const auto it = m_records.find(guid);
    if (it == m_records.end()) {
        return;
    }
    Record& record = it->second;
    record.lastUsed = nowSeconds;
    record.priority = std::max(record.priority, priority);
    const std::uint32_t clamped = std::min(desiredMip, std::max(record.desc.mipCount - 1u, 0u));
    if (record.residentMip == static_cast<int>(clamped) && record.pendingMip < 0) {
        return;
    }
    record.pendingMip = static_cast<int>(clamped);
}

void TextureStreamer::touch(const assets::AssetGuid& guid, double nowSeconds)
{
    const auto it = m_records.find(guid);
    if (it != m_records.end()) {
        it->second.lastUsed = nowSeconds;
    }
}

std::vector<TextureUploadRequest> TextureStreamer::tick(double nowSeconds)
{
    std::vector<TextureUploadRequest> result;
    struct Candidate {
        assets::AssetGuid guid{};
        Record* record = nullptr;
    };
    std::vector<Candidate> candidates;
    for (auto& [guid, record] : m_records) {
        if (record.pendingMip >= 0) {
            candidates.push_back({guid, &record});
        }
    }
    std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
        if (a.record->priority != b.record->priority) {
            return a.record->priority > b.record->priority;
        }
        return a.record->lastUsed < b.record->lastUsed;
    });

    for (const Candidate& candidate : candidates) {
        if (result.size() >= m_config.maxUploadsPerFrame) {
            break;
        }
        Record& record = *candidate.record;
        const std::uint32_t mip = static_cast<std::uint32_t>(record.pendingMip);
        const std::size_t bytes = mipByteSize(record.desc, mip);
        if (bytes > m_config.vramBudgetBytes) {
            ++m_budgetRejections;
            record.pendingMip = -1;
            continue;
        }
        // Resident mips are replaced, not duplicated: subtract the old bytes
        // before checking the new footprint.
        const std::size_t oldBytes = record.residentBytes;
        record.residentBytes = 0;
        evictFor(bytes, nowSeconds, candidate.guid);
        if (totalReserved() + bytes > m_config.vramBudgetBytes) {
            record.residentBytes = oldBytes;
            ++m_budgetRejections;
            record.pendingMip = -1;
            continue;
        }
        record.residentBytes = bytes;
        record.residentMip = static_cast<int>(mip);
        record.pendingMip = -1;
        record.lastUsed = nowSeconds;
        ++m_uploads;
        result.push_back({candidate.guid, mip, bytes});
    }
    m_pendingUploads = result;
    return result;
}

void TextureStreamer::commit(const assets::AssetGuid& guid, std::uint32_t mip, std::size_t bytes)
{
    const auto it = m_records.find(guid);
    if (it == m_records.end()) {
        return;
    }
    Record& record = it->second;
    if (record.residentMip != static_cast<int>(mip)) {
        return;
    }
    record.residentBytes = std::max<std::size_t>(bytes, 1);
}

TextureStreamingStats TextureStreamer::stats() const
{
    TextureStreamingStats s;
    s.budgetBytes = m_config.vramBudgetBytes;
    s.uploads = m_uploads;
    s.evictions = m_evictions;
    s.budgetRejections = m_budgetRejections;
    for (const auto& [guid, record] : m_records) {
        (void)guid;
        s.bytesResident += record.residentBytes;
        if (record.residentBytes > 0) {
            ++s.residentTextures;
        }
        if (record.pendingMip >= 0) {
            ++s.pendingRequests;
        }
    }
    return s;
}

int TextureStreamer::residentMip(const assets::AssetGuid& guid) const
{
    const auto it = m_records.find(guid);
    return it != m_records.end() ? it->second.residentMip : -1;
}

// ---------------------------------------------------------------------------
// MeshLodStreamer
// ---------------------------------------------------------------------------
MeshLodStreamer::MeshLodStreamer(StreamingConfig config) : m_config(std::move(config)) {}

void MeshLodStreamer::setBudget(std::size_t bytes)
{
    m_config.vramBudgetBytes = std::max<std::size_t>(bytes, 1);
    evictFor(0, std::numeric_limits<double>::max(), {});
}

bool MeshLodStreamer::registerMesh(const MeshLodStreamDesc& desc)
{
    if (!desc.guid.valid() || desc.lodBytes.empty()) {
        return false;
    }
    Record record;
    record.desc = desc;
    record.resident.assign(desc.lodBytes.size(), false);
    m_records[desc.guid] = std::move(record);
    return true;
}

void MeshLodStreamer::unregisterMesh(const assets::AssetGuid& guid)
{
    m_records.erase(guid);
}

std::size_t MeshLodStreamer::bytesResident() const
{
    std::size_t total = 0;
    for (const auto& [guid, record] : m_records) {
        (void)guid;
        total += record.residentBytes;
    }
    return total;
}

void MeshLodStreamer::evictFor(std::size_t needed, double nowSeconds,
                               const assets::AssetGuid& requester)
{
    while (bytesResident() + needed > m_config.vramBudgetBytes) {
        Record* victim = nullptr;
        assets::AssetGuid victimGuid{};
        std::uint32_t victimLod = 0;
        for (auto& [guid, record] : m_records) {
            if (guid == requester || record.pinned) {
                continue;
            }
            if (nowSeconds - record.lastUsed < m_config.graceSeconds) {
                continue;
            }
            for (std::uint32_t lod = 0; lod < record.resident.size(); ++lod) {
                if (!record.resident[lod]) {
                    continue;
                }
                // Evict the highest LOD first: it is the most expensive and
                // the least necessary for a distant object.
                if (victim == nullptr || lod > victimLod ||
                    (lod == victimLod && record.lastUsed < victim->lastUsed)) {
                    victim = &record;
                    victimGuid = guid;
                    victimLod = lod;
                }
            }
        }
        if (victim == nullptr) {
            return;
        }
        auto it = m_records.find(victimGuid);
        it->second.resident[victimLod] = false;
        it->second.residentBytes = it->second.residentBytes > victim->desc.lodBytes[victimLod]
                                       ? it->second.residentBytes - victim->desc.lodBytes[victimLod]
                                       : 0;
        ++m_evictions;
    }
}

void MeshLodStreamer::request(const assets::AssetGuid& guid, std::uint32_t desiredLod, int priority,
                              double nowSeconds)
{
    const auto it = m_records.find(guid);
    if (it == m_records.end()) {
        return;
    }
    Record& record = it->second;
    record.lastUsed = nowSeconds;
    record.priority = std::max(record.priority, priority);
    const std::uint32_t lod =
        std::min(desiredLod, static_cast<std::uint32_t>(record.desc.lodBytes.size() - 1));
    // Keep every LOD below the desired one resident; request the missing ones.
    for (std::uint32_t i = 0; i <= lod; ++i) {
        if (!record.resident[i] &&
            std::find(record.pending.begin(), record.pending.end(), i) == record.pending.end()) {
            record.pending.push_back(i);
        }
    }
}

void MeshLodStreamer::touch(const assets::AssetGuid& guid, double nowSeconds)
{
    const auto it = m_records.find(guid);
    if (it != m_records.end()) {
        it->second.lastUsed = nowSeconds;
    }
}

std::vector<MeshLodUploadRequest> MeshLodStreamer::tick(double nowSeconds)
{
    std::vector<MeshLodUploadRequest> result;
    struct Candidate {
        assets::AssetGuid guid{};
        Record* record = nullptr;
    };
    std::vector<Candidate> candidates;
    for (auto& [guid, record] : m_records) {
        if (!record.pending.empty()) {
            candidates.push_back({guid, &record});
        }
    }
    std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
        if (a.record->priority != b.record->priority) {
            return a.record->priority > b.record->priority;
        }
        return a.record->lastUsed < b.record->lastUsed;
    });

    for (const Candidate& candidate : candidates) {
        if (result.size() >= m_config.maxUploadsPerFrame) {
            break;
        }
        Record& record = *candidate.record;
        std::sort(record.pending.begin(), record.pending.end());
        // A single mesh can request several LODs in one frame (LOD0..LOD2 when
        // it first becomes visible). Consume them until the frame or the
        // budget says stop, rather than one per mesh per frame.
        while (!record.pending.empty() && result.size() < m_config.maxUploadsPerFrame) {
            const std::uint32_t lod = record.pending.front();
            record.pending.erase(record.pending.begin());
            const std::size_t bytes = record.desc.lodBytes[lod];
            if (bytes > m_config.vramBudgetBytes) {
                continue;
            }
            evictFor(bytes, nowSeconds, candidate.guid);
            if (bytesResident() + bytes > m_config.vramBudgetBytes) {
                break;
            }
            record.resident[lod] = true;
            record.residentBytes += bytes;
            record.lastUsed = nowSeconds;
            ++m_uploads;
            result.push_back({candidate.guid, lod, bytes});
        }
    }
    return result;
}

void MeshLodStreamer::commit(const assets::AssetGuid& guid, std::uint32_t /*lod*/,
                             std::size_t /*bytes*/)
{
    // Residency was reserved when the request was issued; the caller's exact
    // byte count is advisory for now.
    (void)guid;
}

int MeshLodStreamer::residentLod(const assets::AssetGuid& guid) const
{
    const auto it = m_records.find(guid);
    if (it == m_records.end()) {
        return -1;
    }
    for (std::size_t i = it->second.resident.size(); i > 0; --i) {
        if (it->second.resident[i - 1]) {
            return static_cast<int>(i - 1);
        }
    }
    return -1;
}

MeshLodStreamingStats MeshLodStreamer::stats() const
{
    MeshLodStreamingStats s;
    s.bytesResident = bytesResident();
    s.uploads = m_uploads;
    s.evictions = m_evictions;
    for (const auto& [guid, record] : m_records) {
        (void)guid;
        if (record.residentBytes > 0) {
            ++s.residentMeshes;
        }
    }
    return s;
}

} // namespace ge::render
