// engine/src/render/scene_renderer.cpp
// M3-05, M3-06, M3-07, M3-08 Unified Clustered Forward+ 3D Scene Renderer.
#include "render/scene_renderer.h"

#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <utility>

namespace ge::render
{

namespace
{

const char* kDepthPrepassVertGlsl = R"(#version 460 core
layout(location = 0) in vec3 aPosition;
layout(location = 3) in vec2 aUV;

layout(std140, binding = 0) uniform FrameUniforms {
    mat4 uView;
    mat4 uProj;
    mat4 uViewProj;
    mat4 uInvProj;
    mat4 uInvViewProj;
    mat4 uPrevViewProj;
    vec4 uScreenAndCluster;
    ivec4 uClusterGridAndCounts;
    vec4 uClusterScaleBias;
    vec4 uSunDirAndIntensity;
    vec4 uSunColorAndShadow;
    mat4 uCascadeShadowUv[4];
    vec4 uCascadeSplits;
    vec4 uFogColorAndDensity;
    vec4 uFogHeightAndParams;
    vec4 uIblAndShadowParams;
};

struct InstanceData {
    mat4 model;
    mat4 prevModel;
    mat4 normalMatrix;
};

layout(std430, binding = 0) readonly buffer InstanceBuffer {
    InstanceData instances[];
};

invariant gl_Position;
out vec2 vUV;

void main() {
    vUV = aUV;
    vec4 worldRel = instances[gl_BaseInstance + gl_InstanceID].model * vec4(aPosition, 1.0);
    gl_Position = uViewProj * worldRel;
}
)";

const char* kDepthPrepassFragGlsl = R"(#version 460 core
layout(binding = 0) uniform sampler2D uBaseColorTex;

uniform int uAlphaMaskEnable;
uniform float uAlphaCutoff;
// baseColorFactor.a: the forward pass tests texture alpha times this factor, so
// the prepass must too, or it writes depth the forward pass then discards.
uniform float uBaseColorAlpha;

in vec2 vUV;

void main() {
    if (uAlphaMaskEnable != 0) {
        if (texture(uBaseColorTex, vUV).a * uBaseColorAlpha < uAlphaCutoff) {
            discard;
        }
    }
}
)";

const char* kPbrForwardVertGlsl = R"(#version 460 core
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec4 aTangent;
layout(location = 3) in vec2 aUV;

layout(std140, binding = 0) uniform FrameUniforms {
    mat4 uView;
    mat4 uProj;
    mat4 uViewProj;
    mat4 uInvProj;
    mat4 uInvViewProj;
    mat4 uPrevViewProj;
    vec4 uScreenAndCluster;
    ivec4 uClusterGridAndCounts;
    vec4 uClusterScaleBias;
    vec4 uSunDirAndIntensity;
    vec4 uSunColorAndShadow;
    mat4 uCascadeShadowUv[4];
    vec4 uCascadeSplits;
    vec4 uFogColorAndDensity;
    vec4 uFogHeightAndParams;
    vec4 uIblAndShadowParams;
};

struct InstanceData {
    mat4 model;
    mat4 prevModel;
    mat4 normalMatrix;
};

layout(std430, binding = 0) readonly buffer InstanceBuffer {
    InstanceData instances[];
};

invariant gl_Position;
out vec3 vCamRelPos;
out vec3 vViewPos;
out vec3 vNormal;
out vec4 vTangent;
out vec2 vUV;

void main() {
    InstanceData inst = instances[gl_BaseInstance + gl_InstanceID];
    vec4 worldRel = inst.model * vec4(aPosition, 1.0);
    vec4 viewPos = uView * worldRel;

    vCamRelPos = worldRel.xyz;
    vViewPos = viewPos.xyz;
    mat3 nrmMat = mat3(inst.normalMatrix);
    vNormal = normalize(nrmMat * aNormal);
    vTangent = vec4(normalize(nrmMat * aTangent.xyz), aTangent.w);
    vUV = aUV;

    gl_Position = uViewProj * worldRel;
}
)";

const char* kPbrForwardFragGlsl = R"(#version 460 core
#ifndef ALPHA_MASK
layout(early_fragment_tests) in;
#endif
layout(std140, binding = 0) uniform FrameUniforms {
    mat4 uView;
    mat4 uProj;
    mat4 uViewProj;
    mat4 uInvProj;
    mat4 uInvViewProj;
    mat4 uPrevViewProj;
    vec4 uScreenAndCluster;
    ivec4 uClusterGridAndCounts;
    vec4 uClusterScaleBias;
    vec4 uSunDirAndIntensity;
    vec4 uSunColorAndShadow;
    mat4 uCascadeShadowUv[4];
    vec4 uCascadeSplits;
    vec4 uFogColorAndDensity;
    vec4 uFogHeightAndParams;
    vec4 uIblAndShadowParams;
};

layout(std140, binding = 1) uniform MaterialUniforms {
    vec4 uBaseColorFactor;
    vec4 uEmissiveAndNormalScale;
    vec4 uPbrParams;   // x=metallic, y=roughness, z=aoStrength, w=alphaCutoff
    ivec4 uMatFlags;   // x=alphaMode, y=isBc5Normal, z=hasNormalTex, w=unlit
};

struct PointSpotLight {
    vec4 posAndRange;
    vec4 viewPosAndType;
    vec4 colorAndIntensity;
    vec4 dirAndInnerCos;
    vec4 viewDirAndOuterCos;
    vec4 shadowAtlasRect;
    mat4 shadowViewProj;
};

layout(std430, binding = 1) readonly buffer LightBuffer {
    PointSpotLight lights[];
};

layout(std430, binding = 2) readonly buffer ClusterGridBuffer {
    uvec2 clusterGrid[];
};

layout(std430, binding = 3) readonly buffer ClusterIndexBuffer {
    uint clusterLightIndices[];
};

layout(binding = 0) uniform sampler2D uBaseColorTex;
layout(binding = 1) uniform sampler2D uMetallicRoughnessTex;
layout(binding = 2) uniform sampler2D uNormalTex;
layout(binding = 3) uniform sampler2D uOcclusionTex;
layout(binding = 4) uniform sampler2D uEmissiveTex;
layout(binding = 5) uniform sampler2DArrayShadow uCsmShadowArray;
layout(binding = 6) uniform sampler2DShadow uLocalShadowAtlas;
layout(binding = 7) uniform samplerCube uIrradianceCube;
layout(binding = 8) uniform samplerCube uPrefilterCube;
layout(binding = 9) uniform sampler2D uBrdfLut;
layout(binding = 10) uniform sampler2D uSsaoTex;

in vec3 vCamRelPos;
in vec3 vViewPos;
in vec3 vNormal;
in vec4 vTangent;
in vec2 vUV;

out vec4 FragColor;

const float PI = 3.14159265359;

float distributionGGX(vec3 N, vec3 H, float roughness) {
    float a = roughness * roughness;
    float a2 = a * a;
    float NdotH = max(dot(N, H), 0.0);
    float denom = (NdotH * NdotH * (a2 - 1.0) + 1.0);
    return a2 / max(PI * denom * denom, 1e-6);
}

float geometrySchlickGGX(float NdotV, float roughness) {
    float r = roughness + 1.0;
    float k = (r * r) / 8.0;
    return NdotV / max(NdotV * (1.0 - k) + k, 1e-5);
}

float geometrySmith(vec3 N, vec3 V, vec3 L, float roughness) {
    return geometrySchlickGGX(max(dot(N, V), 0.0), roughness) *
           geometrySchlickGGX(max(dot(N, L), 0.0), roughness);
}

vec3 fresnelSchlick(float cosTheta, vec3 F0) {
    float t = clamp(1.0 - cosTheta, 0.0, 1.0);
    float t2 = t * t;
    return F0 + (1.0 - F0) * (t2 * t2 * t);
}

vec3 fresnelSchlickRoughness(float cosTheta, vec3 F0, float roughness) {
    float t = clamp(1.0 - cosTheta, 0.0, 1.0);
    float t2 = t * t;
    return F0 + (max(vec3(1.0 - roughness), F0) - F0) * (t2 * t2 * t);
}

vec3 evaluateBrdf(vec3 N, vec3 V, vec3 L, vec3 albedo, float metallic, float roughness, vec3 F0) {
    vec3 H = normalize(V + L);
    float NDF = distributionGGX(N, H, roughness);
    float G = geometrySmith(N, V, L, roughness);
    vec3 F = fresnelSchlick(max(dot(H, V), 0.0), F0);

    vec3 kD = (vec3(1.0) - F) * (1.0 - metallic);
    float NdotL = max(dot(N, L), 0.0);
    float NdotV = max(dot(N, V), 1e-4);
    vec3 specular = (NDF * G * F) / max(4.0 * NdotV * NdotL, 1e-4);
    return (kD * albedo / PI + specular) * NdotL;
}

