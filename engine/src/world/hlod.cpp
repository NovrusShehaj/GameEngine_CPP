// engine/src/world/hlod.cpp
#include "world/hlod.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <unordered_map>
#include <utility>

namespace ge::world
{
namespace
{

constexpr std::uint32_t kHlodMagic = 0x4C484547u; // "GEHL"
constexpr std::uint32_t kHlodVersion = 1;

struct QuantKey {
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::int32_t z = 0;

    bool operator==(const QuantKey&) const noexcept = default;
};

struct QuantKeyHash {
    std::size_t operator()(const QuantKey& k) const noexcept
    {
        std::size_t h = static_cast<std::size_t>(static_cast<std::uint32_t>(k.x)) * 73856093u;
        h ^= static_cast<std::size_t>(static_cast<std::uint32_t>(k.y)) * 19349663u;
        h ^= static_cast<std::size_t>(static_cast<std::uint32_t>(k.z)) * 83492791u;
        return h;
    }
};

struct Accum {
    glm::vec3 position{0.0f};
    glm::vec3 normal{0.0f};
    glm::vec2 uv{0.0f};
    glm::vec4 color{0.0f};
    std::uint32_t count = 0;
};

template <typename T>
void writePod(std::vector<std::uint8_t>& out, const T& value)
{
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(&value);
    out.insert(out.end(), bytes, bytes + sizeof(T));
}


class Reader
{
public:
    Reader(std::span<const std::uint8_t> bytes) : m_bytes(bytes) {}

    template <typename T>
    bool read(T& out)
    {
        if (m_offset + sizeof(T) > m_bytes.size()) {
            return false;
        }
        std::memcpy(&out, m_bytes.data() + m_offset, sizeof(T));
        m_offset += sizeof(T);
        return true;
    }

    bool readString(std::string& out)
    {
        std::uint64_t length = 0;
        if (!read(length) || length > (1u << 20u) || m_offset + length > m_bytes.size()) {
            return false;
        }
        out.assign(reinterpret_cast<const char*>(m_bytes.data() + m_offset),
                   static_cast<std::size_t>(length));
        m_offset += static_cast<std::size_t>(length);
        return true;
    }

    bool skip(std::size_t bytes)
    {
        if (m_offset + bytes > m_bytes.size()) {
            return false;
        }
        m_offset += bytes;
        return true;
    }

    template <typename T>
    bool readVector(std::vector<T>& out)
    {
        if (out.empty()) {
            return true;
        }
        const std::size_t bytes = out.size() * sizeof(T);
        if (m_offset + bytes > m_bytes.size()) {
            return false;
        }
        std::memcpy(out.data(), m_bytes.data() + m_offset, bytes);
        m_offset += bytes;
        return true;
    }

