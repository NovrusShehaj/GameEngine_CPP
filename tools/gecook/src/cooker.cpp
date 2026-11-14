// tools/gecook/src/cooker.cpp
#include "gecook/cooker.h"

#include "assets/pak_archive.h"
#include "resources/tga_decoder.h"

#include <basisu_transcoder.h>
#include <fastgltf/core.hpp>
#include <fastgltf/glm_element_traits.hpp>
#include <fastgltf/tools.hpp>
#include <fastgltf/types.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <mikktspace.h>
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

bool readFileBytes(const std::filesystem::path& path, std::vector<std::uint8_t>& outBytes,
                   std::string* outError)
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

bool readFileText(const std::filesystem::path& path, std::string& outText, std::string* outError)
{
    std::vector<std::uint8_t> bytes;
    if (!readFileBytes(path, bytes, outError)) {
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

bool parseDoubles(std::string_view sv, std::size_t expectedCount, double* outValues)
{
    const auto toks = splitTokens(sv, ',');
    if (toks.size() != expectedCount) {
        return false;
    }
    for (std::size_t i = 0; i < expectedCount; ++i) {
        const std::string s(toks[i]);
        char* endPtr = nullptr;
        const double v = std::strtod(s.c_str(), &endPtr);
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
    if (!readFileBytes(record.absoluteSourcePath, rawBytes, outError)) {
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
            TgaImage tga{};
            std::string tgaErr;
            if (decodeTga(rawBytes.data(), rawBytes.size(), tga, tgaErr)) {
                width = tga.width;
                height = tga.height;
                rgba = std::move(tga.pixels);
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
    if (!readFileText(record.absoluteSourcePath, text, outError)) {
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

    // Ensure `canonCur` resides within `canonRoot`
    const std::filesystem::path relCheck = std::filesystem::relative(canonCur, canonRoot, ec);
    if (ec || relCheck.empty() || relCheck.native().starts_with("..")) {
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
    if (!readFileText(canonCur, raw, outError)) {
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
        if (!readFileText(record.absoluteSourcePath, manifestText, outError)) {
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

bool cookGltfSceneRecord(const assets::AssetDatabase& db, const assets::AssetRecord& record,
                         std::vector<std::uint8_t>& outBytes, CookedAssetReport* outReport,
                         std::string* outError)
{
    constexpr auto kExtensions = fastgltf::Extensions::KHR_lights_punctual |
                                 fastgltf::Extensions::KHR_materials_unlit |
                                 fastgltf::Extensions::KHR_texture_basisu;

    fastgltf::Parser parser(kExtensions);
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

            std::vector<std::uint32_t> primIndices;
            if (prim.indicesAccessor.has_value()) {
                const auto& idxAcc = gltf.accessors[*prim.indicesAccessor];
                primIndices.resize(idxAcc.count);
                fastgltf::iterateAccessorWithIndex<std::uint32_t>(
                    gltf, idxAcc, [&](std::uint32_t vIdx, std::size_t i) {
                        primIndices[i] = static_cast<std::uint32_t>(baseVert) + vIdx;
                    });
            } else {
                primIndices.resize(posAcc.count);
                for (std::size_t i = 0; i < posAcc.count; ++i) {
                    primIndices[i] = static_cast<std::uint32_t>(baseVert + i);
                }
            }
            if (primIndices.empty()) {
                continue;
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

    outBytes = scene.serialize();
    return true;
}

bool cookDeclarativeSceneRecord(const assets::AssetDatabase& db, const assets::AssetRecord& record,
                                std::vector<std::uint8_t>& outBytes, std::string* outError)
{
    std::string text;
    if (!readFileText(record.absoluteSourcePath, text, outError)) {
        return false;
    }

    assets::CookedSceneData scene{};
    scene.guid = record.guid;
    scene.name = std::filesystem::path(record.logicalPath).stem().string();

    enum class Section : std::uint8_t { Header, Node, Light };
    Section curSec = Section::Header;
    std::unordered_map<std::string, std::int32_t> nodeNameMap;

    auto resolveGuidRef = [&](std::string_view val) -> assets::AssetGuid {
        if (const auto* r = resolveReferenceInDb(db, record, val)) {
            return r->guid;
        }
        return assets::AssetGuid::parse(val);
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
            if (line == "[node]") {
                curSec = Section::Node;
                scene.nodes.emplace_back();
            } else if (line == "[light]") {
                curSec = Section::Light;
                scene.lights.emplace_back();
            } else {
                const std::size_t eq = line.find('=');
                if (eq == std::string_view::npos) {
                    if (outError != nullptr) {
                        *outError = "Malformed .scene line " + std::to_string(lineNum);
                    }
                    return false;
                }
                const std::string key = toLowerAscii(trimView(line.substr(0, eq)));
                const std::string_view val = trimView(line.substr(eq + 1));

                if (curSec == Section::Header) {
                    if (key == "name") {
                        scene.name = std::string(val);
                    }
                } else if (curSec == Section::Node) {
                    auto& n = scene.nodes.back();
                    if (key == "name") {
                        n.name = std::string(val);
                        nodeNameMap[n.name] = static_cast<std::int32_t>(scene.nodes.size() - 1u);
                    } else if (key == "parent") {
                        const std::string pName(val);
                        if (nodeNameMap.count(pName)) {
                            n.parentIndex = nodeNameMap[pName];
                        } else {
                            n.parentIndex = parseInt32OrZero(pName);
                        }
                    } else if (key == "position") {
                        double p[3]{};
                        if (!parseDoubles(val, 3, p)) {
                            return false;
                        }
                        n.translation = glm::dvec3(p[0], p[1], p[2]);
                    } else if (key == "rotation") {
                        float q[4]{};
                        if (!parseFloats(val, 4, q)) {
                            return false;
                        }
                        n.rotation = glm::quat(q[0], q[1], q[2], q[3]);
                    } else if (key == "euler_deg") {
                        float e[3]{};
                        if (!parseFloats(val, 3, e)) {
                            return false;
                        }
                        n.rotation = glm::quat(glm::radians(glm::vec3(e[0], e[1], e[2])));
                    } else if (key == "scale") {
                        float s[3]{};
                        if (!parseFloats(val, 3, s)) {
                            return false;
                        }
                        n.scale = glm::vec3(s[0], s[1], s[2]);
                    } else if (key == "mesh") {
                        n.externalMeshGuid = resolveGuidRef(val);
                    } else if (key == "materials" || key == "material") {
                        for (const auto tok : splitTokens(val, ',')) {
                            const assets::AssetGuid mg = resolveGuidRef(tok);
                            if (mg.valid()) {
                                n.externalMaterialGuids.push_back(mg);
                            }
                        }
                    } else if (key == "audio") {
                        n.audioGuid = resolveGuidRef(val);
                    } else if (key == "light_index") {
                        n.lightIndex = parseInt32OrZero(val);
                    } else if (key == "casts_shadows") {
                        if (!parseBoolValue(val, n.castsShadows)) {
                            return false;
                        }
                    } else if (key == "visible") {
                        if (!parseBoolValue(val, n.visible)) {
                            return false;
                        }
                    }
                } else if (curSec == Section::Light) {
                    auto& l = scene.lights.back();
                    if (key == "type") {
                        const std::string lt = toLowerAscii(val);
                        if (lt == "directional") {
                            l.type = 0u;
                        } else if (lt == "spot") {
                            l.type = 2u;
                        } else {
                            l.type = 1u;
                        }
                    } else if (key == "color") {
                        float c[3]{};
                        if (!parseFloats(val, 3, c)) {
                            return false;
                        }
                        l.color = glm::vec3(c[0], c[1], c[2]);
                    } else if (key == "intensity") {
                        if (!parseFloats(val, 1, &l.intensity)) {
                            return false;
                        }
                    } else if (key == "range") {
                        if (!parseFloats(val, 1, &l.range)) {
                            return false;
                        }
                    } else if (key == "inner_cone_deg") {
                        float deg = 20.0f;
                        if (!parseFloats(val, 1, &deg)) {
                            return false;
                        }
                        l.innerConeRadians = glm::radians(deg);
                    } else if (key == "outer_cone_deg") {
                        float deg = 35.0f;
                        if (!parseFloats(val, 1, &deg)) {
                            return false;
                        }
                        l.outerConeRadians = glm::radians(deg);
                    } else if (key == "direction") {
                        float d[3]{};
                        if (!parseFloats(val, 3, d)) {
                            return false;
                        }
                        l.direction = glm::vec3(d[0], d[1], d[2]);
                    } else if (key == "casts_shadows") {
                        if (!parseBoolValue(val, l.castsShadows)) {
                            return false;
                        }
                    }
                }
            }
        }
        if (lineEnd == std::string_view::npos) {
            break;
        }
        lineStart = lineEnd + 1;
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
    return cookDeclarativeSceneRecord(db, record, outBytes, outError);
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

CookSummary AssetCooker::execute(const CookOptions& options)
{
    CookSummary summary{};

    if (options.verifyOnly) {
        summary.success =
            verifyCookCache(options.outputCacheRoot, summary.verifiedAssets, summary.errors);
        return summary;
    }

    assets::AssetDatabase db(options.sourceRoot, options.outputCacheRoot);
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
