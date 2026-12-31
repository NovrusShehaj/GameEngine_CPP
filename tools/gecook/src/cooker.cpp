// tools/gecook/src/cooker.cpp
#include "gecook/cooker.h"
#include "gecook/bake_hooks.h"
#include "gecook/cook_animation.h"

#include "assets/pak_archive.h"
#include "core/json.h"
#include "core/log.h"
#include "importers/tga_decoder.h"
#include "importers/wav_import.h"
#include "scene/cooked_scene.h"
#include "scene/scene_document.h"
#include "scene/scene_serializer.h"

#include <basisu_transcoder.h>
#include <fastgltf/core.hpp>
#include <fastgltf/glm_element_traits.hpp>
#include <fastgltf/tools.hpp>
#include <fastgltf/types.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <mikktspace.h>
#include <simdjson.h>
#include <stb_image.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <tuple>
#include <unordered_map>

namespace ge::cook
{

namespace
{

void ensureBasisTranscoderInitialized()
{
    static std::once_flag s_once;
    std::call_once(s_once, []() { basist::basisu_transcoder_init(); });
}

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

// Source-size caps (M1-12 limits, moved to the cooker in M4-07 because it is now
// the only code that reads untrusted source files).
constexpr std::size_t kMaxSourceFileBytes = std::size_t{1} << 30u;             // 1 GiB
constexpr std::size_t kMaxShaderSourceBytes = std::size_t{1} << 20u;           // 1 MiB
constexpr std::size_t kMaxTextSourceBytes = std::size_t{1} << 20u;             // .mat
constexpr std::size_t kMaxImageSourceBytes = std::size_t{256} * 1024u * 1024u; // 256 MiB

bool readFileBytes(const std::filesystem::path& path, std::vector<std::uint8_t>& outBytes,
                   std::string* outError, std::size_t maxBytes = kMaxSourceFileBytes)
{
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) {
        if (outError != nullptr) {
            *outError = "Cannot open file: " + path.string();
        }
        return false;
    }
    const std::streamoff sz = file.tellg();
    if (sz < 0) {
        if (outError != nullptr) {
            *outError = "Cannot stat file size: " + path.string();
        }
        return false;
    }
    if (static_cast<std::uintmax_t>(sz) > maxBytes) {
        if (outError != nullptr) {
            *outError = "Source file exceeds the " + std::to_string(maxBytes) +
                        "-byte limit: " + path.string();
        }
        return false;
    }
    outBytes.resize(static_cast<std::size_t>(sz));
    file.seekg(0, std::ios::beg);
    if (!outBytes.empty()) {
        file.read(reinterpret_cast<char*>(outBytes.data()), sz);
        if (!file) {
            if (outError != nullptr) {
                *outError = "Short read on file: " + path.string();
            }
            return false;
        }
    }
    return true;
}

bool readFileText(const std::filesystem::path& path, std::string& outText, std::string* outError,
                  std::size_t maxBytes = kMaxSourceFileBytes)
{
    std::vector<std::uint8_t> bytes;
    if (!readFileBytes(path, bytes, outError, maxBytes)) {
        return false;
    }
    outText.assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    return true;
}

std::vector<std::string_view> splitTokens(std::string_view sv, char delimiter)
{
    std::vector<std::string_view> out;
    std::size_t start = 0;
    while (start <= sv.size()) {
        const std::size_t pos = sv.find(delimiter, start);
        const std::string_view tok = trimView(
            pos == std::string_view::npos ? sv.substr(start) : sv.substr(start, pos - start));
        if (!tok.empty()) {
            out.push_back(tok);
        }
        if (pos == std::string_view::npos) {
            break;
        }
        start = pos + 1;
    }
    return out;
}

bool parseFloats(std::string_view sv, std::size_t expectedCount, float* outValues)
{
    const auto toks = splitTokens(sv, ',');
    if (toks.size() != expectedCount) {
        return false;
    }
    for (std::size_t i = 0; i < expectedCount; ++i) {
        const std::string s(toks[i]);
        char* endPtr = nullptr;
        const float v = std::strtof(s.c_str(), &endPtr);
        if (endPtr == s.c_str() || *endPtr != '\0' || !std::isfinite(v)) {
            return false;
        }
        outValues[i] = v;
    }
    return true;
}

int parseInt32OrZero(std::string_view sv) noexcept
{
    sv = trimView(sv);
    int val = 0;
    const auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), val);
    if (ec != std::errc{} || ptr != sv.data() + sv.size()) {
        return 0;
    }
    return val;
}

bool parseBoolValue(std::string_view sv, bool& out) noexcept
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

const assets::AssetRecord* resolveReferenceInDb(const assets::AssetDatabase& db,
                                                const assets::AssetRecord& contextRecord,
                                                std::string_view refText)
{
    refText = trimView(refText);
    if (refText.empty()) {
        return nullptr;
    }
    const assets::AssetGuid maybeGuid = assets::AssetGuid::parse(refText);
    if (maybeGuid.valid()) {
        return db.findByGuid(maybeGuid);
    }
    const std::filesystem::path parentRel =
        std::filesystem::path(contextRecord.logicalPath).parent_path();
    if (!parentRel.empty()) {
        const std::string relPath = assets::AssetDatabase::normalizeLogicalPath(
            (parentRel / std::filesystem::path(refText)).generic_string());
        if (const assets::AssetRecord* hit = db.findByPath(relPath)) {
            return hit;
        }
    }
    return db.findByPath(refText);
}

// ===========================================================================
// MikkTSpace + Smooth Normal Helpers for Cooker
// ===========================================================================

void computeSmoothNormalsCooked(std::vector<assets::CookedVertex>& vertices,
                                const std::vector<std::uint32_t>& indices)
{
    for (auto& v : vertices) {
        v.normal = glm::vec3(0.0f);
    }
    for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
        const std::uint32_t i0 = indices[i];
        const std::uint32_t i1 = indices[i + 1];
        const std::uint32_t i2 = indices[i + 2];
        if (i0 >= vertices.size() || i1 >= vertices.size() || i2 >= vertices.size()) {
            continue;
        }
        const glm::vec3 e1 = vertices[i1].position - vertices[i0].position;
        const glm::vec3 e2 = vertices[i2].position - vertices[i0].position;
        const glm::vec3 fn = glm::cross(e1, e2);
        vertices[i0].normal += fn;
        vertices[i1].normal += fn;
        vertices[i2].normal += fn;
    }
    for (auto& v : vertices) {
        const float len = glm::length(v.normal);
        v.normal = (len > 1e-6f) ? (v.normal / len) : glm::vec3(0.0f, 1.0f, 0.0f);
    }
}

struct CookerMikkContext {
    std::vector<assets::CookedVertex>* vertices = nullptr;
    const std::vector<std::uint32_t>* indices = nullptr;
};

int mikkGetNumFaces(const SMikkTSpaceContext* ctx)
{
    const auto* ud = static_cast<const CookerMikkContext*>(ctx->m_pUserData);
    return static_cast<int>(ud->indices->size() / 3u);
}

int mikkGetNumVerticesOfFace(const SMikkTSpaceContext* /*ctx*/, const int /*iFace*/)
{
    return 3;
}

void mikkGetPosition(const SMikkTSpaceContext* ctx, float fvPosOut[], const int iFace,
                     const int iVert)
{
    const auto* ud = static_cast<const CookerMikkContext*>(ctx->m_pUserData);
    const std::uint32_t idx =
        (*ud->indices)[static_cast<std::size_t>(iFace) * 3u + static_cast<std::size_t>(iVert)];
    const glm::vec3& p = (*ud->vertices)[idx].position;
    fvPosOut[0] = p.x;
    fvPosOut[1] = p.y;
    fvPosOut[2] = p.z;
}

void mikkGetNormal(const SMikkTSpaceContext* ctx, float fvNormOut[], const int iFace,
                   const int iVert)
{
    const auto* ud = static_cast<const CookerMikkContext*>(ctx->m_pUserData);
    const std::uint32_t idx =
        (*ud->indices)[static_cast<std::size_t>(iFace) * 3u + static_cast<std::size_t>(iVert)];
    const glm::vec3& n = (*ud->vertices)[idx].normal;
    fvNormOut[0] = n.x;
    fvNormOut[1] = n.y;
    fvNormOut[2] = n.z;
}

void mikkGetTexCoord(const SMikkTSpaceContext* ctx, float fvTexcOut[], const int iFace,
                     const int iVert)
{
    const auto* ud = static_cast<const CookerMikkContext*>(ctx->m_pUserData);
    const std::uint32_t idx =
        (*ud->indices)[static_cast<std::size_t>(iFace) * 3u + static_cast<std::size_t>(iVert)];
    const glm::vec2& uv = (*ud->vertices)[idx].uv0;
    fvTexcOut[0] = uv.x;
    fvTexcOut[1] = uv.y;
}

void mikkSetTSpaceBasic(const SMikkTSpaceContext* ctx, const float fvTangent[], const float fSign,
                        const int iFace, const int iVert)
{
    auto* ud = static_cast<CookerMikkContext*>(ctx->m_pUserData);
    const std::uint32_t idx =
        (*ud->indices)[static_cast<std::size_t>(iFace) * 3u + static_cast<std::size_t>(iVert)];
    (*ud->vertices)[idx].tangent = glm::vec4(fvTangent[0], fvTangent[1], fvTangent[2], fSign);
}

void computeTangentsCooked(std::vector<assets::CookedVertex>& vertices,
                           const std::vector<std::uint32_t>& indices)
{
    if (vertices.empty() || indices.size() < 3) {
        return;
    }

    // Unweld vertices temporarily if MikkTSpace needs per-corner tangents?
    // Standard indexed MikkTSpace over `vertices` + `indices` is deterministic and fast;
    // `optimizeAndBuildCookedMesh` runs vertex remap + cache/overdraw/fetch right after.
    SMikkTSpaceInterface iface{};
    iface.m_getNumFaces = mikkGetNumFaces;
    iface.m_getNumVerticesOfFace = mikkGetNumVerticesOfFace;
    iface.m_getPosition = mikkGetPosition;
    iface.m_getNormal = mikkGetNormal;
    iface.m_getTexCoord = mikkGetTexCoord;
    iface.m_setTSpaceBasic = mikkSetTSpaceBasic;

    CookerMikkContext ud{&vertices, &indices};
    SMikkTSpaceContext ctx{};
    ctx.m_pInterface = &iface;
    ctx.m_pUserData = &ud;
    genTangSpaceDefault(&ctx);
}

// ===========================================================================
// 1. Mesh Cooker (.obj / .mesh -> .gemesh)
// ===========================================================================

bool parseWavefrontObj(std::string_view text, assets::CookedMeshLod& outLod, std::string* outError)
{
    std::vector<glm::vec3> positions;
    std::vector<glm::vec2> texcoords;
    std::vector<glm::vec3> normals;

    struct SubGroup {
        std::uint32_t materialIndex = 0;
        std::vector<std::uint32_t> indices;
    };
    std::map<std::string, std::uint32_t> materialNameIndex;
    std::vector<SubGroup> groups;
    std::uint32_t activeMatIdx = 0;
    materialNameIndex["default"] = 0;
    groups.push_back(SubGroup{0, {}});

    bool anyMissingNormal = false;
    std::map<std::tuple<int, int, int>, std::uint32_t> uniqueCornerVertices;

    auto resolveIndex = [](int rawIdx, std::size_t totalCount) -> int {
        if (rawIdx > 0) {
            return rawIdx - 1;
        }
        if (rawIdx < 0) {
            return static_cast<int>(totalCount) + rawIdx;
        }
        return -1;
    };

    std::size_t lineStart = 0;
    std::size_t lineNum = 0;
    while (lineStart <= text.size()) {
        ++lineNum;
        const std::size_t lineEnd = text.find('\n', lineStart);
        std::string_view line = (lineEnd == std::string_view::npos)
                                    ? text.substr(lineStart)
                                    : text.substr(lineStart, lineEnd - lineStart);
        if (const std::size_t hashPos = line.find('#'); hashPos != std::string_view::npos) {
            line = line.substr(0, hashPos);
        }
        line = trimView(line);
        if (!line.empty()) {
            std::istringstream iss{std::string(line)};
            std::string cmd;
            iss >> cmd;
            if (cmd == "v") {
                glm::vec3 p(0.0f);
                if (!(iss >> p.x >> p.y >> p.z)) {
                    if (outError != nullptr) {
                        *outError = "Invalid OBJ vertex on line " + std::to_string(lineNum);
                    }
                    return false;
                }
                positions.push_back(p);
            } else if (cmd == "vt") {
                glm::vec2 uv(0.0f);
                if (!(iss >> uv.x)) {
                    if (outError != nullptr) {
                        *outError = "Invalid OBJ texcoord on line " + std::to_string(lineNum);
                    }
                    return false;
                }
                iss >> uv.y;
                texcoords.push_back(uv);
            } else if (cmd == "vn") {
                glm::vec3 n(0.0f, 1.0f, 0.0f);
                if (!(iss >> n.x >> n.y >> n.z)) {
                    if (outError != nullptr) {
                        *outError = "Invalid OBJ normal on line " + std::to_string(lineNum);
                    }
                    return false;
                }
                const float len = glm::length(n);
                normals.push_back(len > 1e-6f ? (n / len) : glm::vec3(0.0f, 1.0f, 0.0f));
            } else if (cmd == "usemtl") {
                std::string matName;
                iss >> matName;
                if (matName.empty()) {
                    matName = "default";
                }
                auto [it, inserted] = materialNameIndex.emplace(
                    matName, static_cast<std::uint32_t>(materialNameIndex.size()));
                activeMatIdx = it->second;
                if (inserted || groups.size() <= activeMatIdx) {
                    groups.resize(materialNameIndex.size());
                    groups[activeMatIdx].materialIndex = activeMatIdx;
                }
            } else if (cmd == "f") {
                std::vector<std::uint32_t> faceVerts;
                std::string corner;
                while (iss >> corner) {
                    int vi = 0;
                    int ti = 0;
                    int ni = 0;
                    const std::size_t s1 = corner.find('/');
                    if (s1 == std::string::npos) {
                        vi = parseInt32OrZero(corner);
                    } else {
                        vi = parseInt32OrZero(std::string_view(corner).substr(0, s1));
                        const std::size_t s2 = corner.find('/', s1 + 1);
                        if (s2 == std::string::npos) {
                            ti = parseInt32OrZero(std::string_view(corner).substr(s1 + 1));
                        } else {
                            if (s2 > s1 + 1) {
                                ti = parseInt32OrZero(
                                    std::string_view(corner).substr(s1 + 1, s2 - s1 - 1));
                            }
                            if (s2 + 1 < corner.size()) {
                                ni = parseInt32OrZero(std::string_view(corner).substr(s2 + 1));
                            }
                        }
                    }

                    const int posIdx = resolveIndex(vi, positions.size());
                    if (posIdx < 0 || static_cast<std::size_t>(posIdx) >= positions.size()) {
                        if (outError != nullptr) {
                            *outError = "OBJ face position index out of bounds on line " +
                                        std::to_string(lineNum);
                        }
                        return false;
                    }

                    int uvIdx = -1;
                    if (ti != 0) {
                        const int resolvedUv = resolveIndex(ti, texcoords.size());
                        if (resolvedUv >= 0 &&
                            static_cast<std::size_t>(resolvedUv) < texcoords.size()) {
                            uvIdx = resolvedUv;
                        }
                    }
                    int nrmIdx = -1;
                    if (ni != 0) {
                        const int resolvedNrm = resolveIndex(ni, normals.size());
                        if (resolvedNrm >= 0 &&
                            static_cast<std::size_t>(resolvedNrm) < normals.size()) {
                            nrmIdx = resolvedNrm;
                        } else {
                            anyMissingNormal = true;
                        }
                    } else {
                        anyMissingNormal = true;
                    }

                    const std::tuple<int, int, int> cornerKey{posIdx, uvIdx, nrmIdx};
                    std::uint32_t emittedIdx = 0;
                    if (const auto cornerIt = uniqueCornerVertices.find(cornerKey);
                        cornerIt != uniqueCornerVertices.end()) {
                        emittedIdx = cornerIt->second;
                    } else {
                        assets::CookedVertex cv{};
                        cv.position = positions[static_cast<std::size_t>(posIdx)];
                        if (uvIdx >= 0) {
                            cv.uv0 = texcoords[static_cast<std::size_t>(uvIdx)];
                        }
                        if (nrmIdx >= 0) {
                            cv.normal = normals[static_cast<std::size_t>(nrmIdx)];
                        }
                        emittedIdx = static_cast<std::uint32_t>(outLod.vertices.size());
                        outLod.vertices.push_back(cv);
                        uniqueCornerVertices.emplace(cornerKey, emittedIdx);
                    }
                    faceVerts.push_back(emittedIdx);
                }

                if (faceVerts.size() < 3) {
                    if (outError != nullptr) {
                        *outError = "OBJ face with fewer than 3 vertices on line " +
                                    std::to_string(lineNum);
                    }
                    return false;
                }
                for (std::size_t k = 1; k + 1 < faceVerts.size(); ++k) {
                    groups[activeMatIdx].indices.push_back(faceVerts[0]);
                    groups[activeMatIdx].indices.push_back(faceVerts[k]);
                    groups[activeMatIdx].indices.push_back(faceVerts[k + 1]);
                }
            }
        }
        if (lineEnd == std::string_view::npos) {
            break;
        }
        lineStart = lineEnd + 1;
    }

    outLod.indices.clear();
    outLod.subMeshes.clear();
    for (const SubGroup& g : groups) {
        if (g.indices.empty()) {
            continue;
        }
        assets::CookedSubMesh sm{};
        sm.firstIndex = static_cast<std::uint32_t>(outLod.indices.size());
        sm.indexCount = static_cast<std::uint32_t>(g.indices.size());
        sm.baseVertex = 0;
        sm.materialIndex = g.materialIndex;
        outLod.indices.insert(outLod.indices.end(), g.indices.begin(), g.indices.end());
        outLod.subMeshes.push_back(sm);
    }

    if (outLod.vertices.empty() || outLod.indices.empty()) {
        if (outError != nullptr) {
            *outError = "OBJ mesh contains zero triangles";
        }
        return false;
    }

    if (anyMissingNormal) {
        computeSmoothNormalsCooked(outLod.vertices, outLod.indices);
    }
    computeTangentsCooked(outLod.vertices, outLod.indices);
    return true;
}