float sampleDirectionalShadow(vec3 camRelPos, vec3 geomNormal, vec3 toSun, float positiveViewDepth) {
    int layer = 3;
    if (positiveViewDepth < uCascadeSplits.x) {
        layer = 0;
    } else if (positiveViewDepth < uCascadeSplits.y) {
        layer = 1;
    } else if (positiveViewDepth < uCascadeSplits.z) {
        layer = 2;
    }

    float cosTheta = clamp(dot(geomNormal, toSun), 0.0, 1.0);
    float sinTheta = sqrt(max(0.0, 1.0 - cosTheta * cosTheta));
    float nrmBias = uIblAndShadowParams.z * (1.0 + 0.85 * float(layer));
    vec3 biasedPos = camRelPos + geomNormal * (nrmBias * (0.55 + 1.65 * sinTheta)) +
                     toSun * (nrmBias * 0.65);
    vec4 shadowCoord = uCascadeShadowUv[layer] * vec4(biasedPos, 1.0);
    vec3 proj = shadowCoord.xyz / max(shadowCoord.w, 1e-6);
    if (proj.x <= 0.0 || proj.x >= 1.0 || proj.y <= 0.0 || proj.y >= 1.0 || proj.z >= 1.0) {
        return 1.0;
    }

    float zBias = (0.0009 + 0.0024 * (1.0 - cosTheta)) * (1.0 + 0.35 * float(layer));

    // 4-tap rotated Poisson hardware bilinear PCF (4 x 2x2 = 16 hardware depth comparisons)
    vec2 texelSize = uIblAndShadowParams.w / vec2(textureSize(uCsmShadowArray, 0).xy);
    float shadow = 0.0;
    const vec2 kPoisson4[4] = vec2[](
        vec2(-0.613,  0.354),
        vec2( 0.354,  0.613),
        vec2( 0.613, -0.354),
        vec2(-0.354, -0.613));
    for (int i = 0; i < 4; ++i) {
        vec2 uv = proj.xy + kPoisson4[i] * texelSize;
        shadow += texture(uCsmShadowArray, vec4(uv, float(layer), proj.z - zBias));
    }
    return shadow * 0.25;
}

float sampleLocalShadowByIndex(uint lightIdx, vec4 atlasRect, vec3 camRelPos, vec3 geomNormal, vec3 L) {
    vec3 biasedPos = camRelPos + geomNormal * 0.015 * (1.0 - 0.5 * max(dot(geomNormal, L), 0.0));
    vec4 sc = lights[lightIdx].shadowViewProj * vec4(biasedPos, 1.0);
    if (sc.w <= 1e-4) {
        return 1.0;
    }
    vec3 proj = sc.xyz / sc.w;
    if (proj.x <= 0.002 || proj.x >= 0.998 || proj.y <= 0.002 || proj.y >= 0.998 || proj.z >= 1.0) {
        return 1.0;
    }
    vec2 atlasUv = atlasRect.xy + proj.xy * atlasRect.zw;
    vec2 atlasTexel = 1.0 / vec2(textureSize(uLocalShadowAtlas, 0));
    float s = 0.0;
    s += texture(uLocalShadowAtlas, vec3(atlasUv, proj.z - 0.0012));
    s += texture(uLocalShadowAtlas, vec3(atlasUv + vec2( atlasTexel.x, 0.0), proj.z - 0.0012));
    s += texture(uLocalShadowAtlas, vec3(atlasUv + vec2(-atlasTexel.x, 0.0), proj.z - 0.0012));
    s += texture(uLocalShadowAtlas, vec3(atlasUv + vec2(0.0,  atlasTexel.y), proj.z - 0.0012));
    s += texture(uLocalShadowAtlas, vec3(atlasUv + vec2(0.0, -atlasTexel.y), proj.z - 0.0012));
    return s * 0.2;
}

void main() {
    vec4 baseSample = texture(uBaseColorTex, vUV) * uBaseColorFactor;
#ifdef ALPHA_MASK
    if (baseSample.a < uPbrParams.w) {
        discard;
    }
#endif
    if (uMatFlags.w != 0) {
        FragColor = vec4(baseSample.rgb + uEmissiveAndNormalScale.rgb, baseSample.a);
        return;
    }

    vec3 albedo = baseSample.rgb;
    vec4 mrSample = texture(uMetallicRoughnessTex, vUV);
    float metallic = clamp(mrSample.b * uPbrParams.x, 0.0, 1.0);
    float roughness = clamp(mrSample.g * uPbrParams.y, 0.045, 1.0);

    vec3 geomN = normalize(gl_FrontFacing ? vNormal : -vNormal);
    vec3 N = geomN;
    if (uMatFlags.z != 0) {
        vec3 T = normalize(vTangent.xyz - geomN * dot(geomN, vTangent.xyz));
        vec3 B = cross(geomN, T) * vTangent.w;
        mat3 TBN = mat3(T, B, geomN);
        vec2 nXY = texture(uNormalTex, vUV).rg * 2.0 - 1.0;
        nXY *= uEmissiveAndNormalScale.w;
        float nZ = (uMatFlags.y != 0)
            ? sqrt(max(0.0, 1.0 - dot(nXY, nXY)))
            : (texture(uNormalTex, vUV).b * 2.0 - 1.0);
        N = normalize(TBN * vec3(nXY, max(nZ, 1e-3)));
    }

    // Camera sits at (0,0,0) in camera-relative world space (D-13)!
    vec3 V = normalize(-vCamRelPos);
    vec3 R = reflect(-V, N);
    vec3 F0 = mix(vec3(0.04), albedo, metallic);

    vec3 directLo = vec3(0.0);

    // 1. Directional Sun + CSM Shadows
    if (uSunDirAndIntensity.w > 0.0) {
        vec3 L = normalize(uSunDirAndIntensity.xyz);
        float NdotL = max(dot(N, L), 0.0);
        if (NdotL > 0.0) {
            float shadow = 1.0;
            if (uSunColorAndShadow.w > 0.5) {
                shadow = sampleDirectionalShadow(vCamRelPos, geomN, L, max(-vViewPos.z, 0.0));
            }
            vec3 radiance = uSunColorAndShadow.rgb * uSunDirAndIntensity.w;
            directLo += evaluateBrdf(N, V, L, albedo, metallic, roughness, F0) * radiance * shadow;
        }
    }

    // 2. Clustered Point & Spot Lights + Local Shadow Atlas
    float posViewZ = clamp(-vViewPos.z, uScreenAndCluster.z, uScreenAndCluster.w);
    uint sliceZ = uint(clamp(
        floor(log(posViewZ) * uClusterScaleBias.x + uClusterScaleBias.y),
        0.0, float(uClusterGridAndCounts.z - 1)));
    uvec2 tileXY = uvec2(clamp(
        floor((gl_FragCoord.xy / max(uScreenAndCluster.xy, vec2(1.0))) * vec2(uClusterGridAndCounts.xy)),
        vec2(0.0), vec2(uClusterGridAndCounts.xy - ivec2(1))));
    uint clusterIdx = (sliceZ * uint(uClusterGridAndCounts.y) + tileXY.y) *
                      uint(uClusterGridAndCounts.x) + tileXY.x;

    uvec2 gridCell = clusterGrid[clusterIdx];
    for (uint i = 0u; i < gridCell.y; ++i) {
        uint lightIdx = clusterLightIndices[gridCell.x + i];
        vec4 posAndRange = lights[lightIdx].posAndRange;
        vec3 toLight = posAndRange.xyz - vCamRelPos;
        float distSq = dot(toLight, toLight);
        float range = max(posAndRange.w, 1e-3);
        if (distSq >= range * range) {
            continue;
        }

        float invDist = inversesqrt(max(distSq, 1e-6));
        vec3 L = toLight * invDist;
        float NdotL = max(dot(N, L), 0.0);
        if (NdotL <= 0.0) {
            continue;
        }

        float ratio2 = distSq / (range * range);
        float window = max(1.0 - ratio2 * ratio2, 0.0);
        float atten = (window * window) / (distSq + 1.0);

        if (lights[lightIdx].viewPosAndType.w > 1.5) {
            vec4 dirInner = lights[lightIdx].dirAndInnerCos;
            float outerCos = lights[lightIdx].viewDirAndOuterCos.w;
            float theta = dot(-L, normalize(dirInner.xyz));
            atten *= smoothstep(outerCos, max(dirInner.w, outerCos + 1e-3), theta);
            if (atten <= 1e-5) {
                continue;
            }
        }

        float localShadow = 1.0;
        vec4 atlasRect = lights[lightIdx].shadowAtlasRect;
        if (atlasRect.z > 0.0) {
            localShadow = sampleLocalShadowByIndex(lightIdx, atlasRect, vCamRelPos, geomN, L);
        }
        vec4 colInt = lights[lightIdx].colorAndIntensity;
        vec3 radiance = colInt.rgb * (colInt.w * atten * localShadow);
        directLo += evaluateBrdf(N, V, L, albedo, metallic, roughness, F0) * radiance;
    }

    // 3. Split-Sum Image-Based Lighting + Material AO * SSAO
    vec2 screenUv = gl_FragCoord.xy / max(uScreenAndCluster.xy, vec2(1.0));
    float ssao = mix(1.0, texture(uSsaoTex, screenUv).r, uIblAndShadowParams.y);
    float matAo = mix(1.0, texture(uOcclusionTex, vUV).r, uPbrParams.z);
    float combinedAo = ssao * matAo;

    vec3 F_ibl = fresnelSchlickRoughness(max(dot(N, V), 0.0), F0, roughness);
    vec3 kD_ibl = (1.0 - F_ibl) * (1.0 - metallic);
    vec3 irradiance = texture(uIrradianceCube, N).rgb;
    vec3 diffuseIbl = irradiance * albedo;

    vec3 prefilteredColor = textureLod(uPrefilterCube, R, roughness * 4.0).rgb;
    vec2 brdf = texture(uBrdfLut, vec2(max(dot(N, V), 0.0), roughness)).rg;
    vec3 specularIbl = prefilteredColor * (F_ibl * brdf.x + brdf.y);

    vec3 ambient = (kD_ibl * diffuseIbl + specularIbl) * combinedAo * uIblAndShadowParams.x;

    // 4. Emissive (skip anisotropic texture fetch when emissiveFactor is zero)
    vec3 emissive = vec3(0.0);
    if (dot(uEmissiveAndNormalScale.rgb, uEmissiveAndNormalScale.rgb) > 1e-6) {
        emissive = texture(uEmissiveTex, vUV).rgb * uEmissiveAndNormalScale.rgb;
    }
    vec3 color = ambient + directLo + emissive;

    // 5. Exponential Distance & Height Fog with Sun Inscattering (M3-07)
    if (uFogHeightAndParams.w > 0.5 && uFogColorAndDensity.w > 0.0) {
        float viewDist = length(vCamRelPos);
        float worldHeight = uFogHeightAndParams.z + vCamRelPos.y;
        float heightFactor = exp(-max(0.0, worldHeight - uFogHeightAndParams.x) * uFogHeightAndParams.y);
        float fogOpticalDepth = viewDist * uFogColorAndDensity.w * mix(0.35, 1.0, heightFactor);
        float fogTransmittance = exp(-fogOpticalDepth);
        vec3 fogCol = uFogColorAndDensity.rgb;
        if (uSunDirAndIntensity.w > 0.0) {
            float sunAlign = max(dot(-V, normalize(uSunDirAndIntensity.xyz)), 0.0);
            fogCol = mix(fogCol, uSunColorAndShadow.rgb, pow(sunAlign, 8.0) * 0.35);
        }
        color = mix(fogCol, color, clamp(fogTransmittance, 0.0, 1.0));
    }

    FragColor = vec4(color, baseSample.a);
}
)";

