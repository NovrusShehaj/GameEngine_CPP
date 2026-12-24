// engine/src/core/log.cpp
#include "core/log.h"

#include <atomic>
#include <cstdio>
#include <mutex>

namespace ge
{

namespace
{
std::atomic<LogLevel> s_level{LogLevel::Off};
std::atomic<std::uint64_t> s_warnings{0};
std::atomic<std::uint64_t> s_errors{0};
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
    LogLevel previous = s_level.load(std::memory_order_relaxed);
    while (level > previous || previous == LogLevel::Off) {
        if (s_level.compare_exchange_weak(previous, level, std::memory_order_relaxed)) {
            break;
        }
    }
}

void Logger::setLevel(LogLevel level)
{
    s_level.store(level, std::memory_order_relaxed);
}

LogLevel Logger::level()
{
    return s_level.load(std::memory_order_relaxed);
}

void Logger::log(LogLevel level, const std::string& message)
{
    if (level == LogLevel::Off || level < s_level.load(std::memory_order_relaxed)) {
        return;
    }
    if (level == LogLevel::Warn) {
        s_warnings.fetch_add(1, std::memory_order_relaxed);
    } else if (level >= LogLevel::Error) {
        s_errors.fetch_add(1, std::memory_order_relaxed);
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
    return s_warnings.load(std::memory_order_relaxed);
}
std::uint64_t Logger::errorCount()
{
    return s_errors.load(std::memory_order_relaxed);
}

void Logger::resetCounters()
{
    s_warnings.store(0, std::memory_order_relaxed);
    s_errors.store(0, std::memory_order_relaxed);
}

} // namespace ge
