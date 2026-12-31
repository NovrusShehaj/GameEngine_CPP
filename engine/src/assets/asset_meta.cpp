// engine/src/assets/asset_meta.cpp
#include "assets/asset_meta.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <set>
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

bool parseBool(std::string_view sv, bool& out) noexcept
{
    const std::string lower = toLowerAscii(trimView(sv));
    if (lower == "true" || lower == "1" || lower == "yes" || lower == "on") {
        out = true;
        return true;
    }
    if (lower == "false" || lower == "0" || lower == "no" || lower == "off") {
        out = false;
        return true;
    }
    return false;
}

bool parseUint32(std::string_view sv, std::uint32_t& out) noexcept
{
    sv = trimView(sv);
    if (sv.empty()) {
        return false;
    }
    std::uint32_t val = 0;
    const auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), val);
    if (ec != std::errc{} || ptr != sv.data() + sv.size()) {
        return false;
    }
    out = val;
    return true;
}

bool parseFloat(std::string_view sv, float& out) noexcept
{
    sv = trimView(sv);
    if (sv.empty()) {
        return false;
    }
    const std::string str(sv);
    char* endPtr = nullptr;
    const float val = std::strtof(str.c_str(), &endPtr);
    if (endPtr == str.c_str() || *endPtr != '\0') {
        return false;
    }
    out = val;
    return true;
}

std::string formatFloatDeterministic(float value)
{
    char buf[64]{};
    std::snprintf(buf, sizeof(buf), "%.6g", static_cast<double>(value));
    return std::string(buf);
}

std::vector<std::string> splitList(std::string_view sv, char sep)
{
    std::vector<std::string> items;
    std::size_t start = 0;
    while (start <= sv.size()) {
        const std::size_t pos = sv.find(sep, start);
        const std::string_view token = trimView(
            pos == std::string_view::npos ? sv.substr(start) : sv.substr(start, pos - start));
        if (!token.empty()) {
            items.emplace_back(token);
        }
        if (pos == std::string_view::npos) {
            break;
        }
        start = pos + 1;
    }
    return items;
}

} // namespace

std::string_view assetTypeToString(AssetType type) noexcept
{
    switch (type) {
    case AssetType::Mesh:
        return "Mesh";
    case AssetType::Texture:
        return "Texture";
    case AssetType::Material:
        return "Material";
    case AssetType::Shader:
        return "Shader";
    case AssetType::Audio:
        return "Audio";
    case AssetType::Scene:
        return "Scene";
    case AssetType::Prefab:
        return "Prefab";
    case AssetType::Level:
        return "Level";
    case AssetType::Skeleton:
        return "Skeleton";
    case AssetType::Clip:
        return "Clip";
    case AssetType::Unknown:
    default:
        return "Unknown";
    }
}

AssetType assetTypeFromString(std::string_view text) noexcept
{
    const std::string lower = toLowerAscii(trimView(text));
    if (lower == "mesh") {
        return AssetType::Mesh;
    }
    if (lower == "texture") {
        return AssetType::Texture;
    }
    if (lower == "material") {
        return AssetType::Material;
    }
    if (lower == "shader") {
        return AssetType::Shader;
    }
    if (lower == "audio") {
        return AssetType::Audio;
    }
    if (lower == "scene") {
        return AssetType::Scene;
    }
    if (lower == "prefab") {
        return AssetType::Prefab;
    }
    if (lower == "level") {
        return AssetType::Level;
    }
    if (lower == "skeleton") {
        return AssetType::Skeleton;
    }
    if (lower == "clip" || lower == "animation") {
        return AssetType::Clip;
    }
    return AssetType::Unknown;
}

AssetType inferAssetTypeFromPath(const std::filesystem::path& path) noexcept
{
    const std::string ext = toLowerAscii(path.extension().string());
    if (ext == ".obj" || ext == ".mesh") {
        return AssetType::Mesh;
    }
    if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".tga" || ext == ".bmp" ||
        ext == ".hdr" || ext == ".ktx2") {
        return AssetType::Texture;
    }
    if (ext == ".mat" || ext == ".material") {
        return AssetType::Material;
    }
    if (ext == ".vert" || ext == ".frag" || ext == ".comp" || ext == ".glsl" || ext == ".shader") {
        return AssetType::Shader;
    }
    if (ext == ".wav" || ext == ".ogg" || ext == ".flac") {
        return AssetType::Audio;
    }
    if (ext == ".gltf" || ext == ".glb") {
        return AssetType::Scene;
    }
    if (ext == ".prefab") {
        return AssetType::Prefab;
    }
    // `.scene` is the M4-02 declarative level format (document format v1); it is
    // upgraded and cooked as a level since M4-04.
    if (ext == ".level" || ext == ".scene") {
        return AssetType::Level;
    }
    return AssetType::Unknown;
}