const char* kSkyboxVertGlsl = R"(#version 460 core
layout(location = 0) in vec3 aPosition;

layout(std140, binding = 0) uniform FrameUniforms {
    mat4 uView;
    mat4 uProj;
    mat4 uViewProj;
    mat4 uInvProj;
    mat4 uInvViewProj;
    mat4 uPrevViewProj;
    vec4 uScreenAndCluster;
    ivec4 uClusterGridAndCounts;
    vec4 uClusterScaleBias;
    vec4 uSunDirAndIntensity;
    vec4 uSunColorAndShadow;
    mat4 uCascadeShadowUv[4];
    vec4 uCascadeSplits;
    vec4 uFogColorAndDensity;
    vec4 uFogHeightAndParams;
    vec4 uIblAndShadowParams;
};

out vec3 vDir;

void main() {
    vDir = aPosition;
    mat4 rotView = mat4(mat3(uView));
    vec4 clip = uProj * rotView * vec4(aPosition, 1.0);
    gl_Position = clip.xyww;
}
)";

const char* kSkyboxFragGlsl = R"(#version 460 core
layout(binding = 0) uniform samplerCube uEnvCube;

in vec3 vDir;
out vec4 FragColor;

void main() {
    vec3 col = textureLod(uEnvCube, normalize(vDir), 0.0).rgb;
    FragColor = vec4(col, 1.0);
}
)";

const char* kPresentVertGlsl = R"(#version 460 core
out vec2 vUV;
void main() {
    vec2 pos = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    vUV = pos;
    gl_Position = vec4(pos * 2.0 - 1.0, 0.0, 1.0);
}
)";

const char* kPresentFragGlsl = R"(#version 460 core
layout(binding = 0) uniform sampler2D uFinalLdrTex;
in vec2 vUV;
out vec4 FragColor;
void main() {
    FragColor = vec4(texture(uFinalLdrTex, vUV).rgb, 1.0);
}
)";

struct FrustumPlanes {
    std::array<glm::vec4, 6> planes{};

    static FrustumPlanes fromViewProj(const glm::mat4& vp) noexcept
    {
        FrustumPlanes f;
        const glm::mat4 t = glm::transpose(vp);
        f.planes[0] = t[3] + t[0]; // Left
        f.planes[1] = t[3] - t[0]; // Right
        f.planes[2] = t[3] + t[1]; // Bottom
        f.planes[3] = t[3] - t[1]; // Top
        f.planes[4] = t[3] + t[2]; // Near
        f.planes[5] = t[3] - t[2]; // Far
        for (glm::vec4& p : f.planes) {
            const float len = glm::length(glm::vec3(p));
            if (len > 1e-6f) {
                p /= len;
            }
        }
        return f;
    }

    bool intersectsSphere(const glm::vec3& center, float radius) const noexcept
    {
        for (const glm::vec4& p : planes) {
            if (glm::dot(glm::vec3(p), center) + p.w < -radius) {
                return false;
            }
        }
        return true;
    }
};

struct SortableSubDraw {
    std::uint64_t sortKey = 0;
    std::uint32_t objectIndex = 0;
    std::uint32_t lodIndex = 0;
    std::uint32_t subMeshIndex = 0;
    Material* material = nullptr;
};

} // namespace

SceneRenderer::SceneRenderer(rhi::IDevice& device, JobSystem& jobs, SceneRendererConfig config)
    : m_device(device), m_jobs(jobs), m_config(config), m_shaders(m_device),
      m_transientPool(m_device), m_frameGraph(m_device, m_transientPool),
      m_defaultMaterials(DefaultMaterialResources::create(m_device)),
      m_clusteredLights(m_device, m_shaders), m_shadows(m_device, m_shaders),
      m_iblGen(m_device, m_shaders), m_post(m_device, m_shaders), m_debugDraw(m_device, m_shaders)
{
    m_config.width = std::max(1u, m_config.width);
    m_config.height = std::max(1u, m_config.height);
    setMsaaSamples(m_config.msaaSamples);

    rhi::BufferDesc frameUboDesc;
    frameUboDesc.size = sizeof(FrameUniformBlock);
    frameUboDesc.usage = rhi::BufferUsage::Uniform;
    frameUboDesc.memoryAccess = rhi::MemoryAccess::CpuToGpuPersistent;
    frameUboDesc.debugName = "UBO:FrameUniforms";
    m_frameUbo = m_device.createBuffer(frameUboDesc);

    ensureInstanceCapacity(std::max(1024u, m_config.maxInstances));

    m_skyCube = MeshBuilder::createCube(m_device, 1.0f, false);

    rhi::SamplerDesc presSamp;
    presSamp.minFilter = rhi::FilterMode::Linear;
    presSamp.magFilter = rhi::FilterMode::Linear;
    presSamp.useMipmaps = false;
    presSamp.wrapU = rhi::WrapMode::ClampToEdge;
    presSamp.wrapV = rhi::WrapMode::ClampToEdge;
    presSamp.debugName = "SceneRenderer:PresentSampler";
    m_presentSampler = m_device.createSampler(presSamp);

    buildPipelines();
    m_iblEnv = m_iblGen.generateProceduralSky();
}

void SceneRenderer::resize(std::uint32_t width, std::uint32_t height)
{
    if (width == 0 || height == 0) {
        return;
    }
    if (m_config.width == width && m_config.height == height) {
        return;
    }
    m_config.width = width;
    m_config.height = height;
    m_transientPool.clear();
    m_post.resetTemporalHistory();
}

