// engine/src/core/log.cpp
#include "core/log.h"

#include <cstdio>
#include <mutex>

namespace ge
{

namespace
{
LogLevel s_level = LogLevel::Off;
std::uint64_t s_warnings = 0;
std::uint64_t s_errors = 0;
std::mutex s_listenerMutex;
Logger::Listener s_listener;
} // namespace

const char* logLevelName(LogLevel level)
{
    switch (level) {
    case LogLevel::Trace:
        return "TRACE";
    case LogLevel::Debug:
        return "DEBUG";
    case LogLevel::Info:
        return "INFO";
    case LogLevel::Warn:
        return "WARN";
    case LogLevel::Error:
        return "ERROR";
    case LogLevel::Fatal:
        return "FATAL";
    case LogLevel::Off:
        return "OFF";
    }
    return "OFF";
}

void Logger::init(LogLevel level)
{
    // Highest level wins: an early library init must not silence the host.
    if (level > s_level || s_level == LogLevel::Off) {
        s_level = level;
    }
}

void Logger::setLevel(LogLevel level)
{
    s_level = level;
}

LogLevel Logger::level()
{
    return s_level;
}

void Logger::log(LogLevel level, const std::string& message)
{
    if (level == LogLevel::Off || level < s_level) {
        return;
    }
    if (level == LogLevel::Warn) {
        ++s_warnings;
    } else if (level >= LogLevel::Error) {
        ++s_errors;
    }

    // std::cout is not flushed until process exit, so a run that is killed, a
    // test harness that captures per-test output, and a redirected log file all
    // lose records. Write through stdio and flush every line.
    std::fprintf(stdout, "[%s] %s\n", logLevelName(level), message.c_str());
    std::fflush(stdout);
    std::lock_guard<std::mutex> lock(s_listenerMutex);
    if (s_listener) {
        s_listener(level, message);
    }
}

void Logger::setListener(Listener listener)
{
    std::lock_guard<std::mutex> lock(s_listenerMutex);
    s_listener = std::move(listener);
}

std::uint64_t Logger::warningCount()
{
    return s_warnings;
}
std::uint64_t Logger::errorCount()
{
    return s_errors;
}

void Logger::resetCounters()
{
    s_warnings = 0;
    s_errors = 0;
}

} // namespace ge