std::string_view cookedExtensionForType(AssetType type) noexcept
{
    switch (type) {
    case AssetType::Mesh:
        return ".gemesh";
    case AssetType::Texture:
        return ".getex";
    case AssetType::Material:
        return ".gemat";
    case AssetType::Shader:
        return ".geshader";
    case AssetType::Audio:
        return ".geaudio";
    case AssetType::Scene:
        return ".gescene";
    case AssetType::Prefab:
        return ".geprefab";
    case AssetType::Level:
        return ".gelevel";
    case AssetType::Skeleton:
        return ".geskel";
    case AssetType::Clip:
        return ".geclip";
    case AssetType::Unknown:
    default:
        return ".gebin";
    }
}

Sha256Digest AssetImportSettings::canonicalHash(AssetType type) const noexcept
{
    Sha256Hasher h;
    h.update("ge::assets::import_settings::v1:");
    h.updateUint8(static_cast<std::uint8_t>(type));

    // Mesh settings
    h.updateUint8(optimizeMesh ? 1u : 0u);
    h.updateUint8(generateLods ? 1u : 0u);
    h.updateUint32LE(lodCount);
    h.update(formatFloatDeterministic(lodTargetError));
    h.update("|");
    h.update(formatFloatDeterministic(uniformScale));
    h.update("|");

    // Texture settings
    h.update(toLowerAscii(colorSpace));
    h.update("|");
    h.updateUint8(compressBC ? 1u : 0u);
    h.updateUint8(generateMipmaps ? 1u : 0u);

    // Shader settings
    h.update(toLowerAscii(shaderStage));
    h.update("|");
    h.update(companionStagePath);
    h.update("|");
    std::vector<std::string> sortedPerms = permutations;
    std::sort(sortedPerms.begin(), sortedPerms.end());
    h.updateUint32LE(static_cast<std::uint32_t>(sortedPerms.size()));
    for (const auto& p : sortedPerms) {
        h.update(p);
        h.update(";");
    }

    // Audio settings
    h.updateUint8(audioStream ? 1u : 0u);
    h.updateUint8(audioNormalize ? 1u : 0u);
    h.updateUint8(audioLoop ? 1u : 0u);

    // Animation settings (R5-01)
    h.update(formatFloatDeterministic(animationSampleRate));
    h.update("|");
    h.update(formatFloatDeterministic(animationMaxSampleRate));
    h.update("|");
    std::vector<std::string> sortedSkips = animationSkip;
    std::sort(sortedSkips.begin(), sortedSkips.end());
    h.updateUint32LE(static_cast<std::uint32_t>(sortedSkips.size()));
    for (const auto& s : sortedSkips) {
        h.update(s);
        h.update(";");
    }

    // Custom key-value settings (already sorted by std::map)
    h.updateUint32LE(static_cast<std::uint32_t>(custom.size()));
    for (const auto& [k, v] : custom) {
        h.update(k);
        h.update("=");
        h.update(v);
        h.update("\n");
    }

    return h.finalize();
}