void SceneRenderer::setMsaaSamples(std::uint32_t samples)
{
    const std::uint32_t maxHw = std::max(1u, m_device.capabilities().maxSamples);
    std::uint32_t clamped = std::min(samples, maxHw);
    if (clamped >= 8u) {
        clamped = 8u;
    } else if (clamped >= 4u) {
        clamped = 4u;
    } else if (clamped >= 2u) {
        clamped = 2u;
    } else {
        clamped = 1u;
    }
    if (m_config.msaaSamples != clamped) {
        m_config.msaaSamples = clamped;
        m_transientPool.clear();
    }
}

void SceneRenderer::setEnvironment(IblEnvironment env)
{
    m_iblEnv = std::move(env);
}

void SceneRenderer::ensureInstanceCapacity(std::size_t requiredInstances)
{
    if (m_instanceSsbo && requiredInstances <= m_instanceCapacity) {
        return;
    }
    m_instanceCapacity = std::max<std::size_t>(requiredInstances, m_instanceCapacity * 2u);
    m_instanceCapacity = std::max<std::size_t>(m_instanceCapacity, 1024u);

    rhi::BufferDesc desc;
    desc.size = m_instanceCapacity * sizeof(GpuInstanceData);
    desc.usage = rhi::BufferUsage::Storage;
    desc.memoryAccess = rhi::MemoryAccess::CpuToGpuPersistent;
    desc.debugName = "SSBO:Instances";
    m_instanceSsbo = m_device.createBuffer(desc);
}

void SceneRenderer::buildPipelines()
{
    m_depthPrepassShader = m_shaders.compileGraphicsFromSource(
        "ForwardPlus:DepthPrepass", kDepthPrepassVertGlsl, kDepthPrepassFragGlsl);

    rhi::GraphicsPipelineDesc depthDesc;
    depthDesc.shader = m_depthPrepassShader->sharedProgram();
    depthDesc.vertexLayout = Vertex::layout();
    depthDesc.topology = rhi::PrimitiveTopology::Triangles;
    depthDesc.raster.cullMode = rhi::CullMode::Back;
    depthDesc.depthStencil.depthTestEnable = true;
    depthDesc.depthStencil.depthWriteEnable = true;
    depthDesc.depthStencil.depthCompareOp = rhi::CompareOp::Less;
    depthDesc.blend.blendEnable = false;
    depthDesc.blend.colorWriteR = false;
    depthDesc.blend.colorWriteG = false;
    depthDesc.blend.colorWriteB = false;
    depthDesc.blend.colorWriteA = false;
    depthDesc.debugName = "Pipeline:DepthPrepassBack";
    m_depthPrepassBackPipe = m_device.createGraphicsPipeline(depthDesc);

    depthDesc.raster.cullMode = rhi::CullMode::None;
    depthDesc.debugName = "Pipeline:DepthPrepassDoubleSided";
    m_depthPrepassNonePipe = m_device.createGraphicsPipeline(depthDesc);

    m_pbrForwardShader = m_shaders.compileGraphicsFromSource(
        "ForwardPlus:PBROpaque", kPbrForwardVertGlsl, kPbrForwardFragGlsl);
    ShaderPermutationSet maskPerm;
    maskPerm.setFlag("ALPHA_MASK", true);
    m_pbrForwardMaskShader = m_shaders.compileGraphicsFromSource(
        "ForwardPlus:PBRMask", kPbrForwardVertGlsl, kPbrForwardFragGlsl, maskPerm);

    rhi::GraphicsPipelineDesc pbrDesc;
    pbrDesc.shader = m_pbrForwardShader->sharedProgram();
    pbrDesc.vertexLayout = Vertex::layout();
    pbrDesc.topology = rhi::PrimitiveTopology::Triangles;
    pbrDesc.raster.cullMode = rhi::CullMode::Back;
    pbrDesc.depthStencil.depthTestEnable = true;
    pbrDesc.depthStencil.depthWriteEnable = false;
    pbrDesc.depthStencil.depthCompareOp = rhi::CompareOp::LessEqual;
    pbrDesc.blend.blendEnable = false;
    pbrDesc.debugName = "Pipeline:PbrForwardOpaqueBack";
    m_pbrOpaqueBackPipe = m_device.createGraphicsPipeline(pbrDesc);

    pbrDesc.raster.cullMode = rhi::CullMode::None;
    pbrDesc.debugName = "Pipeline:PbrForwardOpaqueDoubleSided";
    m_pbrOpaqueNonePipe = m_device.createGraphicsPipeline(pbrDesc);

    pbrDesc.shader = m_pbrForwardMaskShader->sharedProgram();
    pbrDesc.raster.cullMode = rhi::CullMode::Back;
    pbrDesc.debugName = "Pipeline:PbrForwardMaskBack";
    m_pbrMaskBackPipe = m_device.createGraphicsPipeline(pbrDesc);

    pbrDesc.raster.cullMode = rhi::CullMode::None;
    pbrDesc.debugName = "Pipeline:PbrForwardMaskDoubleSided";
    m_pbrMaskNonePipe = m_device.createGraphicsPipeline(pbrDesc);

    pbrDesc.shader = m_pbrForwardShader->sharedProgram();

    pbrDesc.raster.cullMode = rhi::CullMode::Back;
    pbrDesc.blend.blendEnable = true;
    pbrDesc.blend.srcColorFactor = rhi::BlendFactor::SrcAlpha;
    pbrDesc.blend.dstColorFactor = rhi::BlendFactor::OneMinusSrcAlpha;
    pbrDesc.debugName = "Pipeline:PbrForwardBlendBack";
    m_pbrBlendBackPipe = m_device.createGraphicsPipeline(pbrDesc);

    pbrDesc.raster.cullMode = rhi::CullMode::None;
    pbrDesc.debugName = "Pipeline:PbrForwardBlendDoubleSided";
    m_pbrBlendNonePipe = m_device.createGraphicsPipeline(pbrDesc);

    m_skyboxShader =
        m_shaders.compileGraphicsFromSource("ForwardPlus:Skybox", kSkyboxVertGlsl, kSkyboxFragGlsl);
    rhi::GraphicsPipelineDesc skyDesc;
    skyDesc.shader = m_skyboxShader->sharedProgram();
    skyDesc.vertexLayout = Vertex::layout();
    skyDesc.topology = rhi::PrimitiveTopology::Triangles;
    skyDesc.raster.cullMode = rhi::CullMode::None;
    skyDesc.depthStencil.depthTestEnable = true;
    skyDesc.depthStencil.depthWriteEnable = false;
    skyDesc.depthStencil.depthCompareOp = rhi::CompareOp::LessEqual;
    skyDesc.blend.blendEnable = false;
    skyDesc.debugName = "Pipeline:Skybox";
    m_skyboxPipe = m_device.createGraphicsPipeline(skyDesc);

    m_presentBlitShader = m_shaders.compileGraphicsFromSource("ForwardPlus:Present",
                                                              kPresentVertGlsl, kPresentFragGlsl);
    rhi::GraphicsPipelineDesc presDesc;
    presDesc.shader = m_presentBlitShader->sharedProgram();
    presDesc.topology = rhi::PrimitiveTopology::Triangles;
    presDesc.raster.cullMode = rhi::CullMode::None;
    presDesc.depthStencil.depthTestEnable = false;
    presDesc.depthStencil.depthWriteEnable = false;
    presDesc.blend.blendEnable = false;
    presDesc.debugName = "Pipeline:PresentBlit";
    m_presentBlitPipe = m_device.createGraphicsPipeline(presDesc);
}

