// engine/src/core/version.cpp
// M8-01: the library's own SDK version, for header/library mismatch checks.
#include "core/version.h"

namespace ge
{

SdkVersion sdkVersion() noexcept
{
    return kHeaderSdkVersion; // this translation unit is compiled into libengine
}

const char* sdkVersionString() noexcept
{
    return GE_VERSION_STRING;
}

bool sdkCompatible(SdkVersion headers) noexcept
{
    const SdkVersion library = sdkVersion();
    if (headers.major != library.major) {
        return false;
    }
    // 0.x: a minor release may break compatibility (semantic versioning).
    return library.major != 0 || headers.minor == library.minor;
}

} // namespace ge
