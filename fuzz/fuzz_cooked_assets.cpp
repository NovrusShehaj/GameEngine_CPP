// fuzz/fuzz_cooked_assets.cpp (M4-02 / M4-07)
// libFuzzer harness exercising all 6 versioned cooked binary deserializers
// (`CookedMeshData`, `CookedTextureData`, `CookedMaterialData`,
// `CookedShaderData`, `CookedAudioData`, `CookedSceneData`).
//
// Tests BOTH:
//  1) Raw untrusted byte buffers directly (validating envelope + SHA-256 rejection)
//  2) Payload-rehashed envelopes so libFuzzer deeply mutates internal counts,
//     strings, submeshes, mip tables, PCM frames, and scene hierarchies.

#include "assets/cooked_formats.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
    if (size > 4 * 1024 * 1024) {
        return 0;
    }

    const std::span<const std::uint8_t> rawSpan(data, size);

    // 1. Direct untrusted input
    {
        ge::assets::CookedMeshData mesh{};
        (void)ge::assets::CookedMeshData::deserialize(rawSpan, mesh);

        ge::assets::CookedTextureData tex{};
        (void)ge::assets::CookedTextureData::deserialize(rawSpan, tex);

        ge::assets::CookedMaterialData mat{};
        (void)ge::assets::CookedMaterialData::deserialize(rawSpan, mat);

        ge::assets::CookedShaderData shd{};
        (void)ge::assets::CookedShaderData::deserialize(rawSpan, shd);

        ge::assets::CookedAudioData aud{};
        (void)ge::assets::CookedAudioData::deserialize(rawSpan, aud);

        ge::assets::CookedSceneData scn{};
        (void)ge::assets::CookedSceneData::deserialize(rawSpan, scn);

        ge::assets::CookedAudioData wavAud{};
        (void)ge::assets::decodeWavToCookedAudio(rawSpan, ge::assets::AssetGuid{1, 2}, "fuzz.wav",
                                                 false, true, false, wavAud);
    }

    // 2. Re-enveloped payload fuzzing so libFuzzer explores deep parser branches
    if (size >= 2) {
        const auto selector = static_cast<ge::assets::AssetType>((data[0] % 6u) + 1u);
        const std::span<const std::uint8_t> body = rawSpan.subspan(1);
        const std::vector<std::uint8_t> wrapped = ge::assets::packCookedBinaryEnvelope(
            selector, 1u, ge::assets::AssetGuid{0x1234ull, 0x5678ull}, body);

        switch (selector) {
        case ge::assets::AssetType::Mesh: {
            ge::assets::CookedMeshData d{};
            (void)ge::assets::CookedMeshData::deserialize(wrapped, d);
            break;
        }
        case ge::assets::AssetType::Texture: {
            ge::assets::CookedTextureData d{};
            (void)ge::assets::CookedTextureData::deserialize(wrapped, d);
            break;
        }
        case ge::assets::AssetType::Material: {
            ge::assets::CookedMaterialData d{};
            (void)ge::assets::CookedMaterialData::deserialize(wrapped, d);
            break;
        }
        case ge::assets::AssetType::Shader: {
            ge::assets::CookedShaderData d{};
            (void)ge::assets::CookedShaderData::deserialize(wrapped, d);
            break;
        }
        case ge::assets::AssetType::Audio: {
            ge::assets::CookedAudioData d{};
            (void)ge::assets::CookedAudioData::deserialize(wrapped, d);
            break;
        }
        case ge::assets::AssetType::Scene: {
            ge::assets::CookedSceneData d{};
            (void)ge::assets::CookedSceneData::deserialize(wrapped, d);
            break;
        }
        default:
            break;
        }
    }

    return 0;
}