void SceneRenderer::renderFrame(const RenderWorld& world, rhi::IFramebuffer* outputFramebuffer)
{
    const std::uint32_t width =
        outputFramebuffer != nullptr ? outputFramebuffer->width() : m_config.width;
    const std::uint32_t height =
        outputFramebuffer != nullptr ? outputFramebuffer->height() : m_config.height;
    if (width == 0 || height == 0) {
        return;
    }

    m_device.resetStateCacheStats();
    m_stats = {};
    m_stats.totalObjects = static_cast<std::uint32_t>(world.objects.size());

    const auto tCullStart = std::chrono::steady_clock::now();

    // 1. Camera matrices + TAA subpixel jitter
    const glm::mat4 view = world.camera.view;
    const glm::mat4 unjitteredProj = world.camera.unjitteredProj;
    const glm::mat4 unjitteredVp = unjitteredProj * view;

    const glm::vec2 jitterNdc =
        m_post.computeCameraJitterNdc(m_frameIndex, width, height, m_config.post.antiAliasing);
    glm::mat4 jitteredProj = unjitteredProj;
    jitteredProj[2][0] += jitterNdc.x;
    jitteredProj[2][1] += jitterNdc.y;
    const glm::mat4 jitteredVp = jitteredProj * view;
    const glm::mat4 invProj = glm::inverse(unjitteredProj);
    const glm::mat4 invViewProj = glm::inverse(unjitteredVp);
    // The previous frame's view-projection, re-expressed for this frame's
    // camera origin. The view matrix is rotation-only (camera-relative
    // rendering, D-13), so a point is p - c1 relative to this frame's camera
    // and was p - c0 = (p - c1) + (c1 - c0) relative to the previous one.
    // Without the offset, TAA reprojected to the same screen position while
    // the camera translated and smeared the history.
    glm::mat4 prevVp = unjitteredVp;
    if (m_hasPrevViewProj) {
        const WorldPosition moved = world.camera.worldPosition - m_prevCameraWorldPosition;
        prevVp = m_prevUnjitteredViewProj * glm::translate(glm::mat4(1.0f), glm::vec3(moved));
    }

    // 2. Job-parallel frustum culling & LOD selection across `world.objects` (M3-08)
    const FrustumPlanes frustum = FrustumPlanes::fromViewProj(unjitteredVp);
    const std::size_t objCount = world.objects.size();

    struct PerObjectVisibility {
        std::uint8_t visible = 0;
        std::uint8_t lod = 0;
        std::uint16_t quantizedDepth = 0;
    };
    std::vector<PerObjectVisibility> vis(objCount);

    const float invDepthSpan = 1.0f / std::max(1.0f, world.camera.farZ - world.camera.nearZ);

    m_jobs.parallelFor(objCount, 128, [&](std::size_t begin, std::size_t end) {
        for (std::size_t i = begin; i < end; ++i) {
            const ExtractedRenderObject& obj = world.objects[i];
            if (!obj.mesh) {
                continue;
            }
            const float dist = glm::length(obj.cameraRelativeCenter);
            const std::uint32_t lod = obj.mesh->selectLod(dist, obj.worldBoundingRadius);
            vis[i].lod = static_cast<std::uint8_t>(std::min<std::uint32_t>(lod, 3u));

            if (frustum.intersectsSphere(obj.cameraRelativeCenter, obj.worldBoundingRadius)) {
                vis[i].visible = 1;
                const float normDepth =
                    std::clamp((dist - world.camera.nearZ) * invDepthSpan, 0.0f, 1.0f);
                vis[i].quantizedDepth = static_cast<std::uint16_t>(normDepth * 65535.0f);
            }
        }
    });

    // 3. Gather visible draws + shadow casters, sort by (material, mesh, lod, subMesh)
    //    and coalesce consecutive identical items into hardware instanced batches!
    std::vector<SortableSubDraw> opaqueDraws;
    std::vector<SortableSubDraw> blendDraws;
    std::vector<SortableSubDraw> shadowCasterDraws;
    opaqueDraws.reserve(objCount);
    shadowCasterDraws.reserve(objCount);

    for (std::size_t i = 0; i < objCount; ++i) {
        const ExtractedRenderObject& obj = world.objects[i];
        if (!obj.mesh) {
            continue;
        }
        const std::uint32_t lodIdx = vis[i].lod;
        const MeshLodGpu& lodGpu = obj.mesh->lod(lodIdx);

        if (vis[i].visible != 0) {
            ++m_stats.visibleObjects;
            ++m_stats.lodObjectCounts[std::min<std::size_t>(lodIdx, 3u)];

            const bool cullPerSubMesh = (lodGpu.subMeshes.size() > 1u);
            for (std::uint32_t smIdx = 0; smIdx < lodGpu.subMeshes.size(); ++smIdx) {
                const SubMesh& sm = lodGpu.subMeshes[smIdx];
                if (cullPerSubMesh && sm.localBounds.valid()) {
                    const AABB worldBox = sm.localBounds.transformed(obj.cameraRelativeModel);
                    if (!frustum.intersectsSphere(worldBox.center(), worldBox.boundingRadius())) {
                        continue;
                    }
                }
                Material* mat =
                    (sm.materialIndex < obj.materials.size() && obj.materials[sm.materialIndex])
                        ? obj.materials[sm.materialIndex].get()
                        : &m_fallbackMaterial;

                SortableSubDraw d;
                d.objectIndex = static_cast<std::uint32_t>(i);
                d.lodIndex = lodIdx;
                d.subMeshIndex = smIdx;
                d.material = mat;

                if (mat->alphaMode == AlphaMode::Blend) {
                    // Back-to-front sort for transparent draws (largest depth first)
                    const std::uint64_t invDepth = 65535u - vis[i].quantizedDepth;
                    d.sortKey = (invDepth << 48u) | ((mat->materialId() & 0xFFFFu) << 32u) |
                                ((obj.mesh->meshId() & 0xFFFFu) << 16u) | ((lodIdx & 0xFFu) << 8u) |
                                (smIdx & 0xFFu);
                    blendDraws.push_back(d);
                } else {
                    // Group identical (alphaMode, cullMode, material, mesh, lod, subMesh) together
                    // so instancing merges 10,000 objects into 1 draw call!
                    const std::uint64_t maskBit = (mat->alphaMode == AlphaMode::Mask) ? 1ull : 0ull;
                    const std::uint64_t dsBit = mat->doubleSided ? 1ull : 0ull;
                    d.sortKey = (maskBit << 62u) | (dsBit << 61u) |
                                ((mat->materialId() & 0x1FFFull) << 48u) |
                                ((obj.mesh->meshId() & 0xFFFFull) << 32u) |
                                ((static_cast<std::uint64_t>(lodIdx) & 0xFFull) << 24u) |
                                ((static_cast<std::uint64_t>(smIdx) & 0xFFull) << 16u) |
                                vis[i].quantizedDepth;
                    opaqueDraws.push_back(d);
                }
            }
        } else {
            ++m_stats.culledObjects;
        }

        // Shadow casters include objects even slightly outside camera frustum so
        // off-screen casters still cast sun shadows into view!
        if (obj.castsShadows && ((world.sunLight.active && world.sunLight.castsShadows) ||
                                 !world.localLights.empty())) {
            for (std::uint32_t smIdx = 0; smIdx < lodGpu.subMeshes.size(); ++smIdx) {
                const SubMesh& sm = lodGpu.subMeshes[smIdx];
                Material* mat =
                    (sm.materialIndex < obj.materials.size() && obj.materials[sm.materialIndex])
                        ? obj.materials[sm.materialIndex].get()
                        : &m_fallbackMaterial;
                if (mat->alphaMode == AlphaMode::Blend) {
                    continue;
                }
                SortableSubDraw sd;
                sd.objectIndex = static_cast<std::uint32_t>(i);
                sd.lodIndex = lodIdx;
                sd.subMeshIndex = smIdx;
                sd.material = mat;
                sd.sortKey = ((mat->materialId() & 0xFFFFull) << 40u) |
                             ((obj.mesh->meshId() & 0xFFFFull) << 24u) |
                             ((static_cast<std::uint64_t>(lodIdx) & 0xFFull) << 16u) |
                             (smIdx & 0xFFFFull);
                shadowCasterDraws.push_back(sd);
            }
        }
    }

    std::sort(
        opaqueDraws.begin(), opaqueDraws.end(),
        [](const SortableSubDraw& a, const SortableSubDraw& b) { return a.sortKey < b.sortKey; });
    std::sort(
        blendDraws.begin(), blendDraws.end(),
        [](const SortableSubDraw& a, const SortableSubDraw& b) { return a.sortKey < b.sortKey; });
    std::sort(
        shadowCasterDraws.begin(), shadowCasterDraws.end(),
        [](const SortableSubDraw& a, const SortableSubDraw& b) { return a.sortKey < b.sortKey; });

    std::vector<GpuInstanceData> packedInstances;
    packedInstances.reserve(opaqueDraws.size() + blendDraws.size() + shadowCasterDraws.size());

    auto buildBatches = [&](const std::vector<SortableSubDraw>& sorted) {
        std::vector<InstancedBatch> batches;
        for (const SortableSubDraw& d : sorted) {
            const ExtractedRenderObject& obj = world.objects[d.objectIndex];
            const auto curInstanceSlot = static_cast<std::uint32_t>(packedInstances.size());

            GpuInstanceData gpuInst;
            gpuInst.model = obj.cameraRelativeModel;
            gpuInst.prevModel = obj.prevCameraRelativeModel;
            gpuInst.normalMatrix =
                glm::mat4(glm::inverseTranspose(glm::mat3(obj.cameraRelativeModel)));
            packedInstances.push_back(gpuInst);

            if (!batches.empty()) {
                InstancedBatch& prev = batches.back();
                if (prev.mesh == obj.mesh.get() && prev.lodIndex == d.lodIndex &&
                    prev.subMeshIndex == d.subMeshIndex && prev.material == d.material &&
                    prev.firstInstance + prev.instanceCount == curInstanceSlot) {
                    ++prev.instanceCount;
                    continue;
                }
            }

            InstancedBatch b;
            b.mesh = obj.mesh.get();
            b.lodIndex = d.lodIndex;
            b.subMeshIndex = d.subMeshIndex;
            b.material = d.material;
            b.firstInstance = curInstanceSlot;
            b.instanceCount = 1;
            batches.push_back(b);
        }
        return batches;
    };

    const std::vector<InstancedBatch> opaqueBatches = buildBatches(opaqueDraws);
    const std::vector<InstancedBatch> blendBatches = buildBatches(blendDraws);
    const std::vector<InstancedBatch> shadowBatchesRaw = buildBatches(shadowCasterDraws);

    std::vector<ShadowDrawItem> shadowItems;
    shadowItems.reserve(shadowBatchesRaw.size());
    for (const InstancedBatch& sb : shadowBatchesRaw) {
        ShadowDrawItem item{sb.mesh,     sb.lodIndex,      sb.subMeshIndex,
                            sb.material, sb.firstInstance, sb.instanceCount};
        if (sb.instanceCount == 1 && sb.firstInstance < packedInstances.size()) {
            const SubMesh& sm = sb.mesh->lod(sb.lodIndex).subMeshes[sb.subMeshIndex];
            if (sm.localBounds.valid()) {
                const AABB wb = sm.localBounds.transformed(packedInstances[sb.firstInstance].model);
                item.singleWorldCenter = wb.center();
                item.singleWorldRadius = wb.boundingRadius();
            }
        }
        shadowItems.push_back(item);
    }

    if (!packedInstances.empty()) {
        ensureInstanceCapacity(packedInstances.size());
        m_instanceSsbo->upload(0, packedInstances.size() * sizeof(GpuInstanceData),
                               packedInstances.data());
    }

    m_stats.opaqueBatches = static_cast<std::uint32_t>(opaqueBatches.size());
    m_stats.transparentBatches = static_cast<std::uint32_t>(blendBatches.size());
    m_stats.shadowBatches = static_cast<std::uint32_t>(shadowItems.size());

    // 4. Prepare Directional Cascades & Clustered Point/Spot Lights
    std::array<CascadeSlice, ShadowRenderer::kCascadeCount> cascades{};
    const bool renderSunShadows =
        world.sunLight.active && world.sunLight.castsShadows && !shadowItems.empty();
    if (world.sunLight.active) {
        cascades = m_shadows.computeDirectionalCascades(
            world.camera.worldPosition, view, world.camera.fovRadians,
            static_cast<float>(width) / static_cast<float>(height), world.camera.nearZ,
            world.camera.farZ, world.sunLight.direction);
    }

    std::vector<GpuPointSpotLight> gpuLights;
    gpuLights.reserve(world.localLights.size());
    const glm::mat3 viewRot(view);
    for (const ExtractedLocalLight& ll : world.localLights) {
        if (gpuLights.size() >= m_clusteredLights.config().maxLights) {
            break;
        }
        GpuPointSpotLight gl;
        gl.posAndRange = glm::vec4(ll.cameraRelativePos, std::max(0.1f, ll.range));
        const glm::vec3 viewPos = glm::vec3(view * glm::vec4(ll.cameraRelativePos, 1.0f));
        gl.viewPosAndType = glm::vec4(viewPos, ll.type == LightType::Spot ? 2.0f : 1.0f);
        gl.colorAndIntensity = glm::vec4(ll.color, ll.intensity);
        const glm::vec3 normDir = glm::normalize(ll.direction);
        gl.dirAndInnerCos = glm::vec4(normDir, std::cos(ll.innerConeRadians));
        gl.viewDirAndOuterCos = glm::vec4(viewRot * normDir, std::cos(ll.outerConeRadians));
        gl.shadowAtlasRect = glm::vec4(0.0f, 0.0f, ll.castsShadows ? 1.0f : 0.0f, 0.0f);
        gpuLights.push_back(gl);
    }

    const std::vector<std::uint32_t> shadowedLocalIndices =
        !shadowItems.empty() ? m_shadows.assignLocalLightAtlas(gpuLights)
                             : std::vector<std::uint32_t>{};
    m_clusteredLights.uploadLights(gpuLights);

    m_stats.activeLocalLights = m_clusteredLights.activeLightCount();
    m_stats.shadowedLocalLights = static_cast<std::uint32_t>(shadowedLocalIndices.size());

    // 5. Upload FrameUniforms UBO
    FrameUniformBlock frameUbo{};
    frameUbo.view = view;
    frameUbo.proj = jitteredProj;
    frameUbo.viewProj = jitteredVp;
    frameUbo.invProj = invProj;
    frameUbo.invViewProj = invViewProj;
    frameUbo.prevViewProj = prevVp;
    frameUbo.screenAndCluster = glm::vec4(static_cast<float>(width), static_cast<float>(height),
                                          world.camera.nearZ, world.camera.farZ);
    const auto& clCfg = m_clusteredLights.config();
    frameUbo.clusterGridAndCounts =
        glm::ivec4(static_cast<int>(clCfg.tilesX), static_cast<int>(clCfg.tilesY),
                   static_cast<int>(clCfg.slicesZ), static_cast<int>(m_stats.activeLocalLights));
    const glm::vec2 logScaleBias =
        m_clusteredLights.computeLogDepthScaleBias(world.camera.nearZ, world.camera.farZ);
    frameUbo.clusterScaleBias = glm::vec4(logScaleBias.x, logScaleBias.y, jitterNdc.x, jitterNdc.y);

    if (world.sunLight.active) {
        frameUbo.sunDirectionAndIntensity =
            glm::vec4(glm::normalize(-world.sunLight.direction), world.sunLight.intensity);
        frameUbo.sunColorAndShadow =
            glm::vec4(world.sunLight.color, renderSunShadows ? 1.0f : 0.0f);
        for (std::size_t c = 0; c < ShadowRenderer::kCascadeCount; ++c) {
            frameUbo.cascadeShadowUv[c] = cascades[c].shadowUvMatrix;
            frameUbo.cascadeSplits[static_cast<glm::length_t>(c)] = cascades[c].splitDepth;
        }
    }

    frameUbo.fogColorAndDensity = glm::vec4(m_config.post.fogColor, m_config.post.fogDensity);
    frameUbo.fogHeightAndParams = glm::vec4(
        m_config.post.fogBaseHeight, m_config.post.fogHeightFalloff,
        static_cast<float>(world.camera.worldPosition.y), m_config.post.enableFog ? 1.0f : 0.0f);
    frameUbo.iblAndShadowParams =
        glm::vec4(1.0f, m_config.post.enableSsao ? 1.0f : 0.0f, 0.042f, 1.25f);

    m_frameUbo->upload(0, sizeof(FrameUniformBlock), &frameUbo);

    const auto tCullEnd = std::chrono::steady_clock::now();
    m_stats.cpuCullAndBatchMs =
        std::chrono::duration<double, std::milli>(tCullEnd - tCullStart).count();

    // -----------------------------------------------------------------------
    // 6. Build & Execute FrameGraph (M3-04..M3-08)
    // -----------------------------------------------------------------------
    const auto tFgStart = std::chrono::steady_clock::now();
    m_frameGraph.reset();

    const FrameGraphResourceHandle csmTexHandle =
        m_frameGraph.importTexture("CSM_ShadowArray", m_shadows.sharedCsmArrayTexture());
    const FrameGraphResourceHandle atlasTexHandle =
        m_frameGraph.importTexture("LocalShadowAtlas", m_shadows.sharedLocalAtlasTexture());

    // Pass A: Directional Cascaded Shadow Maps
    if (renderSunShadows) {
        m_frameGraph.addPass(
            "ShadowCascades", [&](FrameGraphBuilder& b) { b.write(csmTexHandle); },
            [this, cascades, shadowItems](const FrameGraphResources&, rhi::ICommandList& cmd) {
                m_shadows.renderDirectionalCascades(cmd, cascades, m_instanceSsbo.get(),
                                                    m_defaultMaterials, shadowItems);
            });
        m_stats.totalDrawCalls +=
            static_cast<std::uint32_t>(shadowItems.size() * ShadowRenderer::kCascadeCount);
    }

    // Pass B: Local Light Shadow Atlas
    if (!shadowedLocalIndices.empty()) {
        m_frameGraph.addPass(
            "ShadowAtlas", [&](FrameGraphBuilder& b) { b.write(atlasTexHandle); },
            [this, gpuLights, shadowedLocalIndices, shadowItems](const FrameGraphResources&,
                                                                 rhi::ICommandList& cmd) {
                m_shadows.renderLocalShadowAtlas(cmd, gpuLights, shadowedLocalIndices,
                                                 m_instanceSsbo.get(), m_defaultMaterials,
                                                 shadowItems);
            });
        m_stats.totalDrawCalls +=
            static_cast<std::uint32_t>(shadowItems.size() * shadowedLocalIndices.size());
    }

    // Pass C: Compute Light Clustering
    m_frameGraph.addPass(
        "ClusterLightCull", [&](FrameGraphBuilder& b) { b.setSideEffect(true); },
        [this, invProj, &world, width, height](const FrameGraphResources&, rhi::ICommandList& cmd) {
            m_clusteredLights.dispatchClusterCull(cmd, invProj, world.camera.nearZ,
                                                  world.camera.farZ, width, height);
        });

    const bool useMsaa = (m_config.msaaSamples > 1u);

    rhi::TextureDesc depthDesc;
    depthDesc.dimension =
        useMsaa ? rhi::TextureDimension::Tex2DMultisample : rhi::TextureDimension::Tex2D;
    depthDesc.format = rhi::TextureFormat::DEPTH32F;
    depthDesc.width = width;
    depthDesc.height = height;
    depthDesc.samples = m_config.msaaSamples;
    depthDesc.mipLevels = 1;
    depthDesc.usage = rhi::TextureUsage::DepthStencilAttachment | rhi::TextureUsage::Sampled;

    // Pass D: Depth Prepass
    const FrameGraphResourceHandle sceneDepth = m_frameGraph.addPass(
        "DepthPrepass",
        [&](FrameGraphBuilder& b) { return b.createTexture("SceneDepth", depthDesc); },
        [this, width, height, &opaqueBatches](FrameGraphResourceHandle sceneDepthOut,
                                              const FrameGraphResources& res,
                                              rhi::ICommandList& cmd) {
            rhi::FramebufferDesc fbDesc;
            fbDesc.hasDepth = true;
            fbDesc.depthAttachment = {res.getSharedTexture(sceneDepthOut), 0, 0, false};
            fbDesc.width = width;
            fbDesc.height = height;
            fbDesc.debugName = "FBO:DepthPrepass";
            rhi::RenderPassClearDesc rp;
            rp.framebuffer = res.acquireFramebuffer(fbDesc);
            rp.width = width;
            rp.height = height;
            rp.colorLoadOp = rhi::LoadOp::DontCare;
            rp.depthLoadOp = rhi::LoadOp::Clear;
            rp.clearDepth = 1.0f;
            cmd.beginRenderPass(rp);

            cmd.bindUniformBuffer(0, m_frameUbo.get());
            cmd.bindStorageBuffer(0, m_instanceSsbo.get());

            const std::int32_t locMask = m_depthPrepassShader->uniformLocation("uAlphaMaskEnable");
            const std::int32_t locCut = m_depthPrepassShader->uniformLocation("uAlphaCutoff");
            const std::int32_t locAlpha = m_depthPrepassShader->uniformLocation("uBaseColorAlpha");

            for (const InstancedBatch& batch : opaqueBatches) {
                const MeshLodGpu& lod = batch.mesh->lod(batch.lodIndex);
                const SubMesh& sm = lod.subMeshes[batch.subMeshIndex];
                const bool ds = batch.material->doubleSided;
                cmd.bindPipeline(ds ? m_depthPrepassNonePipe.get() : m_depthPrepassBackPipe.get());

                const bool isMask = (batch.material->alphaMode == AlphaMode::Mask);
                cmd.setUniformInt(locMask, isMask ? 1 : 0);
                if (isMask) {
                    cmd.setUniformFloat(locCut, batch.material->alphaCutoff);
                    cmd.setUniformFloat(locAlpha, batch.material->baseColorFactor.a);
                    const rhi::ITexture* tex = batch.material->baseColorTexture
                                                   ? batch.material->baseColorTexture.get()
                                                   : m_defaultMaterials.whiteSrgb.get();
                    cmd.bindTexture(0, tex, m_defaultMaterials.linearRepeatAniso.get());
                }

                cmd.bindVertexBuffer(0, lod.vertexBuffer.get(), 0, sizeof(Vertex));
                cmd.bindIndexBuffer(lod.indexBuffer.get(), rhi::IndexType::UInt32);
                cmd.drawIndexed(sm.indexCount, batch.instanceCount,
                                static_cast<std::size_t>(sm.firstIndex) * sizeof(std::uint32_t),
                                sm.baseVertex, batch.firstInstance);
            }

            cmd.endRenderPass();
        });
    m_stats.totalDrawCalls += static_cast<std::uint32_t>(opaqueBatches.size());

    // Pass E: Resolve MSAA Depth (if MSAA > 1) so SSAO & TAA read single-sample depth
    FrameGraphResourceHandle resolvedDepth = sceneDepth;
    if (useMsaa) {
        rhi::TextureDesc singleDepth = depthDesc;
        singleDepth.dimension = rhi::TextureDimension::Tex2D;
        singleDepth.samples = 1;
        resolvedDepth = m_frameGraph.addPass(
            "MsaaDepthResolve",
            [&](FrameGraphBuilder& b) {
                b.read(sceneDepth);
                return b.createTexture("ResolvedDepth1x", singleDepth);
            },
            [sceneDepth, width, height](FrameGraphResourceHandle resolvedDepthOut,
                                        const FrameGraphResources& res, rhi::ICommandList& cmd) {
                rhi::FramebufferDesc srcDesc;
                srcDesc.hasDepth = true;
                srcDesc.depthAttachment = {res.getSharedTexture(sceneDepth), 0, 0, false};
                srcDesc.width = width;
                srcDesc.height = height;
                srcDesc.debugName = "FBO:MsaaDepthSrc";
                rhi::IFramebuffer* srcFbo = res.acquireFramebuffer(srcDesc);

                rhi::FramebufferDesc dstDesc;
                dstDesc.hasDepth = true;
                dstDesc.depthAttachment = {res.getSharedTexture(resolvedDepthOut), 0, 0, false};
                dstDesc.width = width;
                dstDesc.height = height;
                dstDesc.debugName = "FBO:MsaaDepthDst";
                rhi::IFramebuffer* dstFbo = res.acquireFramebuffer(dstDesc);

                cmd.blitFramebuffer(srcFbo, dstFbo, width, height, width, height, false, true,
                                    rhi::FilterMode::Nearest);
            });
    }

    // Pass F: SSAO + Bilateral Blur (consumes `resolvedDepth`)
    const FrameGraphResourceHandle ssaoTex = m_post.addSsaoPasses(
        m_frameGraph, resolvedDepth, unjitteredProj, invProj, width, height, m_config.post);

    // Pass G: Clustered Forward+ PBR Shading + Skybox + Alpha-Blended Transparency
    rhi::TextureDesc hdrDesc;
    hdrDesc.dimension =
        useMsaa ? rhi::TextureDimension::Tex2DMultisample : rhi::TextureDimension::Tex2D;
    hdrDesc.format = rhi::TextureFormat::RGBA16F;
    hdrDesc.width = width;
    hdrDesc.height = height;
    hdrDesc.samples = m_config.msaaSamples;
    hdrDesc.mipLevels = 1;
    hdrDesc.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled;

    const FrameGraphResourceHandle hdrTarget = m_frameGraph.addPass(
        "ForwardPlusPBR",
        [&](FrameGraphBuilder& b) {
            b.read(sceneDepth);
            b.read(csmTexHandle);
            b.read(atlasTexHandle);
            b.read(ssaoTex);
            return b.createTexture("HdrColor", hdrDesc);
        },
        [this, sceneDepth, ssaoTex, width, height, &opaqueBatches,
         &blendBatches](FrameGraphResourceHandle hdrTargetOut, const FrameGraphResources& res,
                        rhi::ICommandList& cmd) {
            rhi::FramebufferDesc fbDesc;
            fbDesc.colorAttachments = {{res.getSharedTexture(hdrTargetOut), 0, 0, false}};
            fbDesc.hasDepth = true;
            fbDesc.depthAttachment = {res.getSharedTexture(sceneDepth), 0, 0, false};
            fbDesc.width = width;
            fbDesc.height = height;
            fbDesc.debugName = "FBO:ForwardPlusPBR";
            rhi::RenderPassClearDesc rp;
            rp.framebuffer = res.acquireFramebuffer(fbDesc);
            rp.width = width;
            rp.height = height;
            rp.colorLoadOp = rhi::LoadOp::Clear;
            rp.clearColor = glm::vec4(0.03f, 0.04f, 0.06f, 1.0f);
            rp.depthLoadOp = rhi::LoadOp::Load; // preserve DepthPrepass!
            cmd.beginRenderPass(rp);

            cmd.bindUniformBuffer(0, m_frameUbo.get());
            cmd.bindStorageBuffer(0, m_instanceSsbo.get());
            m_clusteredLights.bindForShading(cmd);

            cmd.bindTexture(5, m_shadows.csmArrayTexture(), m_shadows.shadowCompareSampler());
            cmd.bindTexture(6, m_shadows.localAtlasTexture(), m_shadows.shadowCompareSampler());
            cmd.bindTexture(7, m_iblEnv.irradianceCubemap.get(), m_iblEnv.cubemapSampler.get());
            cmd.bindTexture(8, m_iblEnv.prefilteredCubemap.get(), m_iblEnv.cubemapSampler.get());
            cmd.bindTexture(9, m_iblEnv.brdfLut.get(), m_iblEnv.brdfLutSampler.get());
            cmd.bindTexture(10, res.getTexture(ssaoTex), m_defaultMaterials.linearClamp.get());

            auto drawBatchList = [&](const std::vector<InstancedBatch>& batches, bool transparent) {
                Material* prevMat = nullptr;
                for (const InstancedBatch& batch : batches) {
                    const MeshLodGpu& lod = batch.mesh->lod(batch.lodIndex);
                    const SubMesh& sm = lod.subMeshes[batch.subMeshIndex];
                    const bool ds = batch.material->doubleSided;
                    const bool isMask = (batch.material->alphaMode == AlphaMode::Mask);
                    const rhi::IPipeline* pipe = nullptr;
                    if (transparent) {
                        pipe = ds ? m_pbrBlendNonePipe.get() : m_pbrBlendBackPipe.get();
                    } else if (isMask) {
                        pipe = ds ? m_pbrMaskNonePipe.get() : m_pbrMaskBackPipe.get();
                    } else {
                        pipe = ds ? m_pbrOpaqueNonePipe.get() : m_pbrOpaqueBackPipe.get();
                    }
                    cmd.bindPipeline(pipe);

                    if (batch.material != prevMat) {
                        batch.material->bind(m_device, cmd, m_defaultMaterials, 1, 0);
                        prevMat = batch.material;
                    }

                    cmd.bindVertexBuffer(0, lod.vertexBuffer.get(), 0, sizeof(Vertex));
                    cmd.bindIndexBuffer(lod.indexBuffer.get(), rhi::IndexType::UInt32);
                    cmd.drawIndexed(sm.indexCount, batch.instanceCount,
                                    static_cast<std::size_t>(sm.firstIndex) * sizeof(std::uint32_t),
                                    sm.baseVertex, batch.firstInstance);
                }
            };

            drawBatchList(opaqueBatches, false);

            // Skybox fills unoccluded background pixels (depth == 1.0 via LessEqual)
            if (m_config.drawSkybox && m_iblEnv.envCubemap) {
                cmd.bindPipeline(m_skyboxPipe.get());
                cmd.bindTexture(0, m_iblEnv.envCubemap.get(), m_iblEnv.cubemapSampler.get());
                const MeshLodGpu& skyLod = m_skyCube->lod(0);
                cmd.bindVertexBuffer(0, skyLod.vertexBuffer.get(), 0, sizeof(Vertex));
                cmd.bindIndexBuffer(skyLod.indexBuffer.get(), rhi::IndexType::UInt32);
                cmd.drawIndexed(skyLod.indexCount, 1, 0, 0, 0);
            }

            if (!blendBatches.empty()) {
                drawBatchList(blendBatches, true);
            }

            cmd.endRenderPass();
        });

    for (const InstancedBatch& b : opaqueBatches) {
        const std::uint32_t tris =
            b.mesh->lod(b.lodIndex).subMeshes[b.subMeshIndex].indexCount / 3u;
        m_stats.totalInstancesDrawn += b.instanceCount;
        m_stats.totalTriangles += static_cast<std::uint64_t>(tris) * b.instanceCount;
    }
    for (const InstancedBatch& b : blendBatches) {
        const std::uint32_t tris =
            b.mesh->lod(b.lodIndex).subMeshes[b.subMeshIndex].indexCount / 3u;
        m_stats.totalInstancesDrawn += b.instanceCount;
        m_stats.totalTriangles += static_cast<std::uint64_t>(tris) * b.instanceCount;
    }
    m_stats.totalDrawCalls += static_cast<std::uint32_t>(
        opaqueBatches.size() + blendBatches.size() + (m_config.drawSkybox ? 1u : 0u));

    // Pass H: Resolve MSAA HDR Color (if MSAA > 1)
    FrameGraphResourceHandle resolvedHdr = hdrTarget;
    if (useMsaa) {
        rhi::TextureDesc singleHdr = hdrDesc;
        singleHdr.dimension = rhi::TextureDimension::Tex2D;
        singleHdr.samples = 1;
        resolvedHdr = m_frameGraph.addPass(
            "MsaaColorResolve",
            [&](FrameGraphBuilder& b) {
                b.read(hdrTarget);
                return b.createTexture("ResolvedHdrColor1x", singleHdr);
            },
            [hdrTarget, width, height](FrameGraphResourceHandle resolvedHdrOut,
                                       const FrameGraphResources& res, rhi::ICommandList& cmd) {
                rhi::FramebufferDesc srcDesc;
                srcDesc.colorAttachments = {{res.getSharedTexture(hdrTarget), 0, 0, false}};
                srcDesc.width = width;
                srcDesc.height = height;
                srcDesc.debugName = "FBO:MsaaColorSrc";
                rhi::IFramebuffer* srcFbo = res.acquireFramebuffer(srcDesc);

                rhi::FramebufferDesc dstDesc;
                dstDesc.colorAttachments = {{res.getSharedTexture(resolvedHdrOut), 0, 0, false}};
                dstDesc.width = width;
                dstDesc.height = height;
                dstDesc.debugName = "FBO:MsaaColorDst";
                rhi::IFramebuffer* dstFbo = res.acquireFramebuffer(dstDesc);

                cmd.blitFramebuffer(srcFbo, dstFbo, width, height, width, height, true, false,
                                    rhi::FilterMode::Linear);
            });
    }

    // Pass I: Post-Processing (Karis Bloom + ToneMap + SMAA/TAA)
    const FrameGraphResourceHandle finalLdr =
        m_post.addPostPasses(m_frameGraph, resolvedHdr, resolvedDepth, invViewProj, prevVp, width,
                             height, m_config.post);

    // Pass J: Present to output framebuffer / backbuffer + DebugDraw overlay
    m_frameGraph.addPass(
        "PresentAndDebugDraw",
        [&](FrameGraphBuilder& b) {
            b.read(finalLdr);
            b.setSideEffect(true);
        },
        [this, finalLdr, outputFramebuffer, width, height, unjitteredVp,
         &world](const FrameGraphResources& res, rhi::ICommandList& cmd) {
            rhi::RenderPassClearDesc rp;
            rp.framebuffer = outputFramebuffer;
            rp.width = width;
            rp.height = height;
            rp.colorLoadOp = rhi::LoadOp::DontCare;
            rp.depthLoadOp = rhi::LoadOp::DontCare;
            rp.srgbFramebuffer = false; // ToneMap shader already output exact sRGB curve
            cmd.beginRenderPass(rp);

            cmd.bindPipeline(m_presentBlitPipe.get());
            cmd.bindTexture(0, res.getTexture(finalLdr), m_presentSampler.get());
            cmd.draw(3);

            if (!m_debugDraw.empty()) {
                m_debugDraw.setCameraOrigin(world.camera.worldPosition);
                m_debugDraw.flush(cmd, unjitteredVp, width, height);
            }

            cmd.endRenderPass();
        });

    m_frameGraph.compile();
    m_frameGraph.execute(m_device.immediateCommandList());

    const auto tFgEnd = std::chrono::steady_clock::now();
    m_stats.cpuFrameGraphRecordMs =
        std::chrono::duration<double, std::milli>(tFgEnd - tFgStart).count();
    m_stats.passTimings = m_frameGraph.passTimings();
    for (const PassTiming& pt : m_stats.passTimings) {
        if (!pt.culled) {
            m_stats.totalGpuMs += pt.gpuMilliseconds;
        }
    }
    m_stats.rhiCacheStats = m_device.stateCacheStats();

    m_prevUnjitteredViewProj = unjitteredVp;
    m_prevCameraWorldPosition = world.camera.worldPosition;
    m_hasPrevViewProj = true;
    ++m_frameIndex;
}

} // namespace ge::render
