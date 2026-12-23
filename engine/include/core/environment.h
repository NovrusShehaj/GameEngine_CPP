#pragma once

#include <cstdlib>
#include <optional>
#include <string>

namespace ge
{

// The value of an environment variable, or nothing when it is unset (an empty
// value is returned as an empty string). MSVC deprecates std::getenv (C4996,
// an error under /WX), so on Windows the value is copied out with _dupenv_s.
inline std::optional<std::string> environmentVariable(const char* name)
{
#if defined(_MSC_VER)
    char* value = nullptr;
    std::size_t length = 0;
    if (_dupenv_s(&value, &length, name) != 0 || value == nullptr) {
        return std::nullopt;
    }
    std::string result(value);
    std::free(value);
    return result;
#else
    const char* value = std::getenv(name);
    if (value == nullptr) {
        return std::nullopt;
    }
    return std::string(value);
#endif
}

} // namespace ge