bool cookMeshRecord(const assets::AssetRecord& record, std::vector<std::uint8_t>& outBytes,
                    CookedAssetReport* outReport, std::string* outError)
{
    std::string text;
    if (!readFileText(record.absoluteSourcePath, text, outError)) {
        return false;
    }

    assets::CookedMeshLod rawLod0{};
    if (!parseWavefrontObj(text, rawLod0, outError)) {
        return false;
    }

    const auto& s = record.meta.importSettings;
    assets::CookedMeshStats stats{};
    const assets::CookedMeshData cooked = assets::optimizeAndBuildCookedMesh(
        record.guid, record.logicalPath, rawLod0, s.optimizeMesh, s.generateLods, s.lodCount,
        s.lodTargetError, s.uniformScale, &stats);

    if (outReport != nullptr) {
        outReport->meshAcmrBefore = stats.acmrBefore;
        outReport->meshAcmrAfter = stats.acmrAfter;
        outReport->meshLodCount = stats.lodCount;
    }

    outBytes = cooked.serialize();
    return true;
}

// ===========================================================================
// 2. Texture Cooker (.png / .jpg / .tga / .bmp / .hdr / .ktx2 -> .getex)
// ===========================================================================

std::uint16_t float32ToFloat16Bits(float value) noexcept
{
    if (!std::isfinite(value)) {
        return 0u;
    }
    std::uint32_t fbits = 0;
    std::memcpy(&fbits, &value, sizeof(float));
    const std::uint32_t sign = (fbits >> 16u) & 0x8000u;
    std::int32_t exp = static_cast<std::int32_t>((fbits >> 23u) & 0xFFu) - 127 + 15;
    std::uint32_t mant = fbits & 0x007FFFFFu;

    if (exp <= 0) {
        if (exp < -10) {
            return static_cast<std::uint16_t>(sign);
        }
        mant = (mant | 0x00800000u) >> static_cast<unsigned int>(1 - exp);
        return static_cast<std::uint16_t>(sign | (mant >> 13u));
    }
    if (exp >= 31) {
        return static_cast<std::uint16_t>(sign | 0x7BFFu);
    }
    return static_cast<std::uint16_t>(sign | (static_cast<std::uint32_t>(exp) << 10u) |
                                      (mant >> 13u));
}

std::uint8_t colorSpaceCodeFromSetting(std::string_view cs) noexcept
{
    const std::string lower = toLowerAscii(cs);
    if (lower == "normal_map" || lower == "normal") {
        return 2u;
    }
    if (lower == "linear" || lower == "data" || lower == "hdr") {
        return 1u;
    }
    return 0u; // sRGB
}

bool cookKtx2BytesToTexture(const std::vector<std::uint8_t>& ktxBytes,
                            const assets::AssetGuid& guid, const std::string& name,
                            std::uint8_t colorSpace, bool compressBC,
                            assets::CookedTextureData& outTex, std::string* outError)
{
    ensureBasisTranscoderInitialized();
    basist::ktx2_transcoder transcoder;
    if (!transcoder.init(ktxBytes.data(), static_cast<std::uint32_t>(ktxBytes.size()))) {
        if (outError != nullptr) {
            *outError = "basist::ktx2_transcoder::init failed on KTX2 input";
        }
        return false;
    }
    if (!transcoder.start_transcoding()) {
        if (outError != nullptr) {
            *outError = "basist::ktx2_transcoder::start_transcoding failed";
        }
        return false;
    }

    const std::uint32_t baseW = std::max(1u, transcoder.get_width());
    const std::uint32_t baseH = std::max(1u, transcoder.get_height());
    const std::uint32_t levels = std::max(1u, transcoder.get_levels());

    basist::transcoder_texture_format targetBasisFmt = basist::transcoder_texture_format::cTFRGBA32;
    rhi::TextureFormat targetRhiFmt =
        (colorSpace == 0u) ? rhi::TextureFormat::SRGB8_ALPHA8 : rhi::TextureFormat::RGBA8_UNORM;

    if (compressBC) {
        if (colorSpace == 2u) {
            targetBasisFmt = basist::transcoder_texture_format::cTFBC5_RG;
            targetRhiFmt = rhi::TextureFormat::BC5_UNORM;
        } else {
            targetBasisFmt = basist::transcoder_texture_format::cTFBC7_RGBA;
            targetRhiFmt =
                (colorSpace == 0u) ? rhi::TextureFormat::BC7_SRGB : rhi::TextureFormat::BC7_UNORM;
        }
    }

    outTex.guid = guid;
    outTex.name = name;
    outTex.format = targetRhiFmt;
    outTex.colorSpace = colorSpace;
    outTex.baseWidth = baseW;
    outTex.baseHeight = baseH;
    outTex.mips.clear();
    outTex.mips.reserve(levels);

    for (std::uint32_t level = 0; level < levels; ++level) {
        basist::ktx2_image_level_info info{};
        if (!transcoder.get_image_level_info(info, level, 0u, 0u)) {
            if (outError != nullptr) {
                *outError = "Failed to query KTX2 mip level " + std::to_string(level);
            }
            return false;
        }

        assets::CookedTextureMip mip{};
        mip.width = info.m_orig_width;
        mip.height = info.m_orig_height;
        const std::uint32_t blocksOrPixels =
            compressBC ? info.m_total_blocks : (info.m_orig_width * info.m_orig_height);
        const std::uint32_t bytesPerElem = compressBC ? 16u : 4u;
        mip.bytes.resize(static_cast<std::size_t>(blocksOrPixels) * bytesPerElem);

        if (!transcoder.transcode_image_level(level, 0u, 0u, mip.bytes.data(), blocksOrPixels,
                                              targetBasisFmt)) {
            if (outError != nullptr) {
                *outError = "Failed to transcode KTX2 mip level " + std::to_string(level);
            }
            return false;
        }
        outTex.mips.push_back(std::move(mip));
    }

    return true;
}

bool cookTextureRecord(const assets::AssetRecord& record, std::vector<std::uint8_t>& outBytes,
                       std::string* outError)
{
    std::vector<std::uint8_t> rawBytes;
    if (!readFileBytes(record.absoluteSourcePath, rawBytes, outError, kMaxImageSourceBytes)) {
        return false;
    }

    const std::string ext = toLowerAscii(record.absoluteSourcePath.extension().string());
    const auto& s = record.meta.importSettings;
    const std::uint8_t cs = colorSpaceCodeFromSetting(s.colorSpace);

    assets::CookedTextureData cooked{};
    if (ext == ".ktx2") {
        if (!cookKtx2BytesToTexture(rawBytes, record.guid, record.logicalPath, cs, s.compressBC,
                                    cooked, outError)) {
            return false;
        }
    } else if (ext == ".hdr") {
        int w = 0;
        int h = 0;
        int comp = 0;
        float* hdrPixels = stbi_loadf_from_memory(
            rawBytes.data(), static_cast<int>(rawBytes.size()), &w, &h, &comp, 4);
        if (hdrPixels == nullptr || w <= 0 || h <= 0) {
            if (outError != nullptr) {
                *outError = "stbi_loadf_from_memory failed on HDR texture: " + record.logicalPath;
            }
            return false;
        }
        cooked.guid = record.guid;
        cooked.name = record.logicalPath;
        cooked.format = rhi::TextureFormat::RGBA16F;
        cooked.colorSpace = 1u;
        cooked.baseWidth = static_cast<std::uint32_t>(w);
        cooked.baseHeight = static_cast<std::uint32_t>(h);

        std::vector<float> curFloat(hdrPixels, hdrPixels + static_cast<std::size_t>(w) *
                                                               static_cast<std::size_t>(h) * 4u);
        stbi_image_free(hdrPixels);

        std::uint32_t curW = cooked.baseWidth;
        std::uint32_t curH = cooked.baseHeight;
        const std::uint32_t mipLevels =
            s.generateMipmaps
                ? (1u + static_cast<std::uint32_t>(std::floor(std::log2(std::max(curW, curH)))))
                : 1u;
        for (std::uint32_t level = 0; level < mipLevels; ++level) {
            assets::CookedTextureMip mip{};
            mip.width = curW;
            mip.height = curH;
            mip.bytes.resize(static_cast<std::size_t>(curW) * curH * 8u);
            for (std::size_t i = 0; i < static_cast<std::size_t>(curW) * curH * 4u; ++i) {
                const std::uint16_t halfBits = float32ToFloat16Bits(curFloat[i]);
                mip.bytes[i * 2] = static_cast<std::uint8_t>(halfBits & 0xFFu);
                mip.bytes[i * 2 + 1] =
                    static_cast<std::uint8_t>((static_cast<unsigned int>(halfBits) >> 8u) & 0xFFu);
            }
            cooked.mips.push_back(std::move(mip));

            if (level + 1u < mipLevels) {
                const std::uint32_t nextW = std::max(1u, curW >> 1u);
                const std::uint32_t nextH = std::max(1u, curH >> 1u);
                std::vector<float> nextFloat(static_cast<std::size_t>(nextW) * nextH * 4u, 0.0f);
                for (std::uint32_t y = 0; y < nextH; ++y) {
                    for (std::uint32_t x = 0; x < nextW; ++x) {
                        const std::uint32_t x0 = std::min(x * 2u, curW - 1u);
                        const std::uint32_t x1 = std::min(x * 2u + 1u, curW - 1u);
                        const std::uint32_t y0 = std::min(y * 2u, curH - 1u);
                        const std::uint32_t y1 = std::min(y * 2u + 1u, curH - 1u);
                        for (std::size_t c = 0; c < 4u; ++c) {
                            nextFloat[(static_cast<std::size_t>(y) * nextW + x) * 4u + c] =
                                0.25f *
                                (curFloat[(static_cast<std::size_t>(y0) * curW + x0) * 4u + c] +
                                 curFloat[(static_cast<std::size_t>(y0) * curW + x1) * 4u + c] +
                                 curFloat[(static_cast<std::size_t>(y1) * curW + x0) * 4u + c] +
                                 curFloat[(static_cast<std::size_t>(y1) * curW + x1) * 4u + c]);
                        }
                    }
                }
                curFloat = std::move(nextFloat);
                curW = nextW;
                curH = nextH;
            }
        }
    } else {
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        std::vector<std::uint8_t> rgba;

        if (ext == ".tga") {
            // The strict decoder is authoritative for the variant it supports
            // (uncompressed 32-bit true colour): a lying or truncated header of
            // that variant fails the cook instead of being retried by stb_image
            // (M1-12). Other TGA variants (RLE, 24-bit) go to stb_image.
            const bool strictVariant =
                rawBytes.size() >= 18u && rawBytes[2] == 2u && rawBytes[16] == 32u;
            TgaImage tga{};
            std::string tgaErr;
            if (decodeTga(rawBytes.data(), rawBytes.size(), tga, tgaErr)) {
                width = tga.width;
                height = tga.height;
                rgba = std::move(tga.pixels);
            } else if (strictVariant || rawBytes.size() < 18u) {
                if (outError != nullptr) {
                    *outError = "TGA rejected (" + tgaErr + "): " + record.logicalPath;
                }
                return false;
            }
        }
        if (rgba.empty()) {
            int w = 0;
            int h = 0;
            int comp = 0;
            stbi_uc* pixels = stbi_load_from_memory(
                rawBytes.data(), static_cast<int>(rawBytes.size()), &w, &h, &comp, 4);
            if (pixels == nullptr || w <= 0 || h <= 0) {
                if (outError != nullptr) {
                    *outError = "Failed to decode source image: " + record.logicalPath;
                }
                return false;
            }
            width = static_cast<std::uint32_t>(w);
            height = static_cast<std::uint32_t>(h);
            rgba.assign(pixels,
                        pixels + static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4u);
            stbi_image_free(pixels);
        }

        cooked =
            assets::buildCookedTextureFromRgba8(record.guid, record.logicalPath, rgba.data(), width,
                                                height, cs, s.compressBC, s.generateMipmaps);
    }

    outBytes = cooked.serialize();
    return true;
}

