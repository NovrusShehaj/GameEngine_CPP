// tools/importers/include/importers/wav_import.h
// RIFF/WAVE import (M4-02), tools-only since M4-07 (D-12).
#pragma once

#include "assets/cooked_formats.h"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ge::assets
{

// Parses a RIFF/WAVE byte buffer into canonical 16-bit signed PCM, stripping
// non-audio metadata chunks (LIST, INFO, JUNK, fact) for deterministic output.
bool decodeWavToCookedAudio(std::span<const std::uint8_t> wavBytes, const AssetGuid& guid,
                            std::string name, bool stream, bool normalize, bool loop,
                            CookedAudioData& outAudio, std::string* outError = nullptr);

// Encodes a deterministic RIFF/WAVE byte buffer (tests & authoring tools).
std::vector<std::uint8_t> encodePcm16ToWav(std::uint32_t sampleRate, std::uint16_t channels,
                                           std::span<const std::int16_t> pcmSamples,
                                           std::string_view optionalListTag = {});

} // namespace ge::assets
