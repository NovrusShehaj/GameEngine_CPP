#include "core/atomic_file.h"

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <random>
#ifdef _WIN32
#ifndef NOMINMAX // the build defines it for MSVC
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace ge
{
bool writeFileAtomically(const std::filesystem::path& path, std::string_view bytes,
                         std::string* error)
{
    std::filesystem::path temporary;
    const auto fail = [&](const char* message) {
        if (error != nullptr) {
            *error = message;
        }
        return false;
    };
    std::random_device random;
#ifdef _WIN32
    HANDLE file = INVALID_HANDLE_VALUE;
#else
    int file = -1;
#endif
    for (int attempt = 0; attempt < 8; ++attempt) {
        temporary = path;
        temporary += ".tmp-" + std::to_string(random()) + "-" + std::to_string(random());
#ifdef _WIN32
        file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file != INVALID_HANDLE_VALUE) {
            break;
        }
        if (GetLastError() != ERROR_FILE_EXISTS) {
            return fail("cannot create temporary file");
        }
#else
        file = ::open(temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (file >= 0) {
            break;
        }
        if (errno != EEXIST) {
            return fail("cannot create temporary file");
        }
#endif
    }
#ifdef _WIN32
    if (file == INVALID_HANDLE_VALUE) {
        return fail("temporary file collisions");
    }
#else
    if (file < 0) {
        return fail("temporary file collisions");
    }
#endif
    bool ok = true;
    while (!bytes.empty()) {
        const auto chunk = std::min<std::size_t>(bytes.size(), std::size_t{1024} * 1024);
#ifdef _WIN32
        DWORD written = 0;
        if (!WriteFile(file, bytes.data(), static_cast<DWORD>(chunk), &written, nullptr) ||
            written == 0) {
            ok = false;
            break;
        }
#else
        const auto written = ::write(file, bytes.data(), chunk);
        if (written < 0 && errno == EINTR) {
            continue;
        }
        if (written <= 0) {
            ok = false;
            break;
        }
#endif
        bytes.remove_prefix(static_cast<std::size_t>(written));
    }
#ifdef _WIN32
    if (ok) {
        ok = FlushFileBuffers(file) != 0;
    }
    if (!CloseHandle(file)) {
        ok = false;
    }
    if (ok) {
        ok = MoveFileExW(temporary.c_str(), path.c_str(),
                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
    }
#else
    if (ok) {
        ok = ::fsync(file) == 0;
    }
    if (::close(file) != 0) {
        ok = false;
    }
    if (ok) {
        ok = ::rename(temporary.c_str(), path.c_str()) == 0;
    }
#endif
    if (!ok) {
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
        return fail("atomic file replacement failed; original preserved");
    }
    return true;
}
} // namespace ge
