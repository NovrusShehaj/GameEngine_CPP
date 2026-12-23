// games/capstone_fps/common/crash_reporting.h
// M8-02: crash capture for every Capstone A program.
//
// Call first in main(). It consumes the crash options from argv, so each
// program's own parser never sees them, installs the engine crash handler and
// runs a requested crash test:
//   --crash-dir DIR         where *.gecrash reports go (default: per-user state dir)
//   --no-crash-handler      leave fatal signals to the OS alone
//   --crash-test KIND       crash now: segv | abort | uncaught | worker-stack
//                           (deployment check; worker-stack overflows a
//                           job-system worker's stack)
// Reports stay on this machine; docs/SHIPPING.md describes submitting them.
#pragma once

#include "core/version.h"
#include "diagnostics/crash_handler.h"

#include <cstring>
#include <filesystem>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>

namespace capstone
{

inline constexpr const char* kCrashUsage =
    "  --crash-dir DIR         crash reports directory (default: per-user state dir)\n"
    "  --no-crash-handler      do not install the crash reporter\n"
    "  --crash-test KIND       crash immediately (segv|abort|uncaught|worker-stack) to check\n"
    "                          reporting\n";

inline void installCrashReporting(int& argc, char** argv, const char* application)
{
    std::filesystem::path directory;
    bool enabled = true;
    std::optional<ge::diagnostics::CrashKind> test;
    int out = 1;
    for (int i = 1; i < argc; ++i) {
        const char* arg = argv[i];
        const bool hasValue = i + 1 < argc;
        if (std::strcmp(arg, "--crash-dir") == 0 && hasValue) {
            directory = argv[++i];
        } else if (std::strcmp(arg, "--no-crash-handler") == 0) {
            enabled = false;
        } else if (std::strcmp(arg, "--crash-test") == 0 && hasValue) {
            const std::string kind = argv[++i];
            if (kind == "segv") {
                test = ge::diagnostics::CrashKind::Segfault;
            } else if (kind == "abort") {
                test = ge::diagnostics::CrashKind::Abort;
            } else if (kind == "uncaught") {
                test = ge::diagnostics::CrashKind::UncaughtException;
            } else if (kind == "worker-stack") {
                test = ge::diagnostics::CrashKind::WorkerStackOverflow;
            } else {
                throw std::invalid_argument(
                    "--crash-test takes segv, abort, uncaught or worker-stack");
            }
        } else {
            argv[out++] = argv[i];
        }
    }
    argc = out;
    argv[argc] = nullptr;
    if (!ge::sdkCompatible()) {
        throw std::runtime_error(std::string("SDK header/library mismatch: library is ") +
                                 ge::sdkVersionString() + ", headers are " + GE_VERSION_STRING);
    }
    if (enabled) {
        std::string error;
        ge::diagnostics::CrashHandlerConfig config;
        config.directory = directory.empty() ? ge::diagnostics::defaultCrashDirectory() : directory;
        config.application = application;
        config.version = ge::sdkVersionString();
        if (!ge::diagnostics::installCrashHandler(config, &error)) {
            std::cerr << application << ": crash reports disabled: " << error << '\n';
        }
    }
    if (test) {
        ge::diagnostics::crashForTesting(*test);
    }
}

} // namespace capstone
