// fuzz/fuzz_tga.cpp (M1-19)
//
// Feeds arbitrary bytes to the TGA decoder. The property under test is simple
// and total: for any input, the decoder either returns false with an error
// string, or returns true with a buffer whose size matches its reported
// dimensions. It must never crash, read out of bounds, or allocate based on an
// unvalidated header value.
#include "resources/tga_decoder.h"

#include <cstddef>
#include <cstdint>
#include <string>

namespace
{

void checkInvariants(const std::uint8_t* data, std::size_t size, std::uint32_t maxDimension)
{
    ge::TgaImage image;
    std::string error;

    const bool ok = ge::decodeTga(data, size, maxDimension, image, error);
    if (!ok) {
        // A rejection must explain itself and must not leave a half-built image.
        if (error.empty()) {
            __builtin_trap();
        }
        if (image.valid()) {
            __builtin_trap();
        }
        return;
    }

    // Success: dimensions are in range and the buffer matches them exactly.
    if (image.width == 0 || image.height == 0) {
        __builtin_trap();
    }
    if (image.width > maxDimension || image.height > maxDimension) {
        __builtin_trap();
    }
    const std::size_t expected = static_cast<std::size_t>(image.width) * image.height * 4;
    if (image.pixels.size() != expected) {
        __builtin_trap();
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
    // Exercise the default engine bound and a tiny bound, so both the
    // dimension-rejection path and the normal path are covered.
    checkInvariants(data, size, 4096);
    checkInvariants(data, size, 4);
    checkInvariants(data, size, 1);
    return 0;
}
