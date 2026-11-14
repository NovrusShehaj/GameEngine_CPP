// tools/gecook/src/main.cpp
// Standalone `gecook` CLI tool (M4-02, D-12).
#include "gecook/cooker.h"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>

namespace
{

void printUsage()
{
    std::fprintf(
        stdout,
        "Usage: gecook --source <dir> --output <dir> [options]\n"
        "\n"
        "Options:\n"
        "  --source <dir>     Source asset directory (with or without .meta sidecars)\n"
        "  --output <dir>     Cook cache output directory (manifest + cooked/ + blobs/)\n"
        "  --pak <file.gepak> Also pack the cooked cache into a deterministic .gepak archive\n"
        "  --asset <id>       Cook only the given logical path or AssetGuid (and dependencies)\n"
        "  --force            Rebuild all matching assets even if up to date\n"
        "  --check            Check whether all assets are up to date (exits 2 if stale)\n"
        "  --verify           Verify SHA-256 and schema integrity of cooked binaries in --output\n"
        "  --no-write-meta    Do not write missing .meta sidecars into --source\n"
        "  --describe <id>    Print the cooked asset <id> (path or GUID) in --output as JSON\n"
        "  --verbose          Print per-asset cook details\n"
        "  --help             Show this help message\n");
}

} // namespace

int main(int argc, char** argv)
{
    ge::cook::CookOptions opts{};
    std::string describe;

    for (int i = 1; i < argc; ++i) {
        const char* arg = argv[i];
        if (std::strcmp(arg, "--help") == 0 || std::strcmp(arg, "-h") == 0) {
            printUsage();
            return 0;
        }
        if (std::strcmp(arg, "--source") == 0 && i + 1 < argc) {
            opts.sourceRoot = argv[++i];
        } else if (std::strcmp(arg, "--output") == 0 && i + 1 < argc) {
            opts.outputCacheRoot = argv[++i];
        } else if (std::strcmp(arg, "--pak") == 0 && i + 1 < argc) {
            opts.outputPakPath = argv[++i];
        } else if (std::strcmp(arg, "--asset") == 0 && i + 1 < argc) {
            opts.targetAssetFilter = argv[++i];
        } else if (std::strcmp(arg, "--force") == 0) {
            opts.forceRebuild = true;
        } else if (std::strcmp(arg, "--check") == 0) {
            opts.checkOnly = true;
        } else if (std::strcmp(arg, "--verify") == 0) {
            opts.verifyOnly = true;
        } else if (std::strcmp(arg, "--describe") == 0 && i + 1 < argc) {
            describe = argv[++i];
        } else if (std::strcmp(arg, "--no-write-meta") == 0) {
            opts.writeMissingMetaSidecars = false;
        } else if (std::strcmp(arg, "--verbose") == 0 || std::strcmp(arg, "-v") == 0) {
            opts.verbose = true;
        } else {
            std::fprintf(stderr, "[gecook] Unknown or incomplete option: %s\n", arg);
            printUsage();
            return 1;
        }
    }

    if (!describe.empty()) {
        if (opts.outputCacheRoot.empty()) {
            std::fprintf(stderr, "[gecook] --describe requires --output <dir>\n");
            return 1;
        }
        std::string json;
        std::string err;
        if (!ge::cook::AssetCooker::describeCooked(opts.outputCacheRoot, describe, json, &err)) {
            std::fprintf(stderr, "[gecook] ERROR: %s\n", err.c_str());
            return 1;
        }
        std::fwrite(json.data(), 1, json.size(), stdout);
        return 0;
    }

    if (opts.verifyOnly) {
        if (opts.outputCacheRoot.empty()) {
            std::fprintf(stderr, "[gecook] --verify requires --output <dir>\n");
            return 1;
        }
        const ge::cook::CookSummary res = ge::cook::AssetCooker::execute(opts);
        if (!res.success) {
            for (const auto& e : res.errors) {
                std::fprintf(stderr, "[gecook] VERIFY ERROR: %s\n", e.c_str());
            }
            return 1;
        }
        std::fprintf(stdout, "[gecook] Verified %zu cooked asset(s): OK\n", res.verifiedAssets);
        return 0;
    }

    if (opts.sourceRoot.empty() || opts.outputCacheRoot.empty()) {
        std::fprintf(stderr, "[gecook] Both --source <dir> and --output <dir> are required.\n");
        printUsage();
        return 1;
    }

    const ge::cook::CookSummary summary = ge::cook::AssetCooker::execute(opts);
    if (opts.checkOnly) {
        if (!summary.errors.empty()) {
            for (const auto& e : summary.errors) {
                std::fprintf(stderr, "[gecook] ERROR: %s\n", e.c_str());
            }
            return 1;
        }
        std::fprintf(stdout, "[gecook] Check: %zu/%zu up-to-date, %zu stale\n",
                     summary.upToDateAssets, summary.totalAssets, summary.staleAssets);
        return summary.staleAssets == 0 ? 0 : 2;
    }

    if (!summary.success) {
        for (const auto& e : summary.errors) {
            std::fprintf(stderr, "[gecook] ERROR: %s\n", e.c_str());
        }
        return 1;
    }

    if (opts.verbose) {
        for (const auto& rep : summary.reports) {
            const char* status =
                rep.wasUpToDate ? "SKIP" : (rep.restoredFromBlob ? "BLOB" : "COOK");
            std::fprintf(stdout, "[%s] %-8.*s %-36s %s (%llu B)\n", status,
                         static_cast<int>(ge::assets::assetTypeToString(rep.assetType).size()),
                         ge::assets::assetTypeToString(rep.assetType).data(),
                         rep.guid.toString().c_str(), rep.logicalPath.c_str(),
                         static_cast<unsigned long long>(rep.byteSize));
        }
    }

    std::fprintf(stdout, "[gecook] Done: total=%zu cooked=%zu restored=%zu skipped=%zu\n",
                 summary.totalAssets, summary.cookedAssets, summary.restoredFromBlobAssets,
                 summary.upToDateAssets);
    return 0;
}