// ===========================================================================
// 3. Material Cooker (.mat / .material -> .gemat)
// ===========================================================================

bool cookMaterialRecord(const assets::AssetDatabase& db, const assets::AssetRecord& record,
                        std::vector<std::uint8_t>& outBytes, std::string* outError)
{
    std::string text;
    if (!readFileText(record.absoluteSourcePath, text, outError, kMaxTextSourceBytes)) {
        return false;
    }

    assets::CookedMaterialData mat{};
    mat.guid = record.guid;
    mat.name = std::filesystem::path(record.logicalPath).stem().string();

    auto bindRef = [&](std::string_view val, assets::AssetGuid& outGuid, std::string& outPath) {
        val = trimView(val);
        if (val.empty()) {
            return;
        }
        if (const assets::AssetRecord* target = resolveReferenceInDb(db, record, val)) {
            outGuid = target->guid;
            outPath = target->logicalPath;
        } else {
            outGuid = assets::AssetGuid::parse(val);
            outPath = assets::AssetDatabase::normalizeLogicalPath(val);
        }
    };

    std::size_t lineStart = 0;
    std::size_t lineNum = 0;
    while (lineStart <= text.size()) {
        ++lineNum;
        const std::size_t lineEnd = text.find('\n', lineStart);
        std::string_view line = (lineEnd == std::string_view::npos)
                                    ? std::string_view(text).substr(lineStart)
                                    : std::string_view(text).substr(lineStart, lineEnd - lineStart);
        line = trimView(line);
        if (!line.empty() && line.front() != '#') {
            const std::size_t eq = line.find('=');
            if (eq == std::string_view::npos) {
                if (outError != nullptr) {
                    *outError = "Malformed material line " + std::to_string(lineNum);
                }
                return false;
            }
            const std::string key = toLowerAscii(trimView(line.substr(0, eq)));
            const std::string_view val = trimView(line.substr(eq + 1));

            if (key == "name") {
                mat.name = std::string(val);
            } else if (key == "base_color" || key == "base_color_factor") {
                float c[4]{};
                if (!parseFloats(val, 4, c)) {
                    if (outError != nullptr) {
                        *outError =
                            "Invalid base_color RGBA floats on line " + std::to_string(lineNum);
                    }
                    return false;
                }
                mat.baseColorFactor = glm::vec4(c[0], c[1], c[2], c[3]);
            } else if (key == "metallic" || key == "metallic_factor") {
                if (!parseFloats(val, 1, &mat.metallicFactor)) {
                    return false;
                }
            } else if (key == "roughness" || key == "roughness_factor") {
                if (!parseFloats(val, 1, &mat.roughnessFactor)) {
                    return false;
                }
            } else if (key == "normal_scale") {
                if (!parseFloats(val, 1, &mat.normalScale)) {
                    return false;
                }
            } else if (key == "occlusion_strength") {
                if (!parseFloats(val, 1, &mat.occlusionStrength)) {
                    return false;
                }
            } else if (key == "emissive" || key == "emissive_factor") {
                float e[3]{};
                if (!parseFloats(val, 3, e)) {
                    return false;
                }
                mat.emissiveFactor = glm::vec3(e[0], e[1], e[2]);
            } else if (key == "alpha_mode") {
                const std::string am = toLowerAscii(val);
                if (am == "opaque") {
                    mat.alphaMode = 0u;
                } else if (am == "mask") {
                    mat.alphaMode = 1u;
                } else if (am == "blend") {
                    mat.alphaMode = 2u;
                } else {
                    if (outError != nullptr) {
                        *outError = "Unknown alpha_mode '" + am + "'";
                    }
                    return false;
                }
            } else if (key == "alpha_cutoff") {
                if (!parseFloats(val, 1, &mat.alphaCutoff)) {
                    return false;
                }
            } else if (key == "double_sided") {
                if (!parseBoolValue(val, mat.doubleSided)) {
                    return false;
                }
            } else if (key == "unlit") {
                if (!parseBoolValue(val, mat.unlit)) {
                    return false;
                }
            } else if (key == "base_color_texture" || key == "albedo_texture") {
                bindRef(val, mat.baseColorTexGuid, mat.baseColorTexPath);
            } else if (key == "metallic_roughness_texture") {
                bindRef(val, mat.metallicRoughnessTexGuid, mat.metallicRoughnessTexPath);
            } else if (key == "normal_texture") {
                bindRef(val, mat.normalTexGuid, mat.normalTexPath);
            } else if (key == "occlusion_texture" || key == "ao_texture") {
                bindRef(val, mat.occlusionTexGuid, mat.occlusionTexPath);
            } else if (key == "emissive_texture") {
                bindRef(val, mat.emissiveTexGuid, mat.emissiveTexPath);
            } else if (key == "shader") {
                bindRef(val, mat.shaderGuid, mat.shaderPath);
            }
        }
        if (lineEnd == std::string_view::npos) {
            break;
        }
        lineStart = lineEnd + 1;
    }

    outBytes = mat.serialize();
    return true;
}

// ===========================================================================
// 4. Shader Cooker (.vert / .frag / .comp / .glsl / .shader -> .geshader)
// ===========================================================================

bool expandShaderIncludes(const std::filesystem::path& sourceRoot,
                          const std::filesystem::path& currentFile,
                          std::vector<std::filesystem::path>& includeStack,
                          std::string& outExpanded, std::string* outError)
{
    if (includeStack.size() > 16u) {
        if (outError != nullptr) {
            *outError = "Shader #include depth exceeded 16 in " + currentFile.string();
        }
        return false;
    }
    std::error_code ec;
    const std::filesystem::path canonRoot = std::filesystem::weakly_canonical(sourceRoot, ec);
    const std::filesystem::path canonCur = std::filesystem::weakly_canonical(currentFile, ec);

    // Ensure `canonCur` resides within `canonRoot`: the relative path must not
    // climb out through a leading "..". Compare the first path element, not
    // the native string: that is a std::wstring on Windows, and a file whose
    // name merely starts with two dots is still inside the root.
    const std::filesystem::path relCheck = std::filesystem::relative(canonCur, canonRoot, ec);
    if (ec || relCheck.empty() || *relCheck.begin() == "..") {
        if (outError != nullptr) {
            *outError = "Shader #include escapes source root: " + currentFile.string();
        }
        return false;
    }

    for (const auto& prev : includeStack) {
        if (prev == canonCur) {
            if (outError != nullptr) {
                *outError = "Shader #include cycle detected at " + canonCur.string();
            }
            return false;
        }
    }

    std::string raw;
    if (!readFileText(canonCur, raw, outError, kMaxShaderSourceBytes)) {
        return false;
    }

    includeStack.push_back(canonCur);
    std::ostringstream oss;

    std::size_t lineStart = 0;
    while (lineStart <= raw.size()) {
        const std::size_t lineEnd = raw.find('\n', lineStart);
        std::string_view line = (lineEnd == std::string_view::npos)
                                    ? std::string_view(raw).substr(lineStart)
                                    : std::string_view(raw).substr(lineStart, lineEnd - lineStart);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        const std::string_view trimmed = trimView(line);
        if (trimmed.starts_with("#include")) {
            const std::size_t q1 = trimmed.find('"');
            const std::size_t q2 =
                (q1 != std::string_view::npos) ? trimmed.find('"', q1 + 1) : std::string_view::npos;
            if (q1 == std::string_view::npos || q2 == std::string_view::npos || q2 <= q1 + 1) {
                if (outError != nullptr) {
                    *outError = "Malformed #include directive in " + currentFile.string();
                }
                return false;
            }
            const std::string incTarget(trimmed.substr(q1 + 1, q2 - q1 - 1));
            std::filesystem::path candidate = canonCur.parent_path() / incTarget;
            if (!std::filesystem::exists(candidate, ec)) {
                candidate = canonRoot / incTarget;
            }
            if (!std::filesystem::exists(candidate, ec)) {
                if (outError != nullptr) {
                    *outError =
                        "Missing shader #include '" + incTarget + "' in " + currentFile.string();
                }
                return false;
            }
            std::string subExpanded;
            if (!expandShaderIncludes(sourceRoot, candidate, includeStack, subExpanded, outError)) {
                return false;
            }
            oss << subExpanded;
            if (!subExpanded.empty() && subExpanded.back() != '\n') {
                oss << '\n';
            }
        } else {
            oss << line << '\n';
        }
        if (lineEnd == std::string_view::npos) {
            break;
        }
        lineStart = lineEnd + 1;
    }

    includeStack.pop_back();
    outExpanded = oss.str();
    return true;
}

std::string injectDefinesIntoGlsl(std::string_view expandedGlsl,
                                  const std::map<std::string, std::string>& defines)
{
    if (defines.empty() || expandedGlsl.empty()) {
        return std::string(expandedGlsl);
    }

    std::ostringstream defBlock;
    for (const auto& [k, v] : defines) {
        defBlock << "#define " << k << ' ' << v << '\n';
    }

    const std::string_view trimmed = trimView(expandedGlsl);
    if (trimmed.starts_with("#version")) {
        const std::size_t firstNl = expandedGlsl.find('\n');
        if (firstNl != std::string_view::npos) {
            std::string out(expandedGlsl.substr(0, firstNl + 1));
            out += defBlock.str();
            out.append(expandedGlsl.substr(firstNl + 1));
            return out;
        }
    }
    return defBlock.str() + std::string(expandedGlsl);
}

std::map<std::string, std::string> parsePermutationSpec(std::string_view spec,
                                                        std::string& outCanonicalKey)
{
    std::map<std::string, std::string> defs;
    for (const std::string_view tok : splitTokens(spec, ',')) {
        const std::size_t eq = tok.find('=');
        if (eq == std::string_view::npos) {
            defs[std::string(tok)] = "1";
        } else {
            defs[std::string(trimView(tok.substr(0, eq)))] =
                std::string(trimView(tok.substr(eq + 1)));
        }
    }
    std::ostringstream oss;
    for (const auto& [k, v] : defs) {
        oss << k << '=' << v << ';';
    }
    outCanonicalKey = oss.str();
    return defs;
}

bool cookShaderRecord(const assets::AssetDatabase& db, const assets::AssetRecord& record,
                      std::vector<std::uint8_t>& outBytes, std::string* outError)
{
    const std::string ext = toLowerAscii(record.absoluteSourcePath.extension().string());
    const auto& s = record.meta.importSettings;

    std::filesystem::path vertFile;
    std::filesystem::path fragFile;
    std::filesystem::path compFile;
    std::vector<std::string> permSpecs = s.permutations;

    if (ext == ".shader") {
        std::string manifestText;
        if (!readFileText(record.absoluteSourcePath, manifestText, outError,
                          kMaxShaderSourceBytes)) {
            return false;
        }
        std::size_t lineStart = 0;
        while (lineStart <= manifestText.size()) {
            const std::size_t lineEnd = manifestText.find('\n', lineStart);
            std::string_view line =
                (lineEnd == std::string_view::npos)
                    ? std::string_view(manifestText).substr(lineStart)
                    : std::string_view(manifestText).substr(lineStart, lineEnd - lineStart);
            line = trimView(line);
            if (!line.empty() && line.front() != '#') {
                const std::size_t eq = line.find('=');
                if (eq != std::string_view::npos) {
                    const std::string key = toLowerAscii(trimView(line.substr(0, eq)));
                    const std::string_view val = trimView(line.substr(eq + 1));
                    if (key == "vertex") {
                        if (const auto* r = resolveReferenceInDb(db, record, val)) {
                            vertFile = r->absoluteSourcePath;
                        } else {
                            vertFile = record.absoluteSourcePath.parent_path() / val;
                        }
                    } else if (key == "fragment") {
                        if (const auto* r = resolveReferenceInDb(db, record, val)) {
                            fragFile = r->absoluteSourcePath;
                        } else {
                            fragFile = record.absoluteSourcePath.parent_path() / val;
                        }
                    } else if (key == "compute") {
                        if (const auto* r = resolveReferenceInDb(db, record, val)) {
                            compFile = r->absoluteSourcePath;
                        } else {
                            compFile = record.absoluteSourcePath.parent_path() / val;
                        }
                    } else if (key == "permutations") {
                        for (const auto p : splitTokens(val, ';')) {
                            permSpecs.emplace_back(p);
                        }
                    }
                }
            }
            if (lineEnd == std::string_view::npos) {
                break;
            }
            lineStart = lineEnd + 1;
        }
    } else if (ext == ".comp" || s.shaderStage == "compute") {
        compFile = record.absoluteSourcePath;
    } else if (ext == ".vert" || s.shaderStage == "vertex") {
        vertFile = record.absoluteSourcePath;
        if (!s.companionStagePath.empty()) {
            if (const auto* comp = resolveReferenceInDb(db, record, s.companionStagePath)) {
                fragFile = comp->absoluteSourcePath;
            }
        } else {
            std::filesystem::path autoFrag = record.absoluteSourcePath;
            autoFrag.replace_extension(".frag");
            std::error_code ec;
            if (std::filesystem::exists(autoFrag, ec)) {
                fragFile = autoFrag;
            }
        }
    } else if (ext == ".frag" || s.shaderStage == "fragment") {
        fragFile = record.absoluteSourcePath;
        if (!s.companionStagePath.empty()) {
            if (const auto* comp = resolveReferenceInDb(db, record, s.companionStagePath)) {
                vertFile = comp->absoluteSourcePath;
            }
        }
    } else {
        // Standalone `.glsl` include module: preprocess & store cleanly in vertexSource slot
        vertFile = record.absoluteSourcePath;
    }

    std::string baseVert;
    std::string baseFrag;
    std::string baseComp;
    std::vector<std::filesystem::path> stack;

    if (!vertFile.empty()) {
        if (!expandShaderIncludes(db.sourceRoot(), vertFile, stack, baseVert, outError)) {
            return false;
        }
    }
    if (!fragFile.empty()) {
        stack.clear();
        if (!expandShaderIncludes(db.sourceRoot(), fragFile, stack, baseFrag, outError)) {
            return false;
        }
    }
    if (!compFile.empty()) {
        stack.clear();
        if (!expandShaderIncludes(db.sourceRoot(), compFile, stack, baseComp, outError)) {
            return false;
        }
    }

    assets::CookedShaderData cooked{};
    cooked.guid = record.guid;
    cooked.name = record.logicalPath;
    cooked.isCompute = !compFile.empty();

    std::map<std::string, std::map<std::string, std::string>> uniquePermutations;
    uniquePermutations[""] = {}; // Always bake default base variant
    for (const std::string& spec : permSpecs) {
        std::string canonKey;
        auto defs = parsePermutationSpec(spec, canonKey);
        uniquePermutations[canonKey] = std::move(defs);
    }

    for (const auto& [canonKey, defs] : uniquePermutations) {
        assets::CookedShaderPermutation perm{};
        perm.permutationKey = canonKey;
        perm.vertexSource = injectDefinesIntoGlsl(baseVert, defs);
        perm.fragmentSource = injectDefinesIntoGlsl(baseFrag, defs);
        perm.computeSource = injectDefinesIntoGlsl(baseComp, defs);

        assets::Sha256Hasher h;
        h.update(perm.permutationKey);
        h.update("|V:");
        h.update(perm.vertexSource);
        h.update("|F:");
        h.update(perm.fragmentSource);
        h.update("|C:");
        h.update(perm.computeSource);
        perm.stageHash = h.finalize();

        cooked.permutations.push_back(std::move(perm));
    }

    outBytes = cooked.serialize();
    return true;
}

