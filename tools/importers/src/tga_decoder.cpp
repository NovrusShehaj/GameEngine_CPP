// engine/src/resources/tga_decoder.cpp (M1-19)
#include "importers/tga_decoder.h"

#include <algorithm>
#include <cstring>

namespace ge
{

namespace
{
constexpr std::size_t kHeaderSize = 18;
constexpr std::size_t kBytesPerPixel = 4;
constexpr std::uint32_t kDefaultMaxDimension = 4096;
} // namespace

bool decodeTga(const std::uint8_t* data, std::size_t size, std::uint32_t maxDimension,
               TgaImage& out, std::string& error)
{
    out = TgaImage{};
    error.clear();

    if (data == nullptr) {
        error = "null buffer";
        return false;
    }
    if (size < kHeaderSize) {
        error = "truncated header";
        return false;
    }

    const std::uint8_t idLength = data[0];
    const std::uint8_t colorMapType = data[1];
    const std::uint8_t imageType = data[2];
    const unsigned int width =
        static_cast<unsigned int>(data[12]) | (static_cast<unsigned int>(data[13]) << 8U);
    const unsigned int height =
        static_cast<unsigned int>(data[14]) | (static_cast<unsigned int>(data[15]) << 8U);
    const unsigned int bitsPerPixel = static_cast<unsigned int>(data[16]);

    if (colorMapType != 0) {
        error = "colour-mapped TGA unsupported";
        return false;
    }
    if (imageType != 2) {
        error = "unsupported image type";
        return false;
    }
    if (bitsPerPixel != 32) {
        error = "unsupported bit depth";
        return false;
    }
    if (width == 0 || height == 0 || width > maxDimension || height > maxDimension) {
        error = "dimensions out of bounds";
        return false;
    }

    // All arithmetic is widened and checked before use: width and height are
    // each bounded by maxDimension, so this product cannot overflow a size_t on
    // supported platforms, but the check is cheap insurance against a caller
    // passing an absurd maxDimension.
    const std::size_t pixelCount =
        static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    if (pixelCount == 0 || pixelCount > (SIZE_MAX / kBytesPerPixel)) {
        error = "pixel count overflow";
        return false;
    }
    const std::size_t pixelBytes = pixelCount * kBytesPerPixel;

    const std::size_t dataOffset = kHeaderSize + static_cast<std::size_t>(idLength);
    if (dataOffset > size || size - dataOffset < pixelBytes) {
        error = "pixel data truncated";
        return false;
    }

    out.width = width;
    out.height = height;
    out.pixels.resize(pixelBytes);
    std::memcpy(out.pixels.data(), data + dataOffset, pixelBytes);

    // TGA stores BGRA; the engine uploads RGBA.
    for (std::size_t i = 0; i + 2 < out.pixels.size(); i += kBytesPerPixel) {
        std::swap(out.pixels[i], out.pixels[i + 2]);
    }
    return true;
}

bool decodeTga(const std::uint8_t* data, std::size_t size, TgaImage& out, std::string& error)
{
    return decodeTga(data, size, kDefaultMaxDimension, out, error);
}

} // namespace ge
