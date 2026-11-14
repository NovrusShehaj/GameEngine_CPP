// engine/include/core/log.h
// Logging and diagnostics.
//
// M1 scope: process-wide minimum level, line-buffered stdout output, streaming
// macros, and deterministic fatal handling. M2-07 replaces this with a
// thread-safe logger with multiple sinks; until then the API here is the one
// supported surface.
#pragma once

#include <cstdint>
#include <cstdlib>
#include <functional>
#include <sstream>
#include <string>

namespace ge
{

enum class LogLevel : std::uint8_t {
    Trace = 0,
    Debug = 1,
    Info = 2,
    Warn = 3,
    Error = 4,
    Fatal = 5,
    Off = 6,
};

const char* logLevelName(LogLevel level);

class Logger
{
public:
    // Sets the minimum output level. Safe to call more than once; the highest
    // level ever requested wins so a library that initialises early cannot
    // silence a host application.
    static void init(LogLevel level = LogLevel::Info);
    static void setLevel(LogLevel level);
    static LogLevel level();

    // Writes one line and flushes. Unconditional: callers filter by level.
    static void log(LogLevel level, const std::string& message);

    // Number of lines written at Warn or above since program start. Used by
    // tests to assert that a failure was reported rather than swallowed.
    static std::uint64_t warningCount();
    static std::uint64_t errorCount();
    static void resetCounters();

    // Optional extra sink (the editor console, M4-05). Called for every line
    // that passes the level filter, from whichever thread logged it, under an
    // internal mutex. Pass an empty function to remove it.
    using Listener = std::function<void(LogLevel level, const std::string& message)>;
    static void setListener(Listener listener);
};

} // namespace ge

// Streaming macros; each expands to a scoped ostringstream so compound
// expressions (matrix math etc.) can be logged directly at the call site.
#define GE_LOG(lvl_, message)                                                                      \
    do {                                                                                           \
        if ((lvl_) >= ::ge::Logger::level()) {                                                     \
            std::ostringstream ge_log_stream_;                                                     \
            ge_log_stream_ << message;                                                             \
            ::ge::Logger::log((lvl_), ge_log_stream_.str());                                       \
        }                                                                                          \
    } while (false)

#define GE_LOG_TRACE(message) GE_LOG(::ge::LogLevel::Trace, message)
#define GE_LOG_DEBUG(message) GE_LOG(::ge::LogLevel::Debug, message)
#define GE_LOG_INFO(message) GE_LOG(::ge::LogLevel::Info, message)
#define GE_LOG_WARN(message) GE_LOG(::ge::LogLevel::Warn, message)
#define GE_LOG_ERROR(message) GE_LOG(::ge::LogLevel::Error, message)

// Deterministic abort on unrecoverable failure.
#define GE_FATAL(message)                                                                          \
    do {                                                                                           \
        GE_LOG(::ge::LogLevel::Fatal, message);                                                    \
        std::abort();                                                                              \
    } while (false)

// Assertion active in every configuration for M1. M2-07 introduces assert
// levels that compile out in release.
#define GE_ASSERT(condition, message)                                                              \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            GE_FATAL("Assertion failed: " #condition " -- " message);                              \
        }                                                                                          \
    } while (false)