// ===========================================================================
// 5. Audio Cooker (.wav -> .geaudio)
// ===========================================================================

bool cookAudioRecord(const assets::AssetRecord& record, std::vector<std::uint8_t>& outBytes,
                     std::string* outError)
{
    std::vector<std::uint8_t> wavBytes;
    if (!readFileBytes(record.absoluteSourcePath, wavBytes, outError)) {
        return false;
    }

    const auto& s = record.meta.importSettings;
    assets::CookedAudioData cooked{};
    if (!assets::decodeWavToCookedAudio(wavBytes, record.guid, record.logicalPath, s.audioStream,
                                        s.audioNormalize, s.audioLoop, cooked, outError)) {
        return false;
    }

    outBytes = cooked.serialize();
    return true;
}

// ===========================================================================
// 6. Scene Cooker (.gltf / .glb / .scene -> .gescene)
// ===========================================================================

// ===========================================================================
// M4-06 helpers: cooked geometry lookup, glTF custom properties, bake hooks
// ===========================================================================

// Reads a previously cooked artifact through the database's cook cache. Assets
// are cooked in dependency order, so a level's meshes and models are present.
bool loadCookedFromCache(const assets::AssetDatabase& db, const assets::AssetGuid& guid,
                         assets::AssetType type, std::vector<std::uint8_t>& outBytes,
                         std::string* outError)
{
    const assets::CookCacheEntry* entry = db.cookCache().findEntry(guid);
    if (entry == nullptr || entry->assetType != type || db.cookCache().cacheRoot().empty()) {
        if (outError != nullptr) {
            *outError = std::string(assets::assetTypeToString(type)) + " " + guid.toString() +
                        " is not cooked yet (cook it before the assets that reference it)";
        }
        return false;
    }
    return readFileBytes(db.cookCache().cacheRoot() / entry->cookedRelativePath, outBytes,
                         outError);
}

// LOD0 triangles of a cooked mesh with submesh base vertices applied.
void gatherMeshTriangles(const assets::CookedMeshData& mesh, std::vector<glm::vec3>& outPositions,
                         std::vector<std::uint32_t>& outIndices)
{
    outPositions.clear();
    outIndices.clear();
    if (mesh.lods.empty()) {
        return;
    }
    const assets::CookedMeshLod& lod = mesh.lods.front();
    outPositions.reserve(lod.vertices.size());
    for (const assets::CookedVertex& v : lod.vertices) {
        outPositions.push_back(v.position);
    }
    const auto vcount = static_cast<std::int64_t>(lod.vertices.size());
    const auto emit = [&](std::uint32_t first, std::uint32_t count, std::int32_t baseVertex) {
        for (std::uint32_t i = 0; i < count && first + i < lod.indices.size(); ++i) {
            const std::int64_t idx = static_cast<std::int64_t>(lod.indices[first + i]) + baseVertex;
            outIndices.push_back(idx >= 0 && idx < vcount ? static_cast<std::uint32_t>(idx) : 0u);
        }
    };
    if (lod.subMeshes.empty()) {
        emit(0, static_cast<std::uint32_t>(lod.indices.size()), 0);
    } else {
        for (const assets::CookedSubMesh& sm : lod.subMeshes) {
            emit(sm.firstIndex, sm.indexCount, sm.baseVertex);
        }
    }
    outIndices.resize(outIndices.size() - outIndices.size() % 3u);
}

// Captures node `extras` objects while fastgltf parses (M4-06).
struct GltfExtrasCapture {
    std::unordered_map<std::size_t, std::string> nodeExtras;
};

void captureGltfExtras(simdjson::dom::object* extras, std::size_t objectIndex,
                       fastgltf::Category objectType, void* userPointer)
{
    if (extras == nullptr || userPointer == nullptr || objectType != fastgltf::Category::Nodes) {
        return;
    }
    auto* capture = static_cast<GltfExtrasCapture*>(userPointer);
    capture->nodeExtras[objectIndex] = simdjson::to_string(*extras);
}

// Parsed `ge_*` custom properties of one glTF node.
struct GeNodeProperties {
    json::Value components = json::Value::object(); // type -> properties
    std::string prefabRef;
    bool hasCollider = false;
    ColliderShape colliderShape = ColliderShape::Box;
    std::uint32_t colliderLayer = 0;
    bool colliderTrigger = false;
    bool colliderStatic = true;
    std::uint8_t navArea = 0; // 0 none, 1 walkable, 2 obstacle
    std::uint32_t navAreaId = 0;
    bool hidden = false;
};

bool parseBoolish(const json::Value& v, bool& out)
{
    if (v.isBool()) {
        out = v.asBool();
        return true;
    }
    std::int64_t i = 0;
    if (v.getInt64(i)) { // Blender stores booleans as ints in older versions
        out = i != 0;
        return true;
    }
    if (v.isString()) {
        const std::string s = toLowerAscii(v.asString());
        if (s == "true" || s == "1" || s == "yes") {
            out = true;
            return true;
        }
        if (s == "false" || s == "0" || s == "no") {
            out = false;
            return true;
        }
    }
    return false;
}

bool parseGeNodeProperties(const std::string& extrasJson, const std::string& nodeName,
                           GeNodeProperties& out, std::vector<std::string>& warnings,
                           std::string* outError)
{
    const auto fail = [&](const std::string& what) {
        if (outError != nullptr) {
            *outError = "glTF node '" + nodeName + "': " + what;
        }
        return false;
    };
    json::Value extras;
    std::string err;
    if (!json::parse(extrasJson, extras, &err) || !extras.isObject()) {
        return fail("extras are not a JSON object (" + err + ")");
    }
    for (const auto& [key, value] : extras.members()) {
        if (!key.starts_with("ge_")) {
            continue; // artists' own properties
        }
        if (key == "ge_components") {
            json::Value comps = value;
            if (value.isString()) { // JSON text typed into a Blender string property
                if (!json::parse(value.asString(), comps, &err)) {
                    return fail("ge_components is not valid JSON: " + err);
                }
            }
            if (!comps.isObject()) {
                return fail("ge_components must be an object of component -> properties");
            }
            for (const auto& [type, props] : comps.members()) {
                out.components.set(type, props);
            }
        } else if (key == "ge_prefab") {
            if (!value.isString()) {
                return fail("ge_prefab must be a GUID or asset path string");
            }
            out.prefabRef = value.asString();
        } else if (key == "ge_collider") {
            if (!value.isString()) {
                return fail("ge_collider must be a string");
            }
            const std::string s = toLowerAscii(value.asString());
            out.hasCollider = s != "none" && !s.empty();
            if (s == "box") {
                out.colliderShape = ColliderShape::Box;
            } else if (s == "sphere") {
                out.colliderShape = ColliderShape::Sphere;
            } else if (s == "capsule") {
                out.colliderShape = ColliderShape::Capsule;
            } else if (s == "convex" || s == "convex_hull") {
                out.colliderShape = ColliderShape::ConvexHull;
            } else if (s == "mesh" || s == "triangle_mesh") {
                out.colliderShape = ColliderShape::TriangleMesh;
            } else if (out.hasCollider) {
                return fail("unknown ge_collider '" + value.asString() +
                            "' (box, sphere, capsule, convex, mesh, none)");
            }
        } else if (key == "ge_collider_layer") {
            if (!value.getUInt32(out.colliderLayer)) {
                return fail("ge_collider_layer must be a non-negative integer");
            }
        } else if (key == "ge_collider_trigger") {
            if (!parseBoolish(value, out.colliderTrigger)) {
                return fail("ge_collider_trigger must be a boolean");
            }
        } else if (key == "ge_static") {
            if (!parseBoolish(value, out.colliderStatic)) {
                return fail("ge_static must be a boolean");
            }
        } else if (key == "ge_nav") {
            if (!value.isString()) {
                return fail("ge_nav must be a string");
            }
            const std::string s = toLowerAscii(value.asString());
            if (s == "walkable") {
                out.navArea = 1;
            } else if (s == "obstacle") {
                out.navArea = 2;
            } else if (s == "ignore" || s == "none" || s.empty()) {
                out.navArea = 0;
            } else {
                return fail("unknown ge_nav '" + value.asString() +
                            "' (walkable, obstacle, ignore)");
            }
        } else if (key == "ge_nav_area") {
            if (!value.getUInt32(out.navAreaId) || out.navAreaId > 63u) {
                return fail("ge_nav_area must be an integer in 0..63");
            }
        } else if (key == "ge_hidden") {
            if (!parseBoolish(value, out.hidden)) {
                return fail("ge_hidden must be a boolean");
            }
        } else {
            std::string warning = "glTF node '";
            warning.append(nodeName)
                .append("': unknown property '")
                .append(key)
                .append("' ignored");
            warnings.push_back(std::move(warning));
        }
    }
    return true;
}

