// fuzz/fuzz_pak_archive.cpp (M4-03 / M4-07)
// libFuzzer harness exercising `PakArchive::openFromMemory` and `readEntryBytes`
// on both raw untrusted byte streams and TOC-SHA256-fixedup buffers so fuzzer
// mutations reach deep TOC bounds, alignment, path-length, and slice checks.

#include "assets/pak_archive.h"
#include "assets/sha256.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
    if (size > 4u * 1024u * 1024u) {
        return 0;
    }

    const std::span<const std::uint8_t> rawSpan(data, size);

    // 1. Direct untrusted bytes
    {
        ge::assets::PakArchive pak;
        if (pak.openFromMemory(rawSpan)) {
            for (const auto& [guid, info] : pak.entries()) {
                (void)info;
                std::vector<std::uint8_t> entryBytes;
                (void)pak.readEntryBytes(guid, entryBytes);
            }
        }
    }

    // 2. Valid header + recomputed TOC SHA-256 over fuzzer-supplied TOC/data bytes
    if (size >= ge::assets::kPakHeaderSize) {
        std::vector<std::uint8_t> patched(data, data + size);
        // Set "GPAK" magic & formatVersion = 1
        patched[0] = 'G';
        patched[1] = 'P';
        patched[2] = 'A';
        patched[3] = 'K';
        patched[4] = 1u;
        patched[5] = 0u;
        patched[6] = 0u;
        patched[7] = 0u;

        std::uint64_t tocOff = 0;
        std::uint64_t tocLen = 0;
        for (unsigned int i = 0; i < 8u; ++i) {
            tocOff |= static_cast<std::uint64_t>(patched[16u + i]) << (i * 8u);
            tocLen |= static_cast<std::uint64_t>(patched[24u + i]) << (i * 8u);
        }
        if (tocOff >= ge::assets::kPakHeaderSize && tocOff <= patched.size() &&
            tocLen <= (patched.size() - tocOff)) {
            const auto tocSpan = std::span<const std::uint8_t>(patched).subspan(
                static_cast<std::size_t>(tocOff), static_cast<std::size_t>(tocLen));
            const auto sha = ge::assets::Sha256Hasher::hashBytes(tocSpan);
            std::memcpy(patched.data() + 32u, sha.bytes.data(), 32u);
        }

        ge::assets::PakArchive pak;
        if (pak.openFromMemory(patched)) {
            for (const auto& [guid, info] : pak.entries()) {
                (void)info;
                std::vector<std::uint8_t> entryBytes;
                (void)pak.readEntryBytes(guid, entryBytes);
            }
        }
    }

    return 0;
}