std::string AssetMeta::serializeToString() const
{
    std::ostringstream oss;
    oss << "# GameEngine Asset Metadata (M4-01)\n";
    oss << "meta_version = " << metaVersion << "\n";
    oss << "guid = " << guid.toString() << "\n";
    oss << "asset_type = " << assetTypeToString(assetType) << "\n";
    oss << "importer_version = " << importerVersion << "\n";
    if (!sourceSha256.isZero()) {
        oss << "source_sha256 = " << sourceSha256.toHex() << "\n";
    }

    if (!dependencyGuids.empty()) {
        std::set<AssetGuid> uniqueGuids(dependencyGuids.begin(), dependencyGuids.end());
        oss << "dependency_guids = ";
        bool first = true;
        for (const auto& dep : uniqueGuids) {
            if (!dep.valid()) {
                continue;
            }
            if (!first) {
                oss << ",";
            }
            oss << dep.toString();
            first = false;
        }
        oss << "\n";
    }

    if (!dependencyPaths.empty()) {
        std::set<std::string> uniquePaths(dependencyPaths.begin(), dependencyPaths.end());
        oss << "dependency_paths = ";
        bool first = true;
        for (const auto& dep : uniquePaths) {
            if (dep.empty()) {
                continue;
            }
            if (!first) {
                oss << ",";
            }
            oss << dep;
            first = false;
        }
        oss << "\n";
    }

    // Type-relevant and non-default import settings
    oss << "mesh.optimize = " << (importSettings.optimizeMesh ? "true" : "false") << "\n";
    oss << "mesh.generate_lods = " << (importSettings.generateLods ? "true" : "false") << "\n";
    oss << "mesh.lod_count = " << importSettings.lodCount << "\n";
    oss << "mesh.lod_target_error = " << formatFloatDeterministic(importSettings.lodTargetError)
        << "\n";
    oss << "mesh.uniform_scale = " << formatFloatDeterministic(importSettings.uniformScale) << "\n";

    oss << "texture.color_space = " << toLowerAscii(importSettings.colorSpace) << "\n";
    oss << "texture.compress_bc = " << (importSettings.compressBC ? "true" : "false") << "\n";
    oss << "texture.generate_mipmaps = " << (importSettings.generateMipmaps ? "true" : "false")
        << "\n";

    oss << "shader.stage = " << toLowerAscii(importSettings.shaderStage) << "\n";
    if (!importSettings.companionStagePath.empty()) {
        oss << "shader.companion_stage = " << importSettings.companionStagePath << "\n";
    }
    if (!importSettings.permutations.empty()) {
        std::vector<std::string> sortedPerms = importSettings.permutations;
        std::sort(sortedPerms.begin(), sortedPerms.end());
        oss << "shader.permutations = ";
        for (std::size_t i = 0; i < sortedPerms.size(); ++i) {
            if (i > 0) {
                oss << ";";
            }
            oss << sortedPerms[i];
        }
        oss << "\n";
    }

    oss << "audio.stream = " << (importSettings.audioStream ? "true" : "false") << "\n";
    oss << "audio.normalize = " << (importSettings.audioNormalize ? "true" : "false") << "\n";
    oss << "audio.loop = " << (importSettings.audioLoop ? "true" : "false") << "\n";

    oss << "animation.sample_rate = "
        << formatFloatDeterministic(importSettings.animationSampleRate) << "\n";
    oss << "animation.max_sample_rate = "
        << formatFloatDeterministic(importSettings.animationMaxSampleRate) << "\n";
    if (!importSettings.animationSkip.empty()) {
        std::vector<std::string> sortedSkips = importSettings.animationSkip;
        std::sort(sortedSkips.begin(), sortedSkips.end());
        oss << "animation.skip = ";
        for (std::size_t i = 0; i < sortedSkips.size(); ++i) {
            if (i > 0) {
                oss << ";";
            }
            oss << sortedSkips[i];
        }
        oss << "\n";
    }

    for (const auto& [k, v] : importSettings.custom) {
        oss << "custom." << k << " = " << v << "\n";
    }

    return oss.str();
}