// Encodes JSON component properties through the reflection registry.
bool encodeJsonComponents(const json::Value& components, const std::string& where,
                          ECSManager& scratchEcs, Scene& scratch,
                          std::vector<assets::CookedComponentRecord>& out, std::string* outError)
{
    const scene::ComponentRegistry& registry = scene::defaultComponentRegistry();
    std::vector<std::pair<std::string, json::Value>> sorted(components.members().begin(),
                                                            components.members().end());
    std::sort(sorted.begin(), sorted.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
    for (const auto& [type, props] : sorted) {
        const scene::ComponentTypeInfo* info = registry.find(type);
        if (info == nullptr || !info->serializable || type == "Transform" || type == "Name") {
            if (outError != nullptr) {
                *outError = std::string(where)
                                .append(": component '")
                                .append(type)
                                .append("' is unknown or cannot be set from custom properties");
            }
            return false;
        }
        const Entity e = scratch.createEntity();
        void* c = info->add(scratchEcs, e);
        std::string err;
        const bool ok = scene::componentFromJson(*info, props, c, true, &err);
        if (ok) {
            out.push_back(scene::encodeCookedComponent(*info, c));
        }
        scratch.destroyEntity(e);
        if (!ok) {
            if (outError != nullptr) {
                *outError = std::string(where).append(": ").append(err);
            }
            return false;
        }
    }
    return true;
}

glm::dmat4 nodeLocalMatrix(const assets::CookedSceneNode& n)
{
    return glm::translate(glm::dmat4(1.0), n.translation) * glm::dmat4(glm::mat4_cast(n.rotation)) *
           glm::scale(glm::dmat4(1.0), glm::dvec3(n.scale));
}

// Bakes the glTF-authored collision and navigation data of a cooked model.
bool bakeModelAuthoring(const assets::AssetDatabase& db, const assets::AssetRecord& record,
                        assets::CookedSceneData& scene,
                        const std::vector<std::size_t>& cookedToGltf,
                        const GltfExtrasCapture& capture, std::string* outError)
{
    auto& hooks = BakeHookRegistry::instance();
    const auto collisionHook = hooks.collisionHook();
    const auto navHook = hooks.navMeshHook();
    ECSManager scratchEcs;
    Scene scratch(scratchEcs);
    std::vector<std::string> warnings;

    std::vector<glm::dmat4> world(scene.nodes.size(), glm::dmat4(1.0));
    std::vector<glm::vec3> navVerts;
    std::vector<std::uint32_t> navIdx;
    std::vector<std::uint8_t> navAreas;
    bool anyAuthoring = false;

    for (std::size_t i = 0; i < scene.nodes.size(); ++i) {
        assets::CookedSceneNode& node = scene.nodes[i];
        const glm::dmat4 local = nodeLocalMatrix(node);
        world[i] = node.parentIndex >= 0 ? world[static_cast<std::size_t>(node.parentIndex)] * local
                                         : local;
        const auto ex = capture.nodeExtras.find(cookedToGltf[i]);
        if (ex == capture.nodeExtras.end()) {
            continue;
        }
        GeNodeProperties props;
        if (!parseGeNodeProperties(ex->second, node.name, props, warnings, outError)) {
            return false;
        }
        anyAuthoring = true;
        const std::string where = record.logicalPath + " node '" + node.name + "'";
        if (!encodeJsonComponents(props.components, where, scratchEcs, scratch, node.components,
                                  outError)) {
            return false;
        }
        if (!props.prefabRef.empty()) {
            const assets::AssetRecord* pr = resolveReferenceInDb(db, record, props.prefabRef);
            if (pr == nullptr || pr->meta.assetType != assets::AssetType::Prefab) {
                if (outError != nullptr) {
                    *outError =
                        where + ": ge_prefab '" + props.prefabRef + "' is not a prefab asset";
                }
                return false;
            }
            node.prefabGuid = pr->guid;
        }
        node.editorOnly = props.hidden;
        node.navArea = props.navArea;
        node.navAreaId = props.navAreaId;

        std::vector<glm::vec3> positions;
        std::vector<std::uint32_t> indices;
        if (node.embeddedMeshIndex >= 0) {
            gatherMeshTriangles(
                scene.embeddedMeshes[static_cast<std::size_t>(node.embeddedMeshIndex)], positions,
                indices);
        }
        if (props.hasCollider) {
            CollisionBakeInput in;
            in.sourceName = where;
            in.shape = props.colliderShape;
            in.layer = props.colliderLayer;
            in.isStatic = props.colliderStatic;
            in.isTrigger = props.colliderTrigger;
            in.positions = positions;
            in.indices = indices;
            assets::CookedCollisionShape shape;
            if (!collisionHook->bake(in, shape, outError)) {
                return false;
            }
            shape.sourceIndex = static_cast<std::int32_t>(i);
            node.collisionShapeIndex = static_cast<std::int32_t>(scene.collisionShapes.size());
            scene.collisionShapes.push_back(std::move(shape));
        }
        if (props.navArea != 0u && !indices.empty()) {
            const auto base = static_cast<std::uint32_t>(navVerts.size());
            for (const glm::vec3& p : positions) {
                navVerts.push_back(glm::vec3(world[i] * glm::dvec4(glm::dvec3(p), 1.0)));
            }
            for (const std::uint32_t idx : indices) {
                navIdx.push_back(base + idx);
            }
            const std::uint8_t area =
                props.navArea == 1u ? static_cast<std::uint8_t>(std::max(1u, props.navAreaId)) : 0u;
            navAreas.insert(navAreas.end(), indices.size() / 3u, area);
        }
    }
    for (const std::string& w : warnings) {
        GE_LOG_WARN("gecook: " << w);
    }
    if (!navIdx.empty()) {
        NavBakeInput in;
        in.sourceName = record.logicalPath;
        in.vertices = navVerts;
        in.indices = navIdx;
        in.triangleAreas = navAreas;
        if (!navHook->bake(in, scene.navSource, outError)) {
            return false;
        }
    }
    if (anyAuthoring) {
        scene.bakeProvenance.collisionHook = std::string(collisionHook->name());
        scene.bakeProvenance.collisionHookVersion = collisionHook->version();
        scene.bakeProvenance.navHook = std::string(navHook->name());
        scene.bakeProvenance.navHookVersion = navHook->version();
    }
    return true;
}

// Bakes collision shapes for Collider components and the nav-mesh input for
// NavArea entities and placed models of a level (M4-06). Updates the live
// colliders' baked references before the scene is flattened.
bool bakeLevelCollisionAndNav(const assets::AssetDatabase& db, Scene& scene,
                              const scene::ComponentRegistry& registry,
                              assets::CookedLevelData& level, std::string* outError)
{
    (void)registry;
    auto& hooks = BakeHookRegistry::instance();
    const auto collisionHook = hooks.collisionHook();
    const auto navHook = hooks.navMeshHook();
    ECSManager& ecs = scene.ecs();
    scene.updateTransforms();

    std::map<IdPath, Entity> byPath;
    for (std::size_t slot = 0; slot < ecs.capacity(); ++slot) {
        const Entity e = ecs.findEntity(static_cast<EntityIndex>(slot));
        if (!e.isValid() || ecs.hasComponent<TransientComponent>(e)) {
            continue;
        }
        if (const SceneEntityId* id = ecs.tryGetComponent<SceneEntityId>(e)) {
            byPath.emplace(id->path, e);
        }
    }

    std::map<assets::AssetGuid, assets::CookedMeshData> meshCache;
    const auto meshFor = [&](const assets::AssetGuid& g,
                             std::string* err) -> const assets::CookedMeshData* {
        if (const auto it = meshCache.find(g); it != meshCache.end()) {
            return &it->second;
        }
        std::vector<std::uint8_t> bytes;
        assets::CookedMeshData mesh;
        if (!loadCookedFromCache(db, g, assets::AssetType::Mesh, bytes, err) ||
            !assets::CookedMeshData::deserialize(bytes, mesh, err)) {
            return nullptr;
        }
        return &meshCache.emplace(g, std::move(mesh)).first->second;
    };
    const auto toWorld = [&](Entity e, const glm::vec3& local) {
        const glm::mat3 rs(scene.worldMatrix(e));
        return glm::vec3(scene.worldPosition(e) + glm::dvec3(rs * local));
    };

    std::vector<glm::vec3> navVerts;
    std::vector<std::uint32_t> navIdx;
    std::vector<std::uint8_t> navAreas;
    bool any = false;

    for (const auto& [path, e] : byPath) {
        const std::string where = "entity " + scene::idPathToString(path);
        const auto* mr = ecs.tryGetComponent<MeshRendererComponent>(e);
        std::vector<glm::vec3> positions;
        std::vector<std::uint32_t> indices;
        bool geometryLoaded = false;
        const auto loadGeometry = [&](std::string* err) -> bool {
            if (geometryLoaded) {
                return true;
            }
            if (mr == nullptr || !mr->mesh.valid()) {
                if (err != nullptr) {
                    *err = where + ": needs a MeshRenderer mesh for its geometry";
                }
                return false;
            }
            const assets::CookedMeshData* mesh = meshFor(mr->mesh, err);
            if (mesh == nullptr) {
                return false;
            }
            gatherMeshTriangles(*mesh, positions, indices);
            geometryLoaded = true;
            return true;
        };

        if (auto* col = ecs.tryGetComponent<ColliderComponent>(e)) {
            any = true;
            CollisionBakeInput in;
            in.sourceName = where;
            in.shape = col->shape;
            in.center = col->center;
            in.halfExtents = col->halfExtents;
            in.radius = col->radius;
            in.halfHeight = col->halfHeight;
            in.layer = col->layer;
            in.isStatic = col->isStatic;
            in.isTrigger = col->isTrigger;
            // Authored primitives keep their editor values; hulls and meshes
            // are built from the entity's render geometry.
            if (col->shape == ColliderShape::ConvexHull ||
                col->shape == ColliderShape::TriangleMesh) {
                std::string err;
                if (!loadGeometry(&err)) {
                    if (outError != nullptr) {
                        *outError = err;
                    }
                    return false;
                }
                in.positions = positions;
                in.indices = indices;
            }
            assets::CookedCollisionShape shape;
            if (!collisionHook->bake(in, shape, outError)) {
                return false;
            }
            shape.sourceIndex = -1; // patched to the table index after flattening
            col->bakedSource = level.guid;
            col->bakedShapeIndex = static_cast<std::int32_t>(level.collisionShapes.size());
            level.collisionShapes.push_back(std::move(shape));
        }

        if (const auto* nav = ecs.tryGetComponent<NavAreaComponent>(e);
            nav != nullptr && nav->kind != NavAreaKind::Ignore) {
            any = true;
            std::string err;
            if (!loadGeometry(&err)) {
                if (outError != nullptr) {
                    *outError = err;
                }
                return false;
            }
            const auto base = static_cast<std::uint32_t>(navVerts.size());
            for (const glm::vec3& p : positions) {
                navVerts.push_back(toWorld(e, p));
            }
            for (const std::uint32_t idx : indices) {
                navIdx.push_back(base + idx);
            }
            const std::uint8_t area =
                nav->kind == NavAreaKind::Walkable
                    ? static_cast<std::uint8_t>(std::clamp(nav->areaId, 1u, 63u))
                    : 0u;
            navAreas.insert(navAreas.end(), indices.size() / 3u, area);
        }

        if (const auto* model = ecs.tryGetComponent<ModelComponent>(e);
            model != nullptr && model->model.valid()) {
            std::vector<std::uint8_t> bytes;
            assets::CookedSceneData data;
            std::string err;
            if (!loadCookedFromCache(db, model->model, assets::AssetType::Scene, bytes, &err) ||
                !assets::CookedSceneData::deserialize(bytes, data, &err)) {
                if (outError != nullptr) {
                    *outError = std::string(where).append(": ").append(err);
                }
                return false;
            }
            if (!data.navSource.empty()) {
                any = true;
                const auto base = static_cast<std::uint32_t>(navVerts.size());
                for (const glm::vec3& p : data.navSource.vertices) {
                    navVerts.push_back(toWorld(e, p));
                }
                for (const std::uint32_t idx : data.navSource.indices) {
                    navIdx.push_back(base + idx);
                }
                navAreas.insert(navAreas.end(), data.navSource.triangleAreas.begin(),
                                data.navSource.triangleAreas.end());
            }
        }
    }

    if (!navIdx.empty()) {
        NavBakeInput in;
        in.sourceName = "level " + level.name;
        in.vertices = navVerts;
        in.indices = navIdx;
        in.triangleAreas = navAreas;
        if (!navHook->bake(in, level.navSource, outError)) {
            return false;
        }
    }
    if (any) {
        level.bakeProvenance.collisionHook = std::string(collisionHook->name());
        level.bakeProvenance.collisionHookVersion = collisionHook->version();
        level.bakeProvenance.navHook = std::string(navHook->name());
        level.bakeProvenance.navHookVersion = navHook->version();
    }
    return true;
}

// Artifact-key salts: documents and models store reflected components and
// baked data, so the component registry and the bake hooks are inputs.
void applyArtifactSalts(assets::AssetDatabase& db)
{
    const std::string salt = scene::componentRegistrySignature(scene::defaultComponentRegistry()) +
                             "|" + BakeHookRegistry::instance().signature();
    db.setArtifactSalt(assets::AssetType::Scene, salt);
    db.setArtifactSalt(assets::AssetType::Prefab, salt);
    db.setArtifactSalt(assets::AssetType::Level, salt);
}

bool cookGltfSceneRecord(const assets::AssetDatabase& db, const assets::AssetRecord& record,
                         std::vector<std::uint8_t>& outBytes, CookedAssetReport* outReport,
                         std::string* outError)
{
    fastgltf::Parser parser(kGltfSceneExtensions);
    GltfExtrasCapture extrasCapture;
    parser.setExtrasParseCallback(&captureGltfExtras);
    parser.setUserPointer(&extrasCapture);
    auto dataRes = fastgltf::GltfDataBuffer::FromPath(record.absoluteSourcePath);
    if (dataRes.error() != fastgltf::Error::None) {
        if (outError != nullptr) {
            *outError = "fastgltf failed to read scene file: " + record.logicalPath;
        }
        return false;
    }

    constexpr auto kOptions =
        fastgltf::Options::LoadExternalBuffers | fastgltf::Options::LoadExternalImages |
        fastgltf::Options::DecomposeNodeMatrices | fastgltf::Options::GenerateMeshIndices;

    const std::filesystem::path baseDir = record.absoluteSourcePath.parent_path();
    auto assetRes = parser.loadGltf(dataRes.get(), baseDir, kOptions);
    if (assetRes.error() != fastgltf::Error::None) {
        if (outError != nullptr) {
            *outError = "fastgltf parse failed (" +
                        std::string(fastgltf::getErrorMessage(assetRes.error())) +
                        "): " + record.logicalPath;
        }
        return false;
    }
    fastgltf::Asset& gltf = assetRes.get();

    const auto& importSettings = record.meta.importSettings;
    assets::CookedSceneData scene{};
    scene.guid = record.guid;
    scene.name = record.logicalPath;

    // Determine colorSpace usage per glTF texture index
    std::unordered_map<std::size_t, std::uint8_t> texColorSpace;
    for (const fastgltf::Material& gm : gltf.materials) {
        if (gm.pbrData.baseColorTexture.has_value()) {
            texColorSpace[gm.pbrData.baseColorTexture->textureIndex] = 0u;
        }
        if (gm.emissiveTexture.has_value()) {
            texColorSpace[gm.emissiveTexture->textureIndex] = 0u;
        }
        if (gm.pbrData.metallicRoughnessTexture.has_value()) {
            texColorSpace[gm.pbrData.metallicRoughnessTexture->textureIndex] = 1u;
        }
        if (gm.occlusionTexture.has_value()) {
            texColorSpace[gm.occlusionTexture->textureIndex] = 1u;
        }
        if (gm.normalTexture.has_value()) {
            texColorSpace[gm.normalTexture->textureIndex] = 2u;
        }
    }

    // Cook or link glTF textures
    std::unordered_map<std::size_t, assets::AssetGuid> gltfTexGuids;
    for (std::size_t ti = 0; ti < gltf.textures.size(); ++ti) {
        const fastgltf::Texture& gtex = gltf.textures[ti];
        std::optional<std::size_t> imgIdx = gtex.basisuImageIndex;
        if (!imgIdx.has_value()) {
            imgIdx = gtex.imageIndex;
        }
        if (!imgIdx.has_value() || *imgIdx >= gltf.images.size()) {
            continue;
        }

        const std::uint8_t cs = texColorSpace.count(ti) ? texColorSpace[ti] : 0u;
        const fastgltf::Image& img = gltf.images[*imgIdx];
        const std::string subTexKey = record.logicalPath + "#tex_" + std::to_string(ti);
        assets::AssetGuid texGuid = assets::AssetGuid::fromPathDeterministic(subTexKey);

        bool linkedExternal = false;
        std::vector<std::uint8_t> rawImgBytes;
        bool isKtx2 = false;

        std::visit(
            fastgltf::visitor{
                [&](auto&) {},
                [&](const fastgltf::sources::URI& filePath) {
                    const std::string uriStr = filePath.uri->fspath().generic_string();
                    if (const auto* extRec = resolveReferenceInDb(db, record, uriStr)) {
                        texGuid = extRec->guid;
                        linkedExternal = true;
                        return;
                    }
                    const std::filesystem::path fullPath = baseDir / filePath.uri->fspath();
                    isKtx2 = (toLowerAscii(fullPath.extension().string()) == ".ktx2");
                    readFileBytes(fullPath, rawImgBytes, nullptr);
                },
                [&](const fastgltf::sources::Array& vector) {
                    isKtx2 = (vector.mimeType == fastgltf::MimeType::KTX2);
                    const auto* p = reinterpret_cast<const std::uint8_t*>(vector.bytes.data());
                    rawImgBytes.assign(p, p + vector.bytes.size());
                },
                [&](const fastgltf::sources::Vector& vector) {
                    isKtx2 = (vector.mimeType == fastgltf::MimeType::KTX2);
                    const auto* p = reinterpret_cast<const std::uint8_t*>(vector.bytes.data());
                    rawImgBytes.assign(p, p + vector.bytes.size());
                },
                [&](const fastgltf::sources::BufferView& view) {
                    if (view.bufferViewIndex < gltf.bufferViews.size()) {
                        const auto& bv = gltf.bufferViews[view.bufferViewIndex];
                        if (bv.bufferIndex < gltf.buffers.size()) {
                            std::visit(
                                fastgltf::visitor{
                                    [&](auto&) {},
                                    [&](const fastgltf::sources::Array& arr) {
                                        if (bv.byteOffset + bv.byteLength <= arr.bytes.size()) {
                                            const auto* p = reinterpret_cast<const std::uint8_t*>(
                                                                arr.bytes.data()) +
                                                            bv.byteOffset;
                                            rawImgBytes.assign(p, p + bv.byteLength);
                                        }
                                    },
                                    [&](const fastgltf::sources::Vector& vec) {
                                        if (bv.byteOffset + bv.byteLength <= vec.bytes.size()) {
                                            const auto* p = reinterpret_cast<const std::uint8_t*>(
                                                                vec.bytes.data()) +
                                                            bv.byteOffset;
                                            rawImgBytes.assign(p, p + bv.byteLength);
                                        }
                                    },
                                },
                                gltf.buffers[bv.bufferIndex].data);
                        }
                    }
                    isKtx2 = (view.mimeType == fastgltf::MimeType::KTX2);
                },
            },
            img.data);

        if (linkedExternal) {
            gltfTexGuids[ti] = texGuid;
            continue;
        }
        if (rawImgBytes.empty()) {
            continue;
        }

        assets::CookedTextureData cookedTex{};
        if (isKtx2) {
            if (!cookKtx2BytesToTexture(rawImgBytes, texGuid, subTexKey, cs,
                                        importSettings.compressBC, cookedTex, outError)) {
                return false;
            }
        } else {
            int w = 0;
            int h = 0;
            int comp = 0;
            stbi_uc* decoded = stbi_load_from_memory(
                rawImgBytes.data(), static_cast<int>(rawImgBytes.size()), &w, &h, &comp, 4);
            if (decoded == nullptr || w <= 0 || h <= 0) {
                continue;
            }
            cookedTex = assets::buildCookedTextureFromRgba8(
                texGuid, subTexKey, decoded, static_cast<std::uint32_t>(w),
                static_cast<std::uint32_t>(h), cs, importSettings.compressBC,
                importSettings.generateMipmaps);
            stbi_image_free(decoded);
        }
        gltfTexGuids[ti] = texGuid;
        scene.embeddedTextures.push_back(std::move(cookedTex));
    }

    // Cook glTF materials
    for (std::size_t mi = 0; mi < gltf.materials.size(); ++mi) {
        const fastgltf::Material& gm = gltf.materials[mi];
        assets::CookedMaterialData cm{};
        cm.guid = assets::AssetGuid::fromPathDeterministic(record.logicalPath + "#mat_" +
                                                           std::to_string(mi));
        cm.name = gm.name.empty() ? ("Mat_" + std::to_string(mi)) : std::string(gm.name);
        cm.baseColorFactor =
            glm::vec4(gm.pbrData.baseColorFactor[0], gm.pbrData.baseColorFactor[1],
                      gm.pbrData.baseColorFactor[2], gm.pbrData.baseColorFactor[3]);
        cm.metallicFactor = gm.pbrData.metallicFactor;
        cm.roughnessFactor = gm.pbrData.roughnessFactor;
        cm.emissiveFactor =
            glm::vec3(gm.emissiveFactor[0], gm.emissiveFactor[1], gm.emissiveFactor[2]);
        cm.alphaCutoff = gm.alphaCutoff;
        cm.doubleSided = gm.doubleSided;
        cm.unlit = gm.unlit;
        if (gm.alphaMode == fastgltf::AlphaMode::Mask) {
            cm.alphaMode = 1u;
        } else if (gm.alphaMode == fastgltf::AlphaMode::Blend) {
            cm.alphaMode = 2u;
        }

        if (gm.pbrData.baseColorTexture.has_value()) {
            const std::size_t idx = gm.pbrData.baseColorTexture->textureIndex;
            if (gltfTexGuids.count(idx)) {
                cm.baseColorTexGuid = gltfTexGuids[idx];
            }
        }
        if (gm.pbrData.metallicRoughnessTexture.has_value()) {
            const std::size_t idx = gm.pbrData.metallicRoughnessTexture->textureIndex;
            if (gltfTexGuids.count(idx)) {
                cm.metallicRoughnessTexGuid = gltfTexGuids[idx];
            }
        }
        if (gm.normalTexture.has_value()) {
            cm.normalScale = gm.normalTexture->scale;
            const std::size_t idx = gm.normalTexture->textureIndex;
            if (gltfTexGuids.count(idx)) {
                cm.normalTexGuid = gltfTexGuids[idx];
            }
        }
        if (gm.occlusionTexture.has_value()) {
            cm.occlusionStrength = gm.occlusionTexture->strength;
            const std::size_t idx = gm.occlusionTexture->textureIndex;
            if (gltfTexGuids.count(idx)) {
                cm.occlusionTexGuid = gltfTexGuids[idx];
            }
        }
        if (gm.emissiveTexture.has_value()) {
            const std::size_t idx = gm.emissiveTexture->textureIndex;
            if (gltfTexGuids.count(idx)) {
                cm.emissiveTexGuid = gltfTexGuids[idx];
            }
        }

        scene.embeddedMaterials.push_back(std::move(cm));
    }
    if (scene.embeddedMaterials.empty()) {
        assets::CookedMaterialData defMat{};
        defMat.guid = assets::AssetGuid::fromPathDeterministic(record.logicalPath + "#mat_default");
        defMat.name = "DefaultMaterial";
        scene.embeddedMaterials.push_back(std::move(defMat));
    }

    // Cook glTF meshes via meshoptimizer
    float acmrBeforeSum = 0.0f;
    float acmrAfterSum = 0.0f;
    std::uint32_t maxLods = 0;
    std::unordered_map<std::size_t, std::int32_t> gltfMeshMap;

    for (std::size_t meshIdx = 0; meshIdx < gltf.meshes.size(); ++meshIdx) {
        const fastgltf::Mesh& gmesh = gltf.meshes[meshIdx];
        assets::CookedMeshLod rawLod{};
        bool needNormals = false;
        bool needTangents = false;

        std::vector<const fastgltf::Primitive*> orderedPrims;
        for (const auto& p : gmesh.primitives) {
            if (p.type == fastgltf::PrimitiveType::Triangles) {
                orderedPrims.push_back(&p);
            }
        }
        std::stable_sort(orderedPrims.begin(), orderedPrims.end(),
                         [](const fastgltf::Primitive* a, const fastgltf::Primitive* b) {
                             return a->materialIndex.value_or(0) < b->materialIndex.value_or(0);
                         });

        for (const fastgltf::Primitive* primPtr : orderedPrims) {
            const fastgltf::Primitive& prim = *primPtr;
            const auto posAttr = prim.findAttribute("POSITION");
            if (posAttr == prim.attributes.end()) {
                continue;
            }
            const auto& posAcc = gltf.accessors[posAttr->accessorIndex];
            if (posAcc.count == 0) {
                continue;
            }

            const std::size_t baseVert = rawLod.vertices.size();
            rawLod.vertices.resize(baseVert + posAcc.count);

            fastgltf::iterateAccessorWithIndex<glm::vec3>(
                gltf, posAcc, [&](glm::vec3 p, std::size_t idx) {
                    rawLod.vertices[baseVert + idx].position = p;
                });

            if (const auto nrmAttr = prim.findAttribute("NORMAL");
                nrmAttr != prim.attributes.end()) {
                fastgltf::iterateAccessorWithIndex<glm::vec3>(
                    gltf, gltf.accessors[nrmAttr->accessorIndex],
                    [&](glm::vec3 n, std::size_t idx) {
                        rawLod.vertices[baseVert + idx].normal = n;
                    });
            } else {
                needNormals = true;
            }

            if (const auto uvAttr = prim.findAttribute("TEXCOORD_0");
                uvAttr != prim.attributes.end()) {
                fastgltf::iterateAccessorWithIndex<glm::vec2>(
                    gltf, gltf.accessors[uvAttr->accessorIndex],
                    [&](glm::vec2 uv, std::size_t idx) {
                        rawLod.vertices[baseVert + idx].uv0 = uv;
                    });
            }

            if (const auto tanAttr = prim.findAttribute("TANGENT");
                tanAttr != prim.attributes.end()) {
                fastgltf::iterateAccessorWithIndex<glm::vec4>(
                    gltf, gltf.accessors[tanAttr->accessorIndex],
                    [&](glm::vec4 t, std::size_t idx) {
                        rawLod.vertices[baseVert + idx].tangent = t;
                    });
            } else {
                needTangents = true;
            }

            // Skip primitives without indices before allocating. Sizing the
            // vector only when the count is known to be non-zero also avoids a
            // GCC Release -Wnull-dereference false positive in vector::resize.
            const std::size_t indexCount = prim.indicesAccessor.has_value()
                                               ? gltf.accessors[*prim.indicesAccessor].count
                                               : posAcc.count;
            if (indexCount == 0) {
                continue;
            }
            std::vector<std::uint32_t> primIndices(indexCount);
            if (prim.indicesAccessor.has_value()) {
                fastgltf::iterateAccessorWithIndex<std::uint32_t>(
                    gltf, gltf.accessors[*prim.indicesAccessor],
                    [&](std::uint32_t vIdx, std::size_t i) {
                        primIndices[i] = static_cast<std::uint32_t>(baseVert) + vIdx;
                    });
            } else {
                for (std::size_t i = 0; i < indexCount; ++i) {
                    primIndices[i] = static_cast<std::uint32_t>(baseVert + i);
                }
            }

            const std::uint32_t matIdx =
                prim.materialIndex.has_value() &&
                        *prim.materialIndex < scene.embeddedMaterials.size()
                    ? static_cast<std::uint32_t>(*prim.materialIndex)
                    : 0u;

            if (!rawLod.subMeshes.empty() && rawLod.subMeshes.back().materialIndex == matIdx) {
                rawLod.subMeshes.back().indexCount +=
                    static_cast<std::uint32_t>(primIndices.size());
                rawLod.indices.insert(rawLod.indices.end(), primIndices.begin(), primIndices.end());
            } else {
                assets::CookedSubMesh sm{};
                sm.firstIndex = static_cast<std::uint32_t>(rawLod.indices.size());
                sm.indexCount = static_cast<std::uint32_t>(primIndices.size());
                sm.baseVertex = 0;
                sm.materialIndex = matIdx;
                rawLod.indices.insert(rawLod.indices.end(), primIndices.begin(), primIndices.end());
                rawLod.subMeshes.push_back(sm);
            }
        }

        if (rawLod.vertices.empty() || rawLod.indices.empty()) {
            continue;
        }
        if (needNormals) {
            computeSmoothNormalsCooked(rawLod.vertices, rawLod.indices);
        }
        if (needTangents || needNormals) {
            computeTangentsCooked(rawLod.vertices, rawLod.indices);
        }

        assets::CookedMeshStats stats{};
        const std::string meshName =
            gmesh.name.empty() ? ("Mesh_" + std::to_string(meshIdx)) : std::string(gmesh.name);
        const assets::AssetGuid meshGuid = assets::AssetGuid::fromPathDeterministic(
            record.logicalPath + "#mesh_" + std::to_string(meshIdx));

        assets::CookedMeshData cookedMesh = assets::optimizeAndBuildCookedMesh(
            meshGuid, meshName, rawLod, importSettings.optimizeMesh, importSettings.generateLods,
            importSettings.lodCount, importSettings.lodTargetError, importSettings.uniformScale,
            &stats);

        acmrBeforeSum += stats.acmrBefore;
        acmrAfterSum += stats.acmrAfter;
        maxLods = std::max(maxLods, stats.lodCount);

        gltfMeshMap[meshIdx] = static_cast<std::int32_t>(scene.embeddedMeshes.size());
        scene.embeddedMeshes.push_back(std::move(cookedMesh));
    }

    if (outReport != nullptr && !scene.embeddedMeshes.empty()) {
        const float denom = static_cast<float>(scene.embeddedMeshes.size());
        outReport->meshAcmrBefore = acmrBeforeSum / denom;
        outReport->meshAcmrAfter = acmrAfterSum / denom;
        outReport->meshLodCount = maxLods;
    }

    // Cook punctual lights
    for (const fastgltf::Light& gl : gltf.lights) {
        assets::CookedSceneLight cl{};
        if (gl.type == fastgltf::LightType::Directional) {
            cl.type = 0u;
        } else if (gl.type == fastgltf::LightType::Spot) {
            cl.type = 2u;
        } else {
            cl.type = 1u;
        }
        cl.color = glm::vec3(gl.color[0], gl.color[1], gl.color[2]);
        cl.intensity = gl.intensity;
        cl.range = gl.range.value_or(20.0f);
        cl.innerConeRadians = gl.innerConeAngle.value_or(glm::radians(20.0f));
        cl.outerConeRadians = gl.outerConeAngle.value_or(glm::radians(35.0f));
        cl.castsShadows = (cl.type == 0u);
        scene.lights.push_back(cl);
    }

    // Cook node hierarchy with double-precision translations (D-13)
    glm::vec3 sceneMin(std::numeric_limits<float>::max());
    glm::vec3 sceneMax(std::numeric_limits<float>::lowest());
    bool hasBounds = false;

    std::vector<std::size_t> cookedToGltf;
    auto emitNode = [&](auto& self, std::size_t gltfNodeIdx, std::int32_t parentOutIdx,
                        const glm::mat4& parentWorld) -> void {
        if (gltfNodeIdx >= gltf.nodes.size()) {
            return;
        }
        const fastgltf::Node& gn = gltf.nodes[gltfNodeIdx];
        assets::CookedSceneNode cn{};
        cn.name = gn.name.empty() ? ("Node_" + std::to_string(gltfNodeIdx)) : std::string(gn.name);
        cn.parentIndex = parentOutIdx;

        if (const auto* trs = std::get_if<fastgltf::TRS>(&gn.transform)) {
            cn.translation =
                glm::dvec3(trs->translation[0], trs->translation[1], trs->translation[2]);
            cn.rotation =
                glm::quat(trs->rotation[3], trs->rotation[0], trs->rotation[1], trs->rotation[2]);
            cn.scale = glm::vec3(trs->scale[0], trs->scale[1], trs->scale[2]);
        }

        if (gn.meshIndex.has_value() && gltfMeshMap.count(*gn.meshIndex)) {
            cn.embeddedMeshIndex = gltfMeshMap[*gn.meshIndex];
        }
        if (gn.lightIndex.has_value() && *gn.lightIndex < scene.lights.size()) {
            cn.lightIndex = static_cast<std::int32_t>(*gn.lightIndex);
        }

        const glm::mat4 localM = glm::translate(glm::mat4(1.0f), glm::vec3(cn.translation)) *
                                 glm::mat4_cast(cn.rotation) *
                                 glm::scale(glm::mat4(1.0f), cn.scale);
        const glm::mat4 worldM = parentWorld * localM;

        if (cn.embeddedMeshIndex >= 0 &&
            static_cast<std::size_t>(cn.embeddedMeshIndex) < scene.embeddedMeshes.size()) {
            const auto& cm = scene.embeddedMeshes[static_cast<std::size_t>(cn.embeddedMeshIndex)];
            const glm::vec3 corners[2] = {cm.boundsMin, cm.boundsMax};
            for (int ix = 0; ix < 2; ++ix) {
                for (int iy = 0; iy < 2; ++iy) {
                    for (int iz = 0; iz < 2; ++iz) {
                        const glm::vec3 p(corners[ix].x, corners[iy].y, corners[iz].z);
                        const glm::vec3 wp = glm::vec3(worldM * glm::vec4(p, 1.0f));
                        sceneMin = glm::min(sceneMin, wp);
                        sceneMax = glm::max(sceneMax, wp);
                        hasBounds = true;
                    }
                }
            }
        }

        const auto myIdx = static_cast<std::int32_t>(scene.nodes.size());
        scene.nodes.push_back(std::move(cn));
        cookedToGltf.push_back(gltfNodeIdx);
        for (const std::size_t childIdx : gn.children) {
            self(self, childIdx, myIdx, worldM);
        }
    };

    const std::size_t sceneIdx = gltf.defaultScene.value_or(0);
    if (sceneIdx < gltf.scenes.size()) {
        for (const std::size_t rootIdx : gltf.scenes[sceneIdx].nodeIndices) {
            emitNode(emitNode, rootIdx, -1, glm::mat4(1.0f));
        }
    } else {
        for (std::size_t i = 0; i < gltf.nodes.size(); ++i) {
            emitNode(emitNode, i, -1, glm::mat4(1.0f));
        }
    }

    if (hasBounds) {
        scene.boundsMin = sceneMin;
        scene.boundsMax = sceneMax;
    }

    // M4-06: glTF custom properties (Blender "Custom Properties" exported as
    // node extras) become components, prefab spawns, colliders and nav input.
    if (!bakeModelAuthoring(db, record, scene, cookedToGltf, extrasCapture, outError)) {
        return false;
    }

    outBytes = scene.serialize();
    return true;
}

bool cookSceneRecord(const assets::AssetDatabase& db, const assets::AssetRecord& record,
                     std::vector<std::uint8_t>& outBytes, CookedAssetReport* outReport,
                     std::string* outError)
{
    const std::string ext = toLowerAscii(record.absoluteSourcePath.extension().string());
    if (ext == ".gltf" || ext == ".glb") {
        return cookGltfSceneRecord(db, record, outBytes, outReport, outError);
    }
    if (outError != nullptr) {
        *outError = "Model scenes must be .gltf or .glb: " + record.logicalPath;
    }
    return false;
}

// ===========================================================================
// 7. Prefab & level documents (.prefab / .level / legacy .scene) (M4-04)
// ===========================================================================

// Every asset GUID a flattened scene references through AssetRef properties.
std::vector<assets::AssetGuid> collectRuntimeDependencies(const Scene& scene,
                                                          const scene::ComponentRegistry& registry)
{
    std::set<assets::AssetGuid> deps;
    const ECSManager& ecs = scene.ecs();
    const auto types = registry.sortedSerializableTypes();
    for (std::size_t slot = 0; slot < ecs.capacity(); ++slot) {
        const Entity e = ecs.findEntity(static_cast<EntityIndex>(slot));
        if (!e.isValid()) {
            continue;
        }
        for (const scene::ComponentTypeInfo* info : types) {
            const void* c = info->getConst(ecs, e);
            if (c == nullptr) {
                continue;
            }
            for (const scene::PropertyInfo& p : info->properties) {
                if (p.type == scene::PropertyType::AssetRef) {
                    const auto g = std::get<assets::AssetGuid>(p.get(c));
                    if (g.valid()) {
                        deps.insert(g);
                    }
                } else if (p.type == scene::PropertyType::AssetRefList) {
                    const scene::PropertyValue value = p.get(c);
                    for (const auto& g : std::get<std::vector<assets::AssetGuid>>(value)) {
                        if (g.valid()) {
                            deps.insert(g);
                        }
                    }
                }
            }
        }
    }
    return {deps.begin(), deps.end()};
}

bool cookDocumentRecord(const assets::AssetDatabase& db, const assets::AssetRecord& record,
                        std::vector<std::uint8_t>& outBytes, CookedAssetReport* outReport,
                        std::string* outError)
{
    (void)outReport;
    const scene::ComponentRegistry& registry = scene::defaultComponentRegistry();
    scene::DatabasePrefabSource prefabs(db, registry);

    scene::DocumentReadOptions opts;
    opts.registry = &registry;
    opts.resolveReference = [&db, &record](std::string_view ref) -> assets::AssetGuid {
        if (const assets::AssetRecord* r = resolveReferenceInDb(db, record, ref)) {
            return r->guid;
        }
        return assets::AssetGuid::nil();
    };
    scene::SceneDocument doc;
    scene::DocumentLoadReport report;
    std::string err;
    if (!scene::loadSceneDocumentFile(record.absoluteSourcePath, doc, opts, &err, &report)) {
        if (outError != nullptr) {
            *outError = err;
        }
        return false;
    }
    for (const std::string& w : report.warnings) {
        GE_LOG_WARN("gecook: " << record.logicalPath << ": " << w);
    }
    const bool wantPrefab = record.meta.assetType == assets::AssetType::Prefab;
    if (wantPrefab != (doc.kind == scene::DocumentKind::Prefab)) {
        if (outError != nullptr) {
            *outError = record.logicalPath + ": document format '" +
                        std::string(scene::documentKindFormatName(doc.kind)) +
                        "' does not match the file extension";
        }
        return false;
    }

    ECSManager ecs;
    Scene scene(ecs);
    scene::SceneSerializer serializer(registry, &prefabs);
    const scene::InstantiateResult inst = serializer.instantiate(doc, scene);
    if (!inst.ok) {
        if (outError != nullptr) {
            *outError = record.logicalPath + ": " + inst.error;
        }
        return false;
    }
    for (const std::string& w : inst.warnings) {
        GE_LOG_WARN("gecook: " << record.logicalPath << ": " << w);
    }

    assets::CookedLevelData level;
    level.guid = record.guid;
    level.name = doc.name;
    if (!wantPrefab && !bakeLevelCollisionAndNav(db, scene, registry, level, outError)) {
        return false;
    }

    std::vector<assets::CookedEntityRecord> table;
    if (!scene::flattenSceneToCookedTable(scene, registry, table, &err)) {
        if (outError != nullptr) {
            *outError = record.logicalPath + ": " + err;
        }
        return false;
    }
    const std::vector<assets::AssetGuid> deps = collectRuntimeDependencies(scene, registry);

    if (wantPrefab) {
        assets::CookedPrefabData prefab;
        prefab.guid = record.guid;
        prefab.name = doc.name;
        prefab.entities = std::move(table);
        prefab.dependencies = deps;
        outBytes = prefab.serialize();
        return true;
    }
    // Point each baked shape at the table entry of the collider that owns it.
    for (std::size_t i = 0; i < table.size(); ++i) {
        for (const assets::CookedComponentRecord& c : table[i].components) {
            if (c.type != "Collider") {
                continue;
            }
            ColliderComponent col;
            if (scene::decodeComponentBinary(*registry.find("Collider"), c.properties, &col) &&
                col.bakedShapeIndex >= 0 &&
                static_cast<std::size_t>(col.bakedShapeIndex) < level.collisionShapes.size()) {
                level.collisionShapes[static_cast<std::size_t>(col.bakedShapeIndex)].sourceIndex =
                    static_cast<std::int32_t>(i);
            }
        }
    }
    level.entities = std::move(table);
    level.dependencies = deps;
    outBytes = level.serialize();
    return true;
}

} // namespace

