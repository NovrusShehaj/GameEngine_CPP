// engine/include/core/log.h
// Logging and diagnostics (PR-18).
//
// Simple levelled logger for M1: process-wide minimum level, output to stdout,
// macros for call-site brevity and assertion/fatal handling. Fatal failures
// abort deterministically so error paths are observable in tests.
#pragma once

#include <cstdlib>
#include <cstdint>
#include <sstream>
#include <string>

namespace ge {

enum class LogLevel : std::uint8_t {
    Trace = 0,
    Debug = 1,
    Info  = 2,
    Warn  = 3,
    Error = 4,
    Off   = 5,
};

const char* logLevelName(LogLevel level);

class Logger {
public:
    // Must be called before any logging; sets the minimum output level.
    static void init(LogLevel level = LogLevel::Info);
    static void setLevel(LogLevel level);
    static LogLevel level();

    static void log(LogLevel level, const std::string& message);
};

} // namespace ge

// Streaming macros; each expands to a scoped ostringstream so compound
// expressions (matrix math etc.) can be logged directly at the call site.
#define GE_LOG(lvl_, message)                                                 \
    do {                                                                      \
        if ((lvl_) >= ::ge::Logger::level()) {                                \
            std::ostringstream ge_log_stream_;                                 \
            ge_log_stream_ << message;                                        \
            ::ge::Logger::log((lvl_), ge_log_stream_.str());                  \
        }                                                                     \
    } while (false)

#define GE_LOG_TRACE(message) GE_LOG(::ge::LogLevel::Trace, message)
#define GE_LOG_DEBUG(message) GE_LOG(::ge::LogLevel::Debug, message)
#define GE_LOG_INFO(message)  GE_LOG(::ge::LogLevel::Info, message)
#define GE_LOG_WARN(message)  GE_LOG(::ge::LogLevel::Warn, message)
#define GE_LOG_ERROR(message) GE_LOG(::ge::LogLevel::Error, message)

// Deterministic abort on unrecoverable failure (PR-18 acceptance: fatal errors
// abort deterministically).
#define GE_FATAL(message)                                                     \
    do {                                                                      \
        GE_LOG_ERROR(message);                                                \
        std::abort();                                                         \
    } while (false)

// Assert that stays active in all builds (lightweight; M1 scope).
#define GE_ASSERT(condition, message)                                         \
    do {                                                                      \
        if (!(condition)) {                                                   \
            GE_FATAL("Assertion failed: " #condition " -- " message);          \
        }                                                                     \
    } while (false)