bool AssetMeta::parseFromString(std::string_view text, AssetMeta& outMeta, std::string* outError)
{
    AssetMeta parsed{};
    bool hasGuid = false;
    bool hasVersion = false;

    std::size_t lineStart = 0;
    std::size_t lineNum = 0;
    while (lineStart <= text.size()) {
        ++lineNum;
        const std::size_t lineEnd = text.find('\n', lineStart);
        std::string_view line = (lineEnd == std::string_view::npos)
                                    ? text.substr(lineStart)
                                    : text.substr(lineStart, lineEnd - lineStart);
        line = trimView(line);
        if (!line.empty() && line.front() != '#') {
            const std::size_t eq = line.find('=');
            if (eq == std::string_view::npos) {
                if (outError != nullptr) {
                    *outError = "Malformed .meta line " + std::to_string(lineNum) +
                                " (missing '='): " + std::string(line);
                }
                return false;
            }
            const std::string_view key = trimView(line.substr(0, eq));
            const std::string_view val = trimView(line.substr(eq + 1));

            if (key == "meta_version") {
                if (!parseUint32(val, parsed.metaVersion) || parsed.metaVersion == 0 ||
                    parsed.metaVersion > kCurrentMetaVersion) {
                    if (outError != nullptr) {
                        *outError = "Unsupported or invalid meta_version on line " +
                                    std::to_string(lineNum);
                    }
                    return false;
                }
                hasVersion = true;
            } else if (key == "guid") {
                parsed.guid = AssetGuid::parse(val);
                if (!parsed.guid.valid()) {
                    if (outError != nullptr) {
                        *outError = "Invalid AssetGuid on line " + std::to_string(lineNum);
                    }
                    return false;
                }
                hasGuid = true;
            } else if (key == "asset_type") {
                parsed.assetType = assetTypeFromString(val);
            } else if (key == "importer_version") {
                if (!parseUint32(val, parsed.importerVersion) || parsed.importerVersion == 0) {
                    if (outError != nullptr) {
                        *outError = "Invalid importer_version on line " + std::to_string(lineNum);
                    }
                    return false;
                }
            } else if (key == "source_sha256") {
                if (!val.empty() && !Sha256Digest::fromHex(val, parsed.sourceSha256)) {
                    if (outError != nullptr) {
                        *outError =
                            "Invalid source_sha256 hex digest on line " + std::to_string(lineNum);
                    }
                    return false;
                }
            } else if (key == "dependency_guids") {
                parsed.dependencyGuids.clear();
                for (const auto& token : splitList(val, ',')) {
                    const AssetGuid depGuid = AssetGuid::parse(token);
                    if (!depGuid.valid()) {
                        if (outError != nullptr) {
                            *outError = "Invalid dependency GUID '" + token + "' on line " +
                                        std::to_string(lineNum);
                        }
                        return false;
                    }
                    parsed.dependencyGuids.push_back(depGuid);
                }
            } else if (key == "dependency_paths") {
                parsed.dependencyPaths = splitList(val, ',');
            } else if (key == "mesh.optimize") {
                if (!parseBool(val, parsed.importSettings.optimizeMesh)) {
                    if (outError != nullptr) {
                        *outError = "Invalid boolean for mesh.optimize";
                    }
                    return false;
                }
            } else if (key == "mesh.generate_lods") {
                if (!parseBool(val, parsed.importSettings.generateLods)) {
                    if (outError != nullptr) {
                        *outError = "Invalid boolean for mesh.generate_lods";
                    }
                    return false;
                }
            } else if (key == "mesh.lod_count") {
                if (!parseUint32(val, parsed.importSettings.lodCount) ||
                    parsed.importSettings.lodCount == 0 || parsed.importSettings.lodCount > 8) {
                    if (outError != nullptr) {
                        *outError = "Invalid mesh.lod_count (must be 1..8)";
                    }
                    return false;
                }
            } else if (key == "mesh.lod_target_error") {
                if (!parseFloat(val, parsed.importSettings.lodTargetError) ||
                    parsed.importSettings.lodTargetError <= 0.0f) {
                    if (outError != nullptr) {
                        *outError = "Invalid mesh.lod_target_error";
                    }
                    return false;
                }
            } else if (key == "mesh.uniform_scale") {
                if (!parseFloat(val, parsed.importSettings.uniformScale) ||
                    parsed.importSettings.uniformScale <= 0.0f) {
                    if (outError != nullptr) {
                        *outError = "Invalid mesh.uniform_scale";
                    }
                    return false;
                }
            } else if (key == "texture.color_space") {
                parsed.importSettings.colorSpace = toLowerAscii(val);
            } else if (key == "texture.compress_bc") {
                if (!parseBool(val, parsed.importSettings.compressBC)) {
                    if (outError != nullptr) {
                        *outError = "Invalid boolean for texture.compress_bc";
                    }
                    return false;
                }
            } else if (key == "texture.generate_mipmaps") {
                if (!parseBool(val, parsed.importSettings.generateMipmaps)) {
                    if (outError != nullptr) {
                        *outError = "Invalid boolean for texture.generate_mipmaps";
                    }
                    return false;
                }
            } else if (key == "shader.stage") {
                parsed.importSettings.shaderStage = toLowerAscii(val);
            } else if (key == "shader.companion_stage") {
                parsed.importSettings.companionStagePath = std::string(val);
            } else if (key == "shader.permutations") {
                parsed.importSettings.permutations = splitList(val, ';');
            } else if (key == "audio.stream") {
                if (!parseBool(val, parsed.importSettings.audioStream)) {
                    if (outError != nullptr) {
                        *outError = "Invalid boolean for audio.stream";
                    }
                    return false;
                }
            } else if (key == "audio.normalize") {
                if (!parseBool(val, parsed.importSettings.audioNormalize)) {
                    if (outError != nullptr) {
                        *outError = "Invalid boolean for audio.normalize";
                    }
                    return false;
                }
            } else if (key == "audio.loop") {
                if (!parseBool(val, parsed.importSettings.audioLoop)) {
                    if (outError != nullptr) {
                        *outError = "Invalid boolean for audio.loop";
                    }
                    return false;
                }
            } else if (key == "animation.sample_rate") {
                if (!parseFloat(val, parsed.importSettings.animationSampleRate) ||
                    parsed.importSettings.animationSampleRate < 0.0f) {
                    if (outError != nullptr) {
                        *outError = "Invalid value for animation.sample_rate";
                    }
                    return false;
                }
            } else if (key == "animation.max_sample_rate") {
                if (!parseFloat(val, parsed.importSettings.animationMaxSampleRate) ||
                    parsed.importSettings.animationMaxSampleRate <= 0.0f) {
                    if (outError != nullptr) {
                        *outError = "Invalid value for animation.max_sample_rate";
                    }
                    return false;
                }
            } else if (key == "animation.skip") {
                parsed.importSettings.animationSkip.clear();
                std::size_t start = 0;
                while (start <= val.size()) {
                    const std::size_t sep = val.find(';', start);
                    const std::string_view item = (sep == std::string_view::npos)
                                                      ? val.substr(start)
                                                      : val.substr(start, sep - start);
                    const std::string trimmed(trimView(item));
                    if (!trimmed.empty()) {
                        parsed.importSettings.animationSkip.push_back(trimmed);
                    }
                    if (sep == std::string_view::npos) {
                        break;
                    }
                    start = sep + 1;
                }
            } else if (key.starts_with("custom.")) {
                parsed.importSettings.custom[std::string(key.substr(7))] = std::string(val);
            }
        }
        if (lineEnd == std::string_view::npos) {
            break;
        }
        lineStart = lineEnd + 1;
    }

    if (!hasVersion || !hasGuid) {
        if (outError != nullptr) {
            *outError = "Missing required meta_version or guid field in .meta sidecar";
        }
        return false;
    }

    outMeta = std::move(parsed);
    return true;
}