// ===========================================================================
// Public AssetCooker API
// ===========================================================================

bool AssetCooker::cookSingleAsset(const assets::AssetDatabase& db,
                                  const assets::AssetRecord& record,
                                  std::vector<std::uint8_t>& outCookedBytes,
                                  CookedAssetReport* outReport, std::string* outError)
{
    switch (record.meta.assetType) {
    case assets::AssetType::Mesh:
        return cookMeshRecord(record, outCookedBytes, outReport, outError);
    case assets::AssetType::Texture:
        return cookTextureRecord(record, outCookedBytes, outError);
    case assets::AssetType::Material:
        return cookMaterialRecord(db, record, outCookedBytes, outError);
    case assets::AssetType::Shader:
        return cookShaderRecord(db, record, outCookedBytes, outError);
    case assets::AssetType::Audio:
        return cookAudioRecord(record, outCookedBytes, outError);
    case assets::AssetType::Scene:
        return cookSceneRecord(db, record, outCookedBytes, outReport, outError);
    case assets::AssetType::Prefab:
    case assets::AssetType::Level:
        return cookDocumentRecord(db, record, outCookedBytes, outReport, outError);
    case assets::AssetType::Skeleton:
    case assets::AssetType::Clip:
        // Cooked as sub-assets of the scene that declares the skin and the
        // animation (R5-01): a skeleton or clip has no standalone source file,
        // so there is nothing to cook for one on its own.
        if (outError != nullptr) {
            *outError = "Skeleton and clip assets are cooked from their model scene, not "
                        "standalone: " +
                        record.logicalPath;
        }
        return false;
    case assets::AssetType::Unknown:
    default:
        if (outError != nullptr) {
            *outError = "Unsupported asset type for " + record.logicalPath;
        }
        return false;
    }
}

