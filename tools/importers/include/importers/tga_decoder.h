// tools/importers/include/importers/tga_decoder.h
// TGA decoding split out from the asset manager so the parser can be tested and
// fuzzed directly from memory, with no filesystem and no GL context (M1-19).
//
// Scope is deliberately narrow: uncompressed 32-bit true-colour TGA, which is
// the only variant M1 assets use. Every other variant is rejected with a
// diagnostic rather than half-decoded.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace ge
{

struct TgaImage {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    // RGBA8, width*height*4 bytes.
    std::vector<std::uint8_t> pixels;

    bool valid() const
    {
        return width > 0 && height > 0 && !pixels.empty();
    }
};

// Decodes an in-memory TGA. Returns false and fills `error` on any rejection.
// Never allocates based on unvalidated header values: dimensions are checked
// against `maxDimension` and the pixel payload is checked against the real
// buffer size before the output vector is sized.
bool decodeTga(const std::uint8_t* data, std::size_t size, std::uint32_t maxDimension,
               TgaImage& out, std::string& error);

// Convenience overload with the engine's standard 4096 max dimension.
bool decodeTga(const std::uint8_t* data, std::size_t size, TgaImage& out, std::string& error);

} // namespace ge