bool AssetMeta::loadFromFile(const std::filesystem::path& metaPath, AssetMeta& outMeta,
                             std::string* outError)
{
    std::ifstream file(metaPath, std::ios::binary);
    if (!file) {
        if (outError != nullptr) {
            *outError = "Cannot open .meta file: " + metaPath.string();
        }
        return false;
    }
    std::ostringstream ss;
    ss << file.rdbuf();
    return parseFromString(ss.str(), outMeta, outError);
}

bool AssetMeta::saveToFile(const std::filesystem::path& metaPath, std::string* outError) const
{
    std::error_code ec;
    if (metaPath.has_parent_path()) {
        std::filesystem::create_directories(metaPath.parent_path(), ec);
    }
    std::ofstream file(metaPath, std::ios::binary | std::ios::trunc);
    if (!file) {
        if (outError != nullptr) {
            *outError = "Cannot write .meta file: " + metaPath.string();
        }
        return false;
    }
    const std::string text = serializeToString();
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    if (!file) {
        if (outError != nullptr) {
            *outError = "I/O failure writing .meta file: " + metaPath.string();
        }
        return false;
    }
    return true;
}

std::filesystem::path AssetMeta::sidecarPathFor(const std::filesystem::path& assetPath)
{
    std::filesystem::path p = assetPath;
    p += ".meta";
    return p;
}

} // namespace ge::assets