bool AssetCooker::verifyCookCache(const std::filesystem::path& cacheRoot, std::size_t& outVerified,
                                  std::vector<std::string>& outErrors)
{
    outVerified = 0;
    assets::CookCache cache(cacheRoot);
    std::string err;
    if (!cache.loadManifest(&err)) {
        outErrors.push_back(err);
        return false;
    }

    for (const auto& [guid, entry] : cache.entries()) {
        const std::filesystem::path cookedPath = cacheRoot / entry.cookedRelativePath;
        std::vector<std::uint8_t> bytes;
        if (!readFileBytes(cookedPath, bytes, &err)) {
            outErrors.push_back(err);
            continue;
        }

        assets::CookedBinaryHeader hdr{};
        std::span<const std::uint8_t> payload{};
        if (!assets::unpackCookedBinaryEnvelope(bytes, hdr, payload, &err)) {
            outErrors.push_back(entry.logicalPath + ": " + err);
            continue;
        }
        if (hdr.guid != guid || hdr.assetType != entry.assetType ||
            hdr.payloadSha256 != entry.cookedPayloadHash) {
            outErrors.push_back(entry.logicalPath + ": manifest/header mismatch");
            continue;
        }

        bool ok = false;
        switch (entry.assetType) {
        case assets::AssetType::Mesh: {
            assets::CookedMeshData d{};
            ok = assets::CookedMeshData::deserialize(bytes, d, &err);
            break;
        }
        case assets::AssetType::Texture: {
            assets::CookedTextureData d{};
            ok = assets::CookedTextureData::deserialize(bytes, d, &err);
            break;
        }
        case assets::AssetType::Material: {
            assets::CookedMaterialData d{};
            ok = assets::CookedMaterialData::deserialize(bytes, d, &err);
            break;
        }
        case assets::AssetType::Shader: {
            assets::CookedShaderData d{};
            ok = assets::CookedShaderData::deserialize(bytes, d, &err);
            break;
        }
        case assets::AssetType::Audio: {
            assets::CookedAudioData d{};
            ok = assets::CookedAudioData::deserialize(bytes, d, &err);
            break;
        }
        case assets::AssetType::Scene: {
            assets::CookedSceneData d{};
            ok = assets::CookedSceneData::deserialize(bytes, d, &err);
            break;
        }
        case assets::AssetType::Prefab: {
            assets::CookedPrefabData d{};
            ok = assets::CookedPrefabData::deserialize(bytes, d, &err);
            break;
        }
        case assets::AssetType::Level: {
            assets::CookedLevelData d{};
            ok = assets::CookedLevelData::deserialize(bytes, d, &err);
            break;
        }
        case assets::AssetType::Skeleton: {
            assets::CookedSkeletonData d{};
            ok = assets::CookedSkeletonData::deserialize(bytes, d, &err);
            break;
        }
        case assets::AssetType::Clip: {
            assets::CookedClipData d{};
            ok = assets::CookedClipData::deserialize(bytes, d, &err);
            break;
        }
        default:
            err = "Unknown AssetType in manifest";
            break;
        }

        if (!ok) {
            outErrors.push_back(entry.logicalPath + ": " + err);
            continue;
        }
        ++outVerified;
    }

    return outErrors.empty();
}

namespace
{

json::Value vec3Json(const glm::vec3& v)
{
    json::Value a = json::Value::array();
    a.push(json::Value::fromFloat(v.x));
    a.push(json::Value::fromFloat(v.y));
    a.push(json::Value::fromFloat(v.z));
    return a;
}

json::Value componentsJson(const std::vector<assets::CookedComponentRecord>& records)
{
    const scene::ComponentRegistry& registry = scene::defaultComponentRegistry();
    ECSManager ecs;
    Scene scratch(ecs);
    json::Value out = json::Value::object();
    for (const assets::CookedComponentRecord& r : records) {
        const scene::ComponentTypeInfo* info = registry.find(r.type);
        if (info == nullptr) {
            out.set(r.type, json::Value::string("<unknown component>"));
            continue;
        }
        const Entity e = scratch.createEntity();
        void* c = info->add(ecs, e);
        std::string err;
        if (scene::decodeComponentBinary(*info, r.properties, c, &err)) {
            out.set(r.type, scene::componentToJson(*info, c));
        } else {
            out.set(r.type, json::Value::string("<decode error: " + err + ">"));
        }
        scratch.destroyEntity(e);
    }
    return out;
}

json::Value shapesJson(const std::vector<assets::CookedCollisionShape>& shapes)
{
    static const char* kKinds[] = {"Box", "Sphere", "Capsule", "ConvexHull", "TriangleMesh"};
    json::Value arr = json::Value::array();
    for (const auto& s : shapes) {
        json::Value o = json::Value::object();
        o.set("kind", json::Value::string(s.kind <= 4u ? kKinds[s.kind] : "?"));
        o.set("center", vec3Json(s.center));
        o.set("half_extents", vec3Json(s.halfExtents));
        o.set("radius", json::Value::fromFloat(s.radius));
        o.set("half_height", json::Value::fromFloat(s.halfHeight));
        o.set("points", json::Value::fromUInt(s.points.size()));
        o.set("triangles", json::Value::fromUInt(s.indices.size() / 3u));
        o.set("layer", json::Value::fromUInt(s.layer));
        o.set("static", json::Value::boolean(s.isStatic));
        o.set("trigger", json::Value::boolean(s.isTrigger));
        o.set("source", json::Value::fromInt(s.sourceIndex));
        arr.push(std::move(o));
    }
    return arr;
}

json::Value navJson(const assets::CookedNavSource& n, const assets::CookedBakeProvenance& p)
{
    json::Value o = json::Value::object();
    o.set("triangles", json::Value::fromUInt(n.triangleAreas.size()));
    o.set("walkable_triangles", json::Value::fromUInt(static_cast<std::uint64_t>(
                                    std::count_if(n.triangleAreas.begin(), n.triangleAreas.end(),
                                                  [](std::uint8_t a) { return a != 0; }))));
    o.set("vertices", json::Value::fromUInt(n.vertices.size()));
    o.set("agent_radius", json::Value::fromFloat(n.agentRadius));
    o.set("agent_max_slope_degrees", json::Value::fromFloat(n.agentMaxSlopeDegrees));
    o.set("collision_hook",
          json::Value::string(p.collisionHook + "@" + std::to_string(p.collisionHookVersion)));
    o.set("nav_hook", json::Value::string(p.navHook + "@" + std::to_string(p.navHookVersion)));
    return o;
}

json::Value entitiesJson(const std::vector<assets::CookedEntityRecord>& entities)
{
    json::Value arr = json::Value::array();
    for (const auto& e : entities) {
        json::Value o = json::Value::object();
        o.set("path", scene::idPathToJson(e.path));
        o.set("parent", json::Value::fromInt(e.parentIndex));
        if (e.prefabInstance.valid()) {
            o.set("prefab_instance", json::Value::string(e.prefabInstance.toString()));
        }
        o.set("components", componentsJson(e.components));
        arr.push(std::move(o));
    }
    return arr;
}

} // namespace