    std::size_t remaining() const
    {
        return m_bytes.size() - m_offset;
    }

private:
    std::span<const std::uint8_t> m_bytes;
    std::size_t m_offset = 0;
};

void writeCluster(std::vector<std::uint8_t>& out, const HlodCluster& cluster)
{
    writePod(out, cluster.origin.x);
    writePod(out, cluster.origin.z);
    writePod(out, cluster.localBoundsMin);
    writePod(out, cluster.localBoundsMax);
    writePod(out, cluster.sourceVertexCount);
    writePod(out, cluster.sourceTriangleCount);
    writePod(out, cluster.config.levelCount);
    writePod(out, cluster.config.mergeCellSize);
    writePod(out, cluster.config.targetTriangles);
    writePod(out, cluster.config.impostorResolution);
    writePod(out, cluster.config.impostorDirections);
    writePod(out, cluster.config.proxyDistanceMeters);
    writePod(out, cluster.config.impostorDistanceMeters);
    writePod(out, cluster.config.cullDistanceMeters);
    writePod(out, cluster.config.cellSizeMeters);

    writePod(out, static_cast<std::uint32_t>(cluster.levels.size()));
    for (const HlodLevel& level : cluster.levels) {
        writePod(out, level.maxDistanceMeters);
        writePod(out, level.sourceTriangleCount);
        writePod(out, static_cast<std::uint32_t>(level.vertices.size()));
        for (const HlodVertex& vertex : level.vertices) {
            writePod(out, vertex.position);
            writePod(out, vertex.normal);
            writePod(out, vertex.uv);
            writePod(out, vertex.color);
        }
        writePod(out, static_cast<std::uint32_t>(level.indices.size()));
        if (!level.indices.empty()) {
            out.insert(out.end(),
                       reinterpret_cast<const std::uint8_t*>(level.indices.data()),
                       reinterpret_cast<const std::uint8_t*>(level.indices.data() +
                                                             level.indices.size()));
        }
    }

    writePod(out, static_cast<std::uint32_t>(cluster.impostors.size()));
    for (const HlodImpostor& impostor : cluster.impostors) {
        writePod(out, impostor.directionIndex);
        writePod(out, impostor.widthMeters);
        writePod(out, impostor.heightMeters);
        writePod(out, impostor.centerY);
        writePod(out, impostor.right);
        writePod(out, impostor.up);
        writePod(out, impostor.resolution);
        writePod(out, static_cast<std::uint64_t>(impostor.rgba.size()));
        out.insert(out.end(), impostor.rgba.begin(), impostor.rgba.end());
    }
}

bool readCluster(Reader& reader, HlodCluster& cluster)
{
    if (!reader.read(cluster.origin.x) || !reader.read(cluster.origin.z) ||
        !reader.read(cluster.localBoundsMin) || !reader.read(cluster.localBoundsMax) ||
        !reader.read(cluster.sourceVertexCount) || !reader.read(cluster.sourceTriangleCount) ||
        !reader.read(cluster.config.levelCount) || !reader.read(cluster.config.mergeCellSize) ||
        !reader.read(cluster.config.targetTriangles) ||
        !reader.read(cluster.config.impostorResolution) ||
        !reader.read(cluster.config.impostorDirections) ||
        !reader.read(cluster.config.proxyDistanceMeters) ||
        !reader.read(cluster.config.impostorDistanceMeters) ||
        !reader.read(cluster.config.cullDistanceMeters) ||
        !reader.read(cluster.config.cellSizeMeters)) {
        return false;
    }
    std::uint32_t levelCount = 0;
    if (!reader.read(levelCount) || levelCount > 64) {
        return false;
    }
    cluster.levels.resize(levelCount);
    for (HlodLevel& level : cluster.levels) {
        std::uint32_t vertexCount = 0;
        std::uint32_t indexCount = 0;
        if (!reader.read(level.maxDistanceMeters) || !reader.read(level.sourceTriangleCount) ||
            !reader.read(vertexCount) || vertexCount > (1u << 20u)) {
            return false;
        }
        level.vertices.resize(vertexCount);
        for (HlodVertex& vertex : level.vertices) {
            if (!reader.read(vertex.position) || !reader.read(vertex.normal) ||
                !reader.read(vertex.uv) || !reader.read(vertex.color)) {
                return false;
            }
        }
        if (!reader.read(indexCount) || indexCount > (1u << 22u)) {
            return false;
        }
        level.indices.resize(indexCount);
        if (indexCount > 0 &&
            !reader.readVector(level.indices)) {
            return false;
        }
    }

    std::uint32_t impostorCount = 0;
    if (!reader.read(impostorCount) || impostorCount > 64) {
        return false;
    }
    cluster.impostors.resize(impostorCount);
    for (HlodImpostor& impostor : cluster.impostors) {
        std::uint64_t rgbaSize = 0;
        if (!reader.read(impostor.directionIndex) || !reader.read(impostor.widthMeters) ||
            !reader.read(impostor.heightMeters) || !reader.read(impostor.centerY) ||
            !reader.read(impostor.right) || !reader.read(impostor.up) ||
            !reader.read(impostor.resolution) || !reader.read(rgbaSize) ||
            rgbaSize > (1u << 25u)) {
            return false;
        }
        impostor.rgba.resize(static_cast<std::size_t>(rgbaSize));
        if (rgbaSize > 0 && !reader.readVector(impostor.rgba)) {
            return false;
        }
    }
    return true;
}

HlodLevel coarsenLevel(const HlodLevel& input, float cellSize)
{
    HlodLevel output;
    output.maxDistanceMeters = input.maxDistanceMeters;
    output.sourceTriangleCount = input.sourceTriangleCount;
    if (input.vertices.empty()) {
        return output;
    }
    if (!(cellSize > 1.0e-5f)) {
        cellSize = 1.0e-5f;
    }

    std::unordered_map<QuantKey, std::uint32_t, QuantKeyHash> map;
    std::vector<Accum> accum;
    std::vector<std::uint32_t> remap(input.vertices.size());
    for (std::size_t i = 0; i < input.vertices.size(); ++i) {
        const HlodVertex& v = input.vertices[i];
        const QuantKey key{static_cast<std::int32_t>(std::floor(v.position.x / cellSize)),
                           static_cast<std::int32_t>(std::floor(v.position.y / cellSize)),
                           static_cast<std::int32_t>(std::floor(v.position.z / cellSize))};
        const auto [it, inserted] = map.emplace(key, static_cast<std::uint32_t>(accum.size()));
        if (inserted) {
            accum.push_back({});
        }
        const std::uint32_t index = it->second;
        remap[i] = index;
        Accum& a = accum[index];
        a.position += v.position;
        a.normal += v.normal;
        a.uv += v.uv;
        a.color += v.color;
        ++a.count;
    }

    output.vertices.resize(accum.size());
    for (std::size_t i = 0; i < accum.size(); ++i) {
        const Accum& a = accum[i];
        const float inv = a.count > 0 ? 1.0f / static_cast<float>(a.count) : 0.0f;
        HlodVertex v;
        v.position = a.position * inv;
        v.normal = glm::length(a.normal) > 1.0e-6f ? glm::normalize(a.normal) : glm::vec3(0.0f, 1.0f, 0.0f);
        v.uv = a.uv * inv;
        v.color = a.color * inv;
        output.vertices[i] = v;
    }

    output.indices.reserve(input.indices.size());
    for (std::size_t i = 0; i + 2 < input.indices.size(); i += 3) {
        const std::uint32_t a = remap[input.indices[i]];
        const std::uint32_t b = remap[input.indices[i + 1]];
        const std::uint32_t c = remap[input.indices[i + 2]];
        if (a == b || b == c || a == c) {
            continue;
        }
        output.indices.push_back(a);
        output.indices.push_back(b);
        output.indices.push_back(c);
    }
    return output;
}

void buildImpostors(HlodCluster& cluster, const HlodConfig& config)
{
    const std::uint32_t resolution = std::clamp<std::uint32_t>(config.impostorResolution, 8u, 256u);
    const std::uint32_t directions = std::clamp<std::uint32_t>(config.impostorDirections, 1u, 32u);
    if (cluster.levels.empty() || cluster.levels[0].vertices.empty()) {
        return;
    }
    const HlodLevel& level = cluster.levels[0];
    const glm::vec3 center = (cluster.localBoundsMin + cluster.localBoundsMax) * 0.5f;

    for (std::uint32_t d = 0; d < directions; ++d) {
        HlodImpostor impostor;
        impostor.directionIndex = d;
        impostor.resolution = resolution;
        const float angle = 6.28318530718f * static_cast<float>(d) /
                            static_cast<float>(directions);
        impostor.right = glm::vec3(std::cos(angle), 0.0f, std::sin(angle));
        impostor.up = glm::vec3(0.0f, 1.0f, 0.0f);
        impostor.rgba.assign(static_cast<std::size_t>(resolution) * resolution * 4u, 0u);

        std::vector<glm::vec2> projected(level.vertices.size());
        float minX = std::numeric_limits<float>::max();
        float maxX = std::numeric_limits<float>::lowest();
        float minY = std::numeric_limits<float>::max();
        float maxY = std::numeric_limits<float>::lowest();
        for (std::size_t i = 0; i < level.vertices.size(); ++i) {
            const glm::vec3 rel = level.vertices[i].position - center;
            const glm::vec2 p(glm::dot(rel, impostor.right), glm::dot(rel, impostor.up));
            projected[i] = p;
            minX = std::min(minX, p.x);
            maxX = std::max(maxX, p.x);
            minY = std::min(minY, p.y);
            maxY = std::max(maxY, p.y);
        }
        const float extentX = std::max(maxX - minX, 1.0e-3f);
        const float extentY = std::max(maxY - minY, 1.0e-3f);
        impostor.widthMeters = extentX;
        impostor.heightMeters = extentY;
        impostor.centerY = center.y;

        const auto toImage = [&](const glm::vec2& p) {
            return glm::vec2((p.x - minX) / extentX * static_cast<float>(resolution - 1),
                             (1.0f - (p.y - minY) / extentY) * static_cast<float>(resolution - 1));
        };

        for (std::size_t i = 0; i + 2 < level.indices.size(); i += 3) {
            const HlodVertex& va = level.vertices[level.indices[i]];
            const HlodVertex& vb = level.vertices[level.indices[i + 1]];
            const HlodVertex& vc = level.vertices[level.indices[i + 2]];
            const glm::vec2 a = toImage(projected[level.indices[i]]);
            const glm::vec2 b = toImage(projected[level.indices[i + 1]]);
            const glm::vec2 c = toImage(projected[level.indices[i + 2]]);
            const float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
            if (std::abs(area) < 1.0e-6f) {
                continue;
            }
            const int minPx = std::max(0, static_cast<int>(std::floor(std::min({a.x, b.x, c.x}))));
            const int maxPx = std::min(static_cast<int>(resolution) - 1,
                                       static_cast<int>(std::ceil(std::max({a.x, b.x, c.x}))));
            const int minPy = std::max(0, static_cast<int>(std::floor(std::min({a.y, b.y, c.y}))));
            const int maxPy = std::min(static_cast<int>(resolution) - 1,
                                       static_cast<int>(std::ceil(std::max({a.y, b.y, c.y}))));
            for (int py = minPy; py <= maxPy; ++py) {
                for (int px = minPx; px <= maxPx; ++px) {
                    const glm::vec2 p(static_cast<float>(px) + 0.5f,
                                      static_cast<float>(py) + 0.5f);
                    const float w0 =
                        ((b.x - p.x) * (c.y - p.y) - (b.y - p.y) * (c.x - p.x)) / area;
                    const float w1 =
                        ((c.x - p.x) * (a.y - p.y) - (c.y - p.y) * (a.x - p.x)) / area;
                    const float w2 = 1.0f - w0 - w1;
                    if (w0 < 0.0f || w1 < 0.0f || w2 < 0.0f) {
                        continue;
                    }
                    const glm::vec4 color =
                        va.color * w0 + vb.color * w1 + vc.color * w2;
                    const glm::vec3 n = glm::normalize(
                        va.normal * w0 + vb.normal * w1 + vc.normal * w2 + glm::vec3(1.0e-6f));
                    const float light = glm::clamp(0.35f + 0.65f * std::abs(n.y), 0.0f, 1.0f);
                    const std::size_t offset =
                        (static_cast<std::size_t>(py) * resolution + static_cast<std::size_t>(px)) *
                        4u;
                    impostor.rgba[offset + 0] = static_cast<std::uint8_t>(
                        glm::clamp(color.r * light, 0.0f, 1.0f) * 255.0f);
                    impostor.rgba[offset + 1] = static_cast<std::uint8_t>(
                        glm::clamp(color.g * light, 0.0f, 1.0f) * 255.0f);
                    impostor.rgba[offset + 2] = static_cast<std::uint8_t>(
                        glm::clamp(color.b * light, 0.0f, 1.0f) * 255.0f);
                    impostor.rgba[offset + 3] = static_cast<std::uint8_t>(
                        glm::clamp(color.a, 0.0f, 1.0f) * 255.0f);
                }
            }
        }
        cluster.impostors.push_back(std::move(impostor));
    }
}

} // namespace

int HlodCluster::selectRepresentation(float distanceMeters) const noexcept
{
    if (distanceMeters > config.cullDistanceMeters) {
        return -1;
    }
    if (distanceMeters > config.impostorDistanceMeters) {
        return static_cast<int>(levels.size());
    }
    if (distanceMeters > config.proxyDistanceMeters) {
        return levels.size() > 1 ? 1 : 0;
    }
    return 0;
}

const HlodImpostor* HlodCluster::impostorForDirection(
    const glm::vec3& viewDirection) const noexcept
{
    if (impostors.empty()) {
        return nullptr;
    }
    const float angle = std::atan2(viewDirection.z, viewDirection.x);
    const float wrapped = angle < 0.0f ? angle + 6.28318530718f : angle;
    const float fraction = wrapped / 6.28318530718f;
    const auto index = static_cast<std::size_t>(
        std::floor(fraction * static_cast<float>(impostors.size()))) %
        impostors.size();
    return &impostors[index];
}

HlodCluster HlodBuilder::buildCluster(const CellCoord& origin,
                                      std::span<const HlodSourceMesh> meshes,
                                      const HlodConfig& config)
{
    HlodCluster cluster;
    cluster.origin = origin;
    cluster.config = config;
    cluster.sourceVertexCount = 0;
    cluster.sourceTriangleCount = 0;

    HlodLevel merged;
    for (const HlodSourceMesh& mesh : meshes) {
        if (mesh.positions.empty() || mesh.indices.size() < 3) {
            continue;
        }
        const std::uint32_t base = static_cast<std::uint32_t>(merged.vertices.size());
        const bool hasNormals = mesh.normals.size() == mesh.positions.size();
        const bool hasUvs = mesh.uvs.size() == mesh.positions.size();
        const bool hasColors = mesh.colors.size() == mesh.positions.size();
        for (std::size_t i = 0; i < mesh.positions.size(); ++i) {
            HlodVertex vertex;
            vertex.position = mesh.positions[i];
            vertex.normal = hasNormals ? mesh.normals[i] : glm::vec3(0.0f, 1.0f, 0.0f);
            vertex.uv = hasUvs ? mesh.uvs[i] : glm::vec2(0.0f);
            vertex.color = hasColors ? mesh.colors[i] : glm::vec4(1.0f);
            merged.vertices.push_back(vertex);
        }
        for (std::uint32_t index : mesh.indices) {
            if (index < mesh.positions.size()) {
                merged.indices.push_back(base + index);
            }
        }
        cluster.sourceVertexCount += static_cast<std::uint32_t>(mesh.positions.size());
        cluster.sourceTriangleCount += static_cast<std::uint32_t>(mesh.indices.size() / 3);
    }

    cluster.localBoundsMin = glm::vec3(std::numeric_limits<float>::max());
    cluster.localBoundsMax = glm::vec3(std::numeric_limits<float>::lowest());
    for (const HlodVertex& vertex : merged.vertices) {
        cluster.localBoundsMin = glm::min(cluster.localBoundsMin, vertex.position);
        cluster.localBoundsMax = glm::max(cluster.localBoundsMax, vertex.position);
    }
    if (merged.vertices.empty()) {
        cluster.localBoundsMin = glm::vec3(0.0f);
        cluster.localBoundsMax = glm::vec3(0.0f);
    }

    cluster.levels.push_back(merged);
    const std::uint32_t levelCount = std::clamp<std::uint32_t>(config.levelCount, 1u, 8u);
    for (std::uint32_t level = 1; level < levelCount; ++level) {
        HlodLevel previous = cluster.levels.back();
        if (previous.triangleCount() <= config.targetTriangles) {
            break;
        }
        const float cellSize =
            config.mergeCellSize * std::pow(2.0f, static_cast<float>(level - 1));
        HlodLevel next = coarsenLevel(previous, cellSize);
        next.maxDistanceMeters = previous.maxDistanceMeters;
        if (next.indices.empty() || next.vertices.empty()) {
            break;
        }
        cluster.levels.push_back(std::move(next));
    }
    for (std::size_t i = 1; i < cluster.levels.size(); ++i) {
        cluster.levels[i].maxDistanceMeters =
            config.proxyDistanceMeters * std::pow(2.0f, static_cast<float>(i - 1));
    }
    buildImpostors(cluster, config);
    return cluster;
}

std::vector<HlodCluster> HlodBuilder::buildWorld(std::vector<CellMeshes> cells,
                                                  std::uint32_t cellsPerCluster,
                                                  const HlodConfig& config)
{
    cellsPerCluster = std::max<std::uint32_t>(cellsPerCluster, 1u);
    std::sort(cells.begin(), cells.end(), [](const CellMeshes& a, const CellMeshes& b) {
        if (a.cell.z != b.cell.z) {
            return a.cell.z < b.cell.z;
        }
        return a.cell.x < b.cell.x;
    });

    struct Group {
        CellCoord origin{};
        std::vector<HlodSourceMesh> meshes;
    };
    std::map<std::pair<std::int32_t, std::int32_t>, Group> groups;
    for (CellMeshes& cell : cells) {
        const std::int32_t gx =
            static_cast<std::int32_t>(std::floor(static_cast<double>(cell.cell.x) /
                                                 static_cast<double>(cellsPerCluster)));
        const std::int32_t gz =
            static_cast<std::int32_t>(std::floor(static_cast<double>(cell.cell.z) /
                                                 static_cast<double>(cellsPerCluster)));
        Group& group = groups[{gx, gz}];
        group.origin = CellCoord{gx * static_cast<std::int32_t>(cellsPerCluster),
                                 gz * static_cast<std::int32_t>(cellsPerCluster)};
        for (HlodSourceMesh& mesh : cell.meshes) {
            group.meshes.push_back(std::move(mesh));
        }
    }

    std::vector<HlodCluster> clusters;
    clusters.reserve(groups.size());
    for (auto& [key, group] : groups) {
        (void)key;
        clusters.push_back(buildCluster(group.origin, group.meshes, config));
    }
    return clusters;
}

std::vector<std::uint8_t> serializeHlod(const std::vector<HlodCluster>& clusters)
{
    std::vector<std::uint8_t> out;
    writePod(out, kHlodMagic);
    writePod(out, kHlodVersion);
    writePod(out, static_cast<std::uint32_t>(clusters.size()));
    for (const HlodCluster& cluster : clusters) {
        writeCluster(out, cluster);
    }
    return out;
}

bool deserializeHlod(std::span<const std::uint8_t> bytes, std::vector<HlodCluster>& outClusters,
                     std::string* outError)
{
    Reader reader(bytes);
    std::uint32_t magic = 0;
    std::uint32_t version = 0;
    std::uint32_t count = 0;
    if (!reader.read(magic) || !reader.read(version) || !reader.read(count) || magic != kHlodMagic ||
        version != kHlodVersion || count > (1u << 16u)) {
        if (outError != nullptr) {
            *outError = "invalid HLOD header";
        }
        return false;
    }
    std::vector<HlodCluster> clusters(count);
    for (HlodCluster& cluster : clusters) {
        if (!readCluster(reader, cluster)) {
            if (outError != nullptr) {
                *outError = "malformed HLOD cluster";
            }
            return false;
        }
    }
    if (reader.remaining() != 0) {
        if (outError != nullptr) {
            *outError = "trailing bytes after HLOD payload";
        }
        return false;
    }
    outClusters = std::move(clusters);
    return true;
}

int selectHlodRepresentation(const HlodCluster& cluster, const glm::dvec3& cameraPosition) noexcept
{
    const glm::dvec3 center = glm::dvec3(
        static_cast<double>(cluster.origin.x) * static_cast<double>(cluster.config.cellSizeMeters),
        static_cast<double>((cluster.localBoundsMin.y + cluster.localBoundsMax.y) * 0.5f),
        static_cast<double>(cluster.origin.z) * static_cast<double>(cluster.config.cellSizeMeters));
    const float distance = static_cast<float>(glm::length(center - cameraPosition));
    return cluster.selectRepresentation(distance);
}

} // namespace ge::world
