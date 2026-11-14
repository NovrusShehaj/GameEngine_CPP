// engine/include/diagnostics/crash_handler.h
// M8-02: in-process crash capture.
//
// installCrashHandler() writes a small text report (`*.gecrash`) when the
// process dies from a fatal signal (POSIX), an unhandled SEH exception
// (Windows) or std::terminate. The report holds the fault, a stack of raw
// return addresses and the module map with each module's load bias and GNU
// build ID, which is everything scripts/crash_report.py needs to symbolicate
// it offline against a symbol store (scripts/symbol_store.py) or symbol server
// (scripts/symbol_server.py).
//
// Reports never leave the machine on their own: uploading is a separate,
// explicit step (crash_report.py submit). A report holds no memory contents,
// arguments, environment or user data; on Windows a minidump is written beside
// it, and a minidump does hold stack memory (docs/SHIPPING.md).
//
// After writing, the original signal is re-raised with its default action, so
// the operating system's own core dump or error report still happens.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

namespace ge::diagnostics
{

struct CrashHandlerConfig {
    std::filesystem::path directory; // created if missing
    std::string application;         // file-name prefix and report field
    std::string version;             // build/SDK version recorded in the report
};

// Installs process-wide handlers. Returns false (and installs nothing) when a
// handler is already installed, the configuration is invalid, or the directory
// cannot be created. Thread-safe with respect to other install calls only.
bool installCrashHandler(const CrashHandlerConfig& config, std::string* error = nullptr);
// Restores the previous handlers. Safe to call when nothing is installed.
void uninstallCrashHandler() noexcept;
bool crashHandlerInstalled() noexcept;

// The default report directory: $XDG_STATE_HOME/GameEngine/crashes (or
// ~/.local/state/...) on Linux, %LOCALAPPDATA%\GameEngine\crashes on Windows.
std::filesystem::path defaultCrashDirectory();

enum class CrashKind { Segfault, Abort, UncaughtException };
// Deliberately crashes through engine code, for the pipeline test and for
// operators verifying a deployment (`--crash-test`). Never returns.
[[noreturn]] void crashForTesting(CrashKind kind);

} // namespace ge::diagnostics