bool AssetCooker::describeCooked(const std::filesystem::path& cacheRoot, const std::string& asset,
                                 std::string& outJson, std::string* outError)
{
    const auto fail = [&](std::string m) {
        if (outError != nullptr) {
            *outError = std::move(m);
        }
        return false;
    };
    assets::CookCache cache(cacheRoot);
    std::string err;
    if (!cache.loadManifest(&err)) {
        return fail(err);
    }
    const assets::CookCacheEntry* entry = cache.findByLogicalPath(asset);
    if (entry == nullptr) {
        entry = cache.findEntry(assets::AssetGuid::parse(asset));
    }
    if (entry == nullptr) {
        return fail("no cooked asset '" + asset + "' in " + cacheRoot.string());
    }
    std::vector<std::uint8_t> bytes;
    if (!readFileBytes(cacheRoot / entry->cookedRelativePath, bytes, &err)) {
        return fail(err);
    }
    json::Value root = json::Value::object();
    root.set("guid", json::Value::string(entry->guid.toString()));
    root.set("type", json::Value::string(std::string(assets::assetTypeToString(entry->assetType))));
    root.set("logical_path", json::Value::string(entry->logicalPath));
    root.set("bytes", json::Value::fromUInt(bytes.size()));

    switch (entry->assetType) {
    case assets::AssetType::Scene: {
        assets::CookedSceneData d;
        if (!assets::CookedSceneData::deserialize(bytes, d, &err)) {
            return fail(err);
        }
        root.set("schema_version", json::Value::fromUInt(d.sourceSchemaVersion));
        json::Value nodes = json::Value::array();
        for (std::size_t i = 0; i < d.nodes.size(); ++i) {
            const auto& n = d.nodes[i];
            json::Value o = json::Value::object();
            o.set("index", json::Value::fromUInt(i));
            o.set("name", json::Value::string(n.name));
            o.set("parent", json::Value::fromInt(n.parentIndex));
            json::Value t = json::Value::array();
            t.push(json::Value::fromDouble(n.translation.x));
            t.push(json::Value::fromDouble(n.translation.y));
            t.push(json::Value::fromDouble(n.translation.z));
            o.set("translation", std::move(t));
            o.set("mesh", json::Value::fromInt(n.embeddedMeshIndex));
            o.set("light", json::Value::fromInt(n.lightIndex));
            o.set("components", componentsJson(n.components));
            if (n.prefabGuid.valid()) {
                o.set("prefab", json::Value::string(n.prefabGuid.toString()));
            }
            o.set("collision_shape", json::Value::fromInt(n.collisionShapeIndex));
            o.set("nav_area", json::Value::string(n.navArea == 1u   ? "walkable"
                                                  : n.navArea == 2u ? "obstacle"
                                                                    : "none"));
            o.set("nav_area_id", json::Value::fromUInt(n.navAreaId));
            o.set("editor_only", json::Value::boolean(n.editorOnly));
            nodes.push(std::move(o));
        }
        root.set("nodes", std::move(nodes));
        root.set("meshes", json::Value::fromUInt(d.embeddedMeshes.size()));
        root.set("lights", json::Value::fromUInt(d.lights.size()));
        root.set("collision_shapes", shapesJson(d.collisionShapes));
        root.set("nav", navJson(d.navSource, d.bakeProvenance));
        break;
    }
    case assets::AssetType::Prefab: {
        assets::CookedPrefabData d;
        if (!assets::CookedPrefabData::deserialize(bytes, d, &err)) {
            return fail(err);
        }
        root.set("name", json::Value::string(d.name));
        root.set("entities", entitiesJson(d.entities));
        break;
    }
    case assets::AssetType::Level: {
        assets::CookedLevelData d;
        if (!assets::CookedLevelData::deserialize(bytes, d, &err)) {
            return fail(err);
        }
        root.set("name", json::Value::string(d.name));
        root.set("entities", entitiesJson(d.entities));
        root.set("collision_shapes", shapesJson(d.collisionShapes));
        root.set("nav", navJson(d.navSource, d.bakeProvenance));
        break;
    }
    case assets::AssetType::Skeleton: {
        assets::CookedSkeletonData d;
        if (!assets::CookedSkeletonData::deserialize(bytes, d, &err)) {
            return fail(err);
        }
        root.set("name", json::Value::string(d.name));
        root.set("joint_count", json::Value::fromUInt(d.jointCount()));
        root.set("identity_hash", json::Value::string(d.jointIdentityHash.toHex()));
        json::Value joints = json::Value::array();
        for (std::size_t i = 0; i < d.jointCount(); ++i) {
            json::Value o = json::Value::object();
            o.set("index", json::Value::fromUInt(i));
            o.set("name", json::Value::string(d.jointNames[i]));
            o.set("parent", json::Value::fromInt(d.jointParents[i]));
            json::Value t = json::Value::array();
            t.push(json::Value::fromFloat(d.restTranslations[i].x));
            t.push(json::Value::fromFloat(d.restTranslations[i].y));
            t.push(json::Value::fromFloat(d.restTranslations[i].z));
            o.set("rest_translation", std::move(t));
            joints.push(std::move(o));
        }
        root.set("joints", std::move(joints));
        break;
    }
    case assets::AssetType::Clip: {
        assets::CookedClipData d;
        if (!assets::CookedClipData::deserialize(bytes, d, &err)) {
            return fail(err);
        }
        root.set("name", json::Value::string(d.name));
        root.set("skeleton_guid", json::Value::string(d.skeletonGuid.toString()));
        root.set("skeleton_identity_hash", json::Value::string(d.skeletonIdentityHash.toHex()));
        root.set("duration", json::Value::fromFloat(d.duration));
        root.set("sample_rate", json::Value::fromFloat(d.sampleRate));
        root.set("joint_count", json::Value::fromUInt(d.jointCount));
        root.set("sample_count", json::Value::fromUInt(d.sampleCount));
        json::Value events = json::Value::array();
        for (const assets::CookedClipEventTrack& track : d.eventTracks) {
            json::Value o = json::Value::object();
            o.set("name", json::Value::string(track.name));
            o.set("threshold", json::Value::fromFloat(track.threshold));
            o.set("values", json::Value::fromUInt(track.values.size()));
            events.push(std::move(o));
        }
        root.set("event_tracks", std::move(events));
        break;
    }
    default: {
        assets::CookedBinaryHeader hdr{};
        std::span<const std::uint8_t> payload{};
        if (!assets::unpackCookedBinaryEnvelope(bytes, hdr, payload, &err)) {
            return fail(err);
        }
        root.set("schema_version", json::Value::fromUInt(hdr.schemaVersion));
        root.set("payload_bytes", json::Value::fromUInt(payload.size()));
        break;
    }
    }
    outJson = json::write(root);
    return true;
}

// R5-01: a scene with skins also produces skeleton and clip sub-assets. They
// live in the same cook cache and pak, keyed by GUIDs derived from the scene,
// so a game loads them like any other asset.
//
// This runs on every path that leaves the scene cooked or restored: a scene
// restored from the blob cache is unchanged, and its animation artifacts must
// be present and current for exactly that content. Skipping it on the restore
// path would leave the previous version's clips in the manifest and the pak.
bool cookSceneAnimationSubAssets(assets::AssetDatabase& db, const assets::AssetRecord& record,
                                 const assets::Sha256Digest& artifactKey, std::size_t& outCooked,
                                 std::vector<std::string>& outErrors)
{
    if (record.meta.assetType != assets::AssetType::Scene) {
        return true;
    }
    std::vector<CookedAnimationAsset> animationAssets;
    std::vector<std::string> animWarnings;
    std::string animErr;
    if (!cookGltfAnimations(record.absoluteSourcePath, record.guid, record.logicalPath,
                            record.meta.importSettings, animationAssets, &animErr, &animWarnings)) {
        outErrors.push_back(record.logicalPath + ": " + animErr);
        return false;
    }
    for (const std::string& warning : animWarnings) {
        GE_LOG_WARN("gecook: " << record.logicalPath << ": " << warning);
    }
    for (const CookedAnimationAsset& asset : animationAssets) {
        const std::uint32_t subSchema = assets::AssetDatabase::schemaVersionForType(asset.type);
        // The sub-asset's artifact key is derived from the scene's key and its
        // own identity, so it changes exactly when the scene does.
        assets::Sha256Hasher subKeyHasher;
        subKeyHasher.update("ge::assets::animation_subasset_key::v1:");
        subKeyHasher.updateDigest(artifactKey);
        subKeyHasher.updateUint64LE(asset.guid.hi);
        subKeyHasher.updateUint64LE(asset.guid.lo);
        const assets::Sha256Digest subKey = subKeyHasher.finalize();

        // Unchanged scene, unchanged sub-asset: leave the existing artifact.
        if (db.cookCache().isUpToDate(asset.guid, subSchema, subKey)) {
            continue;
        }
        assets::CookedBinaryHeader subHdr{};
        std::span<const std::uint8_t> subPayload{};
        if (!assets::unpackCookedBinaryEnvelope(asset.bytes, subHdr, subPayload, &animErr)) {
            outErrors.push_back(asset.logicalPath + ": " + animErr);
            return false;
        }
        std::filesystem::path subWrittenPath;
        if (!db.cookCache().storeCookedArtifact(asset.guid, asset.logicalPath, asset.type,
                                                subSchema, subKey, subHdr.payloadSha256,
                                                asset.bytes, subWrittenPath, &animErr)) {
            outErrors.push_back(asset.logicalPath + ": " + animErr);
            return false;
        }
        ++outCooked;
    }
    return true;
}

CookSummary AssetCooker::execute(const CookOptions& options)
{
    CookSummary summary{};

    if (options.verifyOnly) {
        summary.success =
            verifyCookCache(options.outputCacheRoot, summary.verifiedAssets, summary.errors);
        return summary;
    }

    assets::AssetDatabase db(options.sourceRoot, options.outputCacheRoot);
    applyArtifactSalts(db);
    std::string scanErr;
    const bool allowMetaWrites = options.writeMissingMetaSidecars && !options.checkOnly;
    if (!db.scan(allowMetaWrites, &scanErr)) {
        summary.errors.push_back(scanErr);
        return summary;
    }

    std::vector<assets::AssetGuid> topoOrder;
    if (!db.dependencyGraph().topologicalCookOrder(topoOrder, &scanErr)) {
        summary.errors.push_back(scanErr);
        return summary;
    }

    // Optional target filter: restrict to target asset + all its transitive dependencies
    if (!options.targetAssetFilter.empty()) {
        const assets::AssetRecord* targetRec = nullptr;
        const assets::AssetGuid maybeGuid = assets::AssetGuid::parse(options.targetAssetFilter);
        if (maybeGuid.valid()) {
            targetRec = db.findByGuid(maybeGuid);
        } else {
            targetRec = db.findByPath(options.targetAssetFilter);
        }
        if (targetRec == nullptr) {
            summary.errors.push_back("Target asset not found in database: " +
                                     options.targetAssetFilter);
            return summary;
        }
        std::set<assets::AssetGuid> allowed;
        allowed.insert(targetRec->guid);
        for (const assets::AssetGuid& dep :
             db.dependencyGraph().transitiveDependenciesOf(targetRec->guid)) {
            allowed.insert(dep);
        }
        std::vector<assets::AssetGuid> filtered;
        for (const assets::AssetGuid& g : topoOrder) {
            if (allowed.count(g)) {
                filtered.push_back(g);
            }
        }
        topoOrder = std::move(filtered);
    }

    summary.totalAssets = topoOrder.size();

    std::vector<assets::AssetGuid> dirtyPlan;
    if (!db.determineCookPlan(dirtyPlan, options.forceRebuild, &scanErr)) {
        summary.errors.push_back(scanErr);
        return summary;
    }
    const std::set<assets::AssetGuid> dirtySet(dirtyPlan.begin(), dirtyPlan.end());

    if (options.checkOnly) {
        for (const assets::AssetGuid& g : topoOrder) {
            if (dirtySet.count(g)) {
                ++summary.staleAssets;
            } else {
                ++summary.upToDateAssets;
            }
        }
        summary.success = (summary.staleAssets == 0);
        return summary;
    }

    for (const assets::AssetGuid& guid : topoOrder) {
        const assets::AssetRecord* rec = db.findByGuid(guid);
        if (rec == nullptr) {
            continue;
        }

        const std::uint32_t schemaVer =
            assets::AssetDatabase::schemaVersionForType(rec->meta.assetType);
        const assets::Sha256Digest artifactKey = db.computeArtifactKey(guid, schemaVer);

        CookedAssetReport rep{};
        rep.guid = guid;
        rep.logicalPath = rec->logicalPath;
        rep.assetType = rec->meta.assetType;
        rep.artifactKey = artifactKey;

        // 1. Incremental fast-path: up to date in cook cache
        if (!options.forceRebuild && !dirtySet.count(guid)) {
            std::filesystem::path existingPath;
            if (db.cookCache().isUpToDate(guid, schemaVer, artifactKey, &existingPath)) {
                if (const auto* entry = db.cookCache().findEntry(guid)) {
                    rep.cookedPath = existingPath;
                    rep.payloadSha256 = entry->cookedPayloadHash;
                    rep.byteSize = entry->cookedByteSize;
                }
                rep.wasUpToDate = true;
                ++summary.upToDateAssets;
                summary.reports.push_back(std::move(rep));
                // A scene that is already up to date still needs its animation
                // sub-assets present: a cache built before R5-01, or one whose
                // sub-assets were evicted, has the scene but not the clips.
                if (!cookSceneAnimationSubAssets(db, *rec, artifactKey, summary.cookedAssets,
                                                 summary.errors)) {
                    return summary;
                }
                continue;
            }
        }

        // 2. Content-addressed blob restore fast-path (e.g. reverted edit or branch switch)
        if (!options.forceRebuild) {
            std::filesystem::path restoredPath;
            if (db.cookCache().tryRestoreFromBlobCache(guid, rec->logicalPath, rec->meta.assetType,
                                                       schemaVer, artifactKey, restoredPath)) {
                if (const auto* entry = db.cookCache().findEntry(guid)) {
                    rep.cookedPath = restoredPath;
                    rep.payloadSha256 = entry->cookedPayloadHash;
                    rep.byteSize = entry->cookedByteSize;
                }
                rep.restoredFromBlob = true;
                ++summary.restoredFromBlobAssets;
                summary.reports.push_back(std::move(rep));
                // The restored blob is the scene for this content, so its
                // animation artifacts must be regenerated for it rather than
                // left over from whichever version was cooked last.
                if (!cookSceneAnimationSubAssets(db, *rec, artifactKey, summary.cookedAssets,
                                                 summary.errors)) {
                    return summary;
                }
                continue;
            }
        }

        // 3. Full deterministic cook
        std::vector<std::uint8_t> cookedBytes;
        std::string cookErr;
        if (!cookSingleAsset(db, *rec, cookedBytes, &rep, &cookErr)) {
            summary.errors.push_back(rec->logicalPath + ": " + cookErr);
            return summary;
        }

        assets::CookedBinaryHeader hdr{};
        std::span<const std::uint8_t> payload{};
        if (!assets::unpackCookedBinaryEnvelope(cookedBytes, hdr, payload, &cookErr)) {
            summary.errors.push_back(rec->logicalPath +
                                     " internal verification failed: " + cookErr);
            return summary;
        }

        std::filesystem::path writtenPath;
        if (!db.cookCache().storeCookedArtifact(guid, rec->logicalPath, rec->meta.assetType,
                                                schemaVer, artifactKey, hdr.payloadSha256,
                                                cookedBytes, writtenPath, &cookErr)) {
            summary.errors.push_back(rec->logicalPath + ": " + cookErr);
            return summary;
        }

        rep.cookedPath = writtenPath;
        rep.payloadSha256 = hdr.payloadSha256;
        rep.byteSize = static_cast<std::uint64_t>(cookedBytes.size());
        ++summary.cookedAssets;
        summary.reports.push_back(std::move(rep));

        if (!cookSceneAnimationSubAssets(db, *rec, artifactKey, summary.cookedAssets,
                                         summary.errors)) {
            return summary;
        }
    }

    std::string manifestErr;
    if (!db.cookCache().saveManifest(&manifestErr)) {
        summary.errors.push_back(manifestErr);
        return summary;
    }

    if (!options.outputPakPath.empty()) {
        std::string pakErr;
        if (!assets::PakArchiveWriter::buildFromCookCache(
                options.outputCacheRoot, options.outputPakPath, &summary.packedAssets, &pakErr)) {
            summary.errors.push_back(pakErr);
            return summary;
        }
    }
    summary.success = summary.errors.empty();
    return summary;
}

} // namespace ge::cook
