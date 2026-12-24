#pragma once
#include <filesystem>
#include <string>
#include <string_view>

namespace ge
{
// Exclusive temporary file in the destination directory, flushed before atomic
// replacement. Never falls back to truncating/copying over the previous file.
bool writeFileAtomically(const std::filesystem::path& destination, std::string_view bytes,
                         std::string* error = nullptr);
} // namespace ge
